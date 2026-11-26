// Version-pinned native SNS detail/comment transport. Execute only inside the
// existing WeChat coroutine context. HTTP write admission and durable request
// reservation live in native_sns_comments_http.h; this file never authorizes a send.

#include "native_sns_comments_api.h"
#include "native_sns_config.h"
#include "sns_comment_request_wire.h"
#include "sns_like_wire.h"
#include "MinHook.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace sns_candidate {
namespace comments_candidate {
namespace {
struct CgiOptions {
    unsigned retries=0, timeout_ms=120000;
    MsvcString override_path;
    bool flag=false;
    unsigned reserved=0;
};
struct CgiResult {
    int type=0, code=0;
    MsvcString message;
    Shared response;
};
static_assert(sizeof(CgiOptions)==0x30);
static_assert(offsetof(CgiOptions,override_path)==8);
static_assert(sizeof(CgiResult)==0x38);
static_assert(offsetof(CgiResult,response)==0x28);
struct DetailRequest {
    uintptr_t vtable=0;
    void* base_request=nullptr;
    uint64_t post=0;
    uint32_t filter=0, cached_size=0, presence=0;
};
static_assert(sizeof(DetailRequest)==0x28);
static_assert(offsetof(DetailRequest,presence)==0x20);
void anchors(HMODULE base) {
    // Existing guard pins the complete Weixin.dll SHA-256 and core ABI first.
    guard(base);
    struct Anchor {size_t rva;std::initializer_list<BYTE> bytes;};
    const Anchor points[]={
        {0x4da2d00,{0x48,0x89,0xc8,0x48,0x8d,0x0d}},
        {0x2d3a440,{0x55,0x41,0x57,0x41,0x56,0x41,0x55}},
        {0x5da0b0,{0x55,0x41,0x56,0x56,0x57,0x53}},
    };
    for(const auto& a:points)
        if(std::memcmp(fn<const void*>(base,a.rva),a.bytes.begin(),a.bytes.size()))
            throw std::runtime_error("Native comments ABI anchor changed");
    if(*fn<uintptr_t*>(base,0x8b3e118+0x40)!=reinterpret_cast<uintptr_t>(base)+0x4dc1430 ||
       *fn<uintptr_t*>(base,0x8b3e118+0x50)!=reinterpret_cast<uintptr_t>(base)+0x5da0b0)
        throw std::runtime_error("Native detail response protobuf ABI changed");
}
}

void CheckBinary(HMODULE base){anchors(base);}

// Execute ONLY within QueueOnWechatContext's coroutine. This function has no
// HTTP registration or capability advertisement: native runtime acceptance is
// still required before wiring the returned wire response into refresh.
RawResponse ReadCommentsResponseOnWechatThread(HMODULE base,
        const std::string& expected,uint64_t post_id) {
    anchors(base);require_account(base,expected);
    if(!post_id)throw std::runtime_error("Nonzero uint64 post ID required");
    DetailRequest request;
    fn<void*(*)(void*)>(base,0x4da2d00)(&request);
    request.post=post_id;request.filter=0;request.presence|=6;
    struct RequestCleanup {
        HMODULE base;DetailRequest& value;
        ~RequestCleanup(){virt<void(*)(void*,unsigned)>(&value,0)(&value,0);}
    } cleanup{base,request};
    CgiOptions options;MsvcString extra;CgiResult result;
    struct ResultCleanup {
        HMODULE base;CgiResult& value;
        ~ResultCleanup(){drop(value.response);free_string(base,value.message);}
    } result_cleanup{base,result};
    void* context=account_context(base);
    void* base_request=virt<void*(*)(void*)>(context,0x10)(context);
    // Mirrors stock 2d15760: request field 2=postId, field 3=filter;
    // CoCgiSendRequest specialization 2d3a440 selects mmsnsobjectdetail.
    fn<CgiResult*(*)(CgiResult*,void*,DetailRequest*,const MsvcString*,const CgiOptions*)>
        (base,0x2d3a440)(&result,base_request,&request,&extra,&options);
    require_account(base,expected);
    if(result.type || result.code)
        throw std::runtime_error("Native detail network error "+std::to_string(result.type)+":"+
            std::to_string(result.code)+" "+read_string(result.message));
    void* response=result.response.ptr;
    if(!response || field<uintptr_t>(response,0)!=reinterpret_cast<uintptr_t>(base)+0x8b3e118)
        throw std::runtime_error("Native detail response type mismatch");
    const auto count=virt<size_t(*)(void*)>(response,0x40)(response);
    if(!count || count>8*1024*1024)throw std::runtime_error("Native detail response size invalid");
    std::string wire(count,'\0');
    auto end=fn<char*(*)(void*,char*)>(base,0x5da0b0)(response,wire.data());
    if(end!=wire.data()+count)throw std::runtime_error("Native detail serialization size mismatch");
    // Deliberately return raw server protobuf. Decoding and proving exact post,
    // comment counts, parent references and completeness are separate work;
    // an unparsed response must never set complete/live_refresh to true.
    return {expected,std::to_string(post_id),std::move(wire),result.type,result.code};
}

// The caller must revalidate the exact parent against a fresh network snapshot,
// durably reserve requestId once, and never invoke this again after uncertainty.
static RawResponse SendActionResponseOnWechatThread(HMODULE base,const sns_comment_request_wire::Spec& spec,const std::string& wire) {
    anchors(base);require_account(base,spec.ownWxid);
    const BYTE send_anchor[]={0x55,0x41,0x57,0x41,0x56,0x41,0x55};
    if(std::memcmp(fn<const void*>(base,0x2d305a0),send_anchor,sizeof(send_anchor)))
        throw std::runtime_error("Native comment sender ABI changed");
    alignas(8) unsigned char request[0x28]{};
    fn<void*(*)(void*)>(base,0x4da3160)(request);
    struct RequestCleanup {void* p;~RequestCleanup(){virt<void(*)(void*,unsigned)>(p,0)(p,0);}} cleanup{request};
    MsvcString input;set_empty_string(base,input,wire);
    bool parsed=false;
    try {parsed=fn<bool(*)(void*,const MsvcString*)>(base,0x5d9f00)(request,&input);}
    catch(...){free_string(base,input);throw;}
    free_string(base,input);
    if(!parsed)throw std::runtime_error("Native comment request protobuf rejected");
    const auto count=virt<size_t(*)(void*)>(request,0x40)(request);
    if(count!=wire.size())throw std::runtime_error("Native comment request byte size changed");
    std::string roundtrip(count,'\0');
    if(fn<char*(*)(void*,char*)>(base,0x5da0b0)(request,roundtrip.data())!=roundtrip.data()+count||roundtrip!=wire)
        throw std::runtime_error("Native comment request binding changed");
    CgiOptions options;options.retries=0;MsvcString extra;CgiResult result;
    struct ResultCleanup {HMODULE base;CgiResult& value;~ResultCleanup(){drop(value.response);free_string(base,value.message);}} result_cleanup{base,result};
    void* context=account_context(base);
    void* base_request=virt<void*(*)(void*)>(context,0x10)(context);
    require_account(base,spec.ownWxid);
    fn<CgiResult*(*)(CgiResult*,void*,void*,const MsvcString*,const CgiOptions*)>
        (base,0x2d305a0)(&result,base_request,request,&extra,&options);
    require_account(base,spec.ownWxid);
    if(result.type||result.code)throw std::runtime_error("Native comment transport result unknown "+
        std::to_string(result.type)+":"+std::to_string(result.code));
    void* response=result.response.ptr;
    if(!response||field<uintptr_t>(response,0)!=reinterpret_cast<uintptr_t>(base)+0x8b3eeb8)
        throw std::runtime_error("Native comment response type mismatch");
    const auto size=virt<size_t(*)(void*)>(response,0x40)(response);
    if(!size||size>8*1024*1024)throw std::runtime_error("Native comment response size invalid");
    std::string output(size,'\0');
    if(fn<char*(*)(void*,char*)>(base,0x5da0b0)(response,output.data())!=output.data()+size)
        throw std::runtime_error("Native comment response serialization mismatch");
    return {spec.ownWxid,std::to_string(spec.postId),std::move(output),result.type,result.code};
}

RawResponse SendCommentResponseOnWechatThread(HMODULE base,const sns_comment_request_wire::Spec& spec){
    return SendActionResponseOnWechatThread(base,spec,sns_comment_request_wire::MakeCommentRequestWire(spec));
}
RawResponse SendLikeResponseOnWechatThread(HMODULE base,const sns_like_wire::Spec& like){
    const auto wire=sns_like_wire::Request(like);
    sns_comment_request_wire::Spec bound;bound.ownWxid=like.account;bound.postOwner=like.owner;
    bound.postId=like.postId;bound.requestId=like.requestId;
    return SendActionResponseOnWechatThread(base,bound,wire);
}

namespace {
// 2c3bf40 consumes exactly (context, SnsSyncResponse*, errType, errCode)
// and returns bool via AL (2c3cc02..07). All original processing is retained.
using SyncCall=bool(*)(void*,void*,int,int);
struct SyncWorker {
    std::mutex mutex;std::condition_variable changed;std::deque<SyncObservation> pending;
    SyncSink sink;SyncCall original=nullptr;HMODULE base=nullptr;
    std::atomic<bool> installed{false};std::atomic<uint64_t> observed{0};
};
SyncWorker& sync_worker(){static auto* state=new SyncWorker;return *state;}
SyncObservation CopySyncGroups(HMODULE base,void* response) {
    const auto& own=sns_config::Account();
    require_account(base,own);
    if(!response||field<uintptr_t>(response,0)!=reinterpret_cast<uintptr_t>(base)+0x8b3f0e8)
        throw std::runtime_error("Native SNS sync response type changed");
    auto* serverResult=field<void*>(response,8);
    if(!serverResult||field<int>(serverResult,0x10)!=0)
        throw std::runtime_error("Native SNS sync server rejected response");
    SyncObservation copied;copied.account=own;
    // The same bounded layout consumed by stock 2c3bfab..2c3c130.
    auto* list=field<void*>(response,0x10);if(!list)return copied;
    const int count=field<int>(list,0x10);
    if(count<0||count>4096)throw std::runtime_error("Native SNS sync count invalid");
    auto** items=field<void**>(list,8);
    if(count&&!items)throw std::runtime_error("Native SNS sync list missing");
    for(int i=0;i<count;++i){
        auto* item=items[i];if(!item||field<int>(item,0x10)!=46)continue;
        auto* buffer=field<void*>(item,8);if(!buffer)continue;
        auto* blob=field<MsvcString*>(buffer,8);if(!blob||blob->size>16384)continue;
        if(copied.action_groups.size()>=128)throw std::runtime_error("Native SNS sync action capacity");
        copied.action_groups.push_back(read_string(*blob));
    }
    require_account(base,own);return copied;
}
bool ObservedSync(void* context,void* response,int type,int code){
    auto& state=sync_worker();SyncObservation copied;bool valid=false;
    if(!type&&!code)try{copied=CopySyncGroups(state.base,response);valid=true;}catch(...){}
    // Do not confirm, enqueue, alter error codes, or consume notifications if
    // the stock native callback rejected this response.
    const bool accepted=state.original(context,response,type,code);
    if(accepted&&valid){
        copied.sequence=++state.observed;
        if(!copied.action_groups.empty())try{
            std::lock_guard lock(state.mutex);
            if(state.pending.size()<32){state.pending.push_back(std::move(copied));state.changed.notify_one();}
        }catch(...){}
    }
    return accepted;
}
}
void InstallSyncObserver(HMODULE base,SyncSink sink){
    anchors(base);auto& state=sync_worker();std::lock_guard lock(state.mutex);
    if(state.installed){state.sink=std::move(sink);return;}
    const BYTE expected[]={0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x56,0x57,0x53};
    if(std::memcmp(fn<const void*>(base,0x2c3bf40),expected,sizeof(expected)))
        throw std::runtime_error("Native SNS sync callback ABI changed");
    HMODULE pinned{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&ObservedSync),&pinned))throw std::runtime_error("Native SNS observer lifetime unavailable");
    auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)
        throw std::runtime_error("Native SNS observer hook engine unavailable");
    auto* address=fn<void*>(base,0x2c3bf40);
    if(MH_CreateHook(address,reinterpret_cast<void*>(&ObservedSync),reinterpret_cast<void**>(&state.original))!=MH_OK)
        throw std::runtime_error("Native SNS observer creation failed");
    state.base=base;state.sink=std::move(sink);
    // Start worker before enabling; disk IO and receipt verification never run
    // inside the native sync callback. Module is process-lifetime pinned.
    std::thread([&state]{for(;;){SyncObservation item;SyncSink deliver;
        {std::unique_lock lock(state.mutex);state.changed.wait(lock,[&]{return !state.pending.empty();});
         item=std::move(state.pending.front());state.pending.pop_front();deliver=state.sink;}
        try{if(deliver)deliver(item);}catch(...){}
    }}).detach();
    if(MH_EnableHook(address)!=MH_OK){MH_RemoveHook(address);throw std::runtime_error("Native SNS observer enable failed");}
    state.installed=true;
}
bool SyncObserverReady(){return sync_worker().installed.load();}
uint64_t SyncCallbacksObserved(){return sync_worker().observed.load();}
}
}
