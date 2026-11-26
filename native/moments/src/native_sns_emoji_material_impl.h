#pragma once
// Include after native_sns_comments_impl.h in native_sns_candidate.cpp. This is
// an unregistered native read candidate; no HTTP route, send, or auto retry.
#include "native_sns_emoji_material_api.h"
#include "sns_emoji_material_request_wire.h"

namespace sns_candidate {
namespace comments_candidate {
namespace {
void EmojiMaterialAnchors(HMODULE base) {
    // The complete DLL digest and account ABI are checked before any native
    // constructor/virtual call. Anchors additionally document this exact ABI.
    guard(base);
    struct Anchor {size_t rva;std::initializer_list<BYTE> bytes;};
    const Anchor points[]={
        {0x5696700,{0x48,0x89,0xc8,0x48,0x8d,0x0d}},
        {0x5e61a50,{0x55,0x41,0x57,0x41,0x56,0x41,0x55}},
        {0x5d9f00,{0x55,0x56,0x53,0x48,0x81,0xec,0x80,0,0,0}},
        {0x5da0b0,{0x55,0x41,0x56,0x56,0x57,0x53}},
    };
    for(const auto& a:points)
        if(std::memcmp(fn<const void*>(base,a.rva),a.bytes.begin(),a.bytes.size()))
            throw std::runtime_error("Native emoji material ABI anchor changed");
    struct Slot {size_t table,slot,target;};
    const Slot slots[]={
        {0x8c6b9a8,0,0x56a5ca0},{0x8c6b9a8,0x38,0x5698ec0},
        {0x8c6b9a8,0x40,0x5699360},{0x8c6b9a8,0x48,0x5699290},
        {0x8c6b9a8,0x50,0x5da0b0},
        {0x8c6ba38,0,0x56a5d50},{0x8c6ba38,0x38,0x5699a90},
        {0x8c6ba38,0x40,0x569a3d0},{0x8c6ba38,0x48,0x569a2c0},
        {0x8c6ba38,0x50,0x5da0b0},
    };
    for(const auto& s:slots)
        if(*fn<uintptr_t*>(base,s.table+s.slot)!=reinterpret_cast<uintptr_t>(base)+s.target)
            throw std::runtime_error("Native emoji material protobuf ABI changed");
    constexpr char path[]="/cgi-bin/micromsg-bin/mmbatchemojidownload";
    if(std::memcmp(fn<const void*>(base,0x8d63dec),path,sizeof(path)))
        throw std::runtime_error("Native emoji material CGI path changed");
}
}

RawResponse ReadEmojiMaterialResponseOnWechatThread(HMODULE base,
        const std::string& expectedAccount,const std::string& canonicalMd5) {
    // Validate the caller's key before touching native state.
    const auto wire=sns_emoji_material_request_wire::MakeRequestWire(canonicalMd5);
    EmojiMaterialAnchors(base);require_account(base,expectedAccount);
    alignas(8) unsigned char request[0x48]{};
    fn<void*(*)(void*)>(base,0x5696700)(request);
    struct RequestCleanup {
        void* value;
        ~RequestCleanup(){virt<void(*)(void*,unsigned)>(value,0)(value,0);}
    } request_cleanup{request};
    if(field<uintptr_t>(request,0)!=reinterpret_cast<uintptr_t>(base)+0x8c6b9a8)
        throw std::runtime_error("Native emoji material request type mismatch");
    MsvcString input;set_empty_string(base,input,wire);
    bool parsed=false;
    try {parsed=fn<bool(*)(void*,const MsvcString*)>(base,0x5d9f00)(request,&input);}
    catch(...){free_string(base,input);throw;}
    free_string(base,input);
    if(!parsed)throw std::runtime_error("Native emoji material request protobuf rejected");
    const auto count=virt<size_t(*)(void*)>(request,0x40)(request);
    if(count!=wire.size())throw std::runtime_error("Native emoji material request byte size changed");
    std::string roundtrip(count,'\0');
    if(fn<char*(*)(void*,char*)>(base,0x5da0b0)(request,roundtrip.data())!=roundtrip.data()+count||roundtrip!=wire)
        throw std::runtime_error("Native emoji material request binding changed");

    CgiOptions options;options.retries=0;options.timeout_ms=120000;
    MsvcString extra;CgiResult result;
    struct ResultCleanup {
        HMODULE base;CgiResult& value;
        ~ResultCleanup(){drop(value.response);free_string(base,value.message);}
    } result_cleanup{base,result};
    void* context=account_context(base);
    void* base_request=virt<void*(*)(void*)>(context,0x10)(context);
    if(!base_request)throw std::runtime_error("Native emoji material BaseRequest missing");
    require_account(base,expectedAccount);
    // Stock 64a2f9f dispatches this specialization. This call is read-only,
    // distinct from emoji upload or message/Moments publication.
    fn<CgiResult*(*)(CgiResult*,void*,void*,const MsvcString*,const CgiOptions*)>
        (base,0x5e61a50)(&result,base_request,request,&extra,&options);
    require_account(base,expectedAccount);
    if(result.type||result.code)
        // Never include native result text or response bytes: these can carry
        // CDN credentials/AES material. Transport success is not item success.
        throw std::runtime_error("Native emoji material network result "+
            std::to_string(result.type)+":"+std::to_string(result.code));
    void* response=result.response.ptr;
    if(!response||field<uintptr_t>(response,0)!=reinterpret_cast<uintptr_t>(base)+0x8c6ba38)
        throw std::runtime_error("Native emoji material response type mismatch");
    const auto size=virt<size_t(*)(void*)>(response,0x40)(response);
    if(!size||size>8*1024*1024)throw std::runtime_error("Native emoji material response size invalid");
    std::string output(size,'\0');
    if(fn<char*(*)(void*,char*)>(base,0x5da0b0)(response,output.data())!=output.data()+size)
        throw std::runtime_error("Native emoji material response serialization mismatch");
    // Preserve the actual raw response only. A downstream schema-bound parser
    // must verify BaseResponse, exact MD5 and item result before using any URL.
    return {expectedAccount,"",std::move(output),result.type,result.code};
}
}
}
