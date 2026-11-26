// Included in native_sns_candidate.cpp to reuse its version/account/allocator
// and shared_ptr checks. No desktop automation and no chat SendImageMsg route.
#include "native_sns_images_api.h"
#include "sns_image_upload_evidence.h"
#include "sns_image_task_diagnostic.h"
#include "sns_image_working_file.h"
#include <wincodec.h>
#include <limits>
#pragma comment(lib,"windowscodecs.lib")
#pragma comment(lib,"ole32.lib")
#ifndef SNS_NATIVE_ENABLE_IMAGE_UPLOAD
#define SNS_NATIVE_ENABLE_IMAGE_UPLOAD 0
#endif
namespace sns_candidate::images_candidate {
namespace {
struct NativeVector { Shared* begin = nullptr; Shared* end = nullptr; Shared* capacity = nullptr; };
struct NativeUploadResult {
    MsvcString message;
    int code = 0;
    int reserved = 0;
    Shared value;
    NativeVector values, errors;
};
struct NativeWideString {wchar_t data[8]{};size_t size=0,capacity=7;};
static_assert(sizeof(NativeWideString)==32);
std::wstring wide_path(const std::string& value);
bool native_source_admitted(HMODULE base,const std::string& path){
    // 21c1220 -> 21c0570 -> 8f570(kind=1), the same source admission
    // check used before the transfer. This function never submits a job.
    const auto wide=wide_path(path);const unsigned kind=1;
    return fn<bool(*)(const std::wstring*,const unsigned*)>(base,0x8f570)(&wide,&kind);
}
std::filesystem::path native_working_root(HMODULE base){
    NativeWideString root;
    fn<void*(*)(NativeWideString*,unsigned)>(base,0x8d7e0)(&root,0);
    try{
        if(!root.size||root.size>32760||root.size>root.capacity)throw std::runtime_error("SNS_WORKING_NATIVE_ROOT_INVALID");
        const auto* data=root.capacity<8?root.data:*reinterpret_cast<const wchar_t*const*>(root.data);
        if(!data)throw std::runtime_error("SNS_WORKING_NATIVE_ROOT_INVALID");
        std::filesystem::path result(std::wstring(data,root.size));
        fn<void(*)(NativeWideString*)>(base,0x7980)(&root);
        return result;
    }catch(...){fn<void(*)(NativeWideString*)>(base,0x7980)(&root);throw;}
}
static_assert(sizeof(NativeUploadResult)==0x68);
static_assert(offsetof(NativeUploadResult,value)==0x28);
static_assert(offsetof(NativeUploadResult,values)==0x38);
static_assert(offsetof(NativeUploadResult,errors)==0x50);
std::wstring wide_path(const std::string& value) {
    if(value.empty() || value.size()>32760 || value.find('\0')!=std::string::npos)
        throw std::runtime_error("SNS_IMAGE_PATH_INVALID");
    int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if(!count)throw std::runtime_error("SNS_IMAGE_PATH_INVALID");
    std::wstring result(count,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count);
    if(result.size()<3 || result[1]!=L':' || (result[2]!=L'\\' && result[2]!=L'/'))
        throw std::runtime_error("SNS_IMAGE_LOCAL_ABSOLUTE_PATH_REQUIRED");
    return result;
}
bool hex_string(const std::string& value,size_t size) {
    return value.size()==size && value.find_first_not_of("0123456789abcdef")==std::string::npos;
}
std::string digest(const std::string& data) {
    HCRYPTPROV provider{};HCRYPTHASH hash{};
    if(!CryptAcquireContextW(&provider,nullptr,nullptr,PROV_RSA_AES,CRYPT_VERIFYCONTEXT))
        throw std::runtime_error("SNS_IMAGE_HASH_UNAVAILABLE");
    bool ok=CryptCreateHash(provider,CALG_SHA_256,0,0,&hash)!=FALSE;
    if(ok)ok=CryptHashData(hash,reinterpret_cast<const BYTE*>(data.data()),static_cast<DWORD>(data.size()),0)!=FALSE;
    BYTE bytes[32]{};DWORD size=sizeof(bytes);
    if(ok)ok=CryptGetHashParam(hash,HP_HASHVAL,bytes,&size,0)!=FALSE;
    if(hash)CryptDestroyHash(hash);CryptReleaseContext(provider,0);
    if(!ok || size!=32)throw std::runtime_error("SNS_IMAGE_HASH_FAILED");
    std::string out;constexpr char alphabet[]="0123456789abcdef";
    for(BYTE value:bytes){out+=alphabet[value>>4];out+=alphabet[value&15];}return out;
}
std::string pin_file(const FileBinding& file,std::vector<HANDLE>& locks) {
    if(!hex_string(file.sha256,64) || !file.bytes || file.bytes>20*1024*1024)
        throw std::runtime_error("SNS_IMAGE_FILE_BINDING_INVALID");
    const auto name=wide_path(file.path);
    // Deny writes and deletion until upload finishes. The native worker may
    // independently open the same read-only file; a hash-only check is weaker.
    HANDLE handle=CreateFileW(name.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(handle==INVALID_HANDLE_VALUE)throw std::runtime_error("SNS_IMAGE_FILE_UNAVAILABLE");
    BY_HANDLE_FILE_INFORMATION info{};LARGE_INTEGER size{};
    bool valid=GetFileInformationByHandle(handle,&info) && GetFileSizeEx(handle,&size) &&
        !(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) && info.nNumberOfLinks==1 &&
        static_cast<uint64_t>(size.QuadPart)==file.bytes;
    if(!valid){CloseHandle(handle);throw std::runtime_error("SNS_IMAGE_FILE_CHANGED");}
    std::string bytes(static_cast<size_t>(file.bytes),'\0');DWORD got=0;
    if(!ReadFile(handle,bytes.data(),static_cast<DWORD>(bytes.size()),&got,nullptr) || got!=bytes.size()){
        CloseHandle(handle);throw std::runtime_error("SNS_IMAGE_READ_FAILED");}
    try {if(digest(bytes)!=file.sha256)throw std::runtime_error("SNS_IMAGE_FILE_CHANGED");}
    catch(...){CloseHandle(handle);throw;}
    try{locks.push_back(handle);}catch(...){CloseHandle(handle);throw;}
    return bytes;
}
template<class T> struct ComPtr { T* ptr=nullptr;~ComPtr(){if(ptr)ptr->Release();} };
std::pair<unsigned,unsigned> image_size(std::string& bytes) {
    HRESULT initialized=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    struct EndCom {bool owns;~EndCom(){if(owns)CoUninitialize();}} end{SUCCEEDED(initialized)};
    if(FAILED(initialized) && initialized!=RPC_E_CHANGED_MODE)throw std::runtime_error("SNS_IMAGE_DECODER_UNAVAILABLE");
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICStream> stream;ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory.ptr))) ||
       FAILED(factory.ptr->CreateStream(&stream.ptr)) ||
       FAILED(stream.ptr->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes.data()),static_cast<DWORD>(bytes.size()))) ||
       FAILED(factory.ptr->CreateDecoderFromStream(stream.ptr,nullptr,WICDecodeMetadataCacheOnLoad,&decoder.ptr)))
        throw std::runtime_error("SNS_IMAGE_FORMAT_UNSUPPORTED");
    GUID format{};UINT count=0,width=0,height=0;
    if(FAILED(decoder.ptr->GetContainerFormat(&format)) ||
       !(IsEqualGUID(format,GUID_ContainerFormatPng)||IsEqualGUID(format,GUID_ContainerFormatJpeg)||IsEqualGUID(format,GUID_ContainerFormatBmp)) ||
       FAILED(decoder.ptr->GetFrameCount(&count)) || count!=1 || FAILED(decoder.ptr->GetFrame(0,&frame.ptr)) ||
       FAILED(frame.ptr->GetSize(&width,&height)) || !width || !height || width>12000 || height>12000 ||
       static_cast<uint64_t>(width)*height>24000000)
        throw std::runtime_error("SNS_IMAGE_STATIC_DIMENSIONS_REQUIRED");
    return {width,height};
}
void image_anchors(HMODULE base) {
    guard(base);
    struct Anchor {size_t at;std::initializer_list<BYTE> bytes;};
    const Anchor anchors[]={
        {0x4e90530,{0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54}},
        {0x4e926fb,{0x41,0xb9,0x04,0x01,0,0}},
        {0x5f1ac17,{0xc6,0x80,0x98,0x01,0,0,1}},
    };
    for(const auto& a:anchors)if(std::memcmp(fn<const void*>(base,a.at),a.bytes.begin(),a.bytes.size()))
        throw std::runtime_error("SNS_IMAGE_LOADED_ABI_MISMATCH");
    if(*fn<uintptr_t*>(base,0x8d7d0b8)!=reinterpret_cast<uintptr_t>(base)+0x5f19c90)
        throw std::runtime_error("SNS_IMAGE_UPLOAD_TASK_MISMATCH");
}
void release_vector(HMODULE base,NativeVector& list) {
    if(!list.begin){if(list.end || list.capacity)throw std::runtime_error("SNS_IMAGE_VECTOR_INVALID");return;}
    const auto start=reinterpret_cast<uintptr_t>(list.begin),end=reinterpret_cast<uintptr_t>(list.end),capacity=reinterpret_cast<uintptr_t>(list.capacity);
    if(end<start || capacity<end || (end-start)%16 || (capacity-start)%16 || capacity-start>16*4096)
        throw std::runtime_error("SNS_IMAGE_VECTOR_INVALID");
    for(auto p=list.begin;p!=list.end;++p)drop(*p);
    void* allocation=list.begin;
    if(capacity-start>=4096){allocation=reinterpret_cast<void**>(allocation)[-1];
        auto delta=start-reinterpret_cast<uintptr_t>(allocation);if(delta<8 || delta>39)throw std::runtime_error("SNS_IMAGE_ALLOCATION_INVALID");}
    fn<void(*)(void*)>(base,0x680d140)(allocation);list={};
}
}
ImageUpload::~ImageUpload(){Shared shared{media_,control_};drop(shared);for(HANDLE file:file_locks_)CloseHandle(file);for(const auto& file:working_files_)DeleteFileW(file.c_str());}
std::unique_ptr<ImageUpload> PrepareImageUploadOnWechatThread(HMODULE base,const ImageInput& input) {
    image_anchors(base);require_account(base,input.account);
    if(!hex_string(input.request_id,32) || !input.image_count || input.image_count>9 || input.image_index>=input.image_count)
        throw std::runtime_error("SNS_IMAGE_REQUEST_ID_REQUIRED");
    auto upload=std::unique_ptr<ImageUpload>(new ImageUpload());upload->module_=base;upload->input_=input;
    auto original=pin_file(input.original,upload->file_locks_);image_size(original);
    auto data=pin_file(input.data,upload->file_locks_);const auto dimensions=image_size(data);
    auto thumbnail=pin_file(input.thumbnail,upload->file_locks_);image_size(thumbnail);
    const bool sources_admitted=native_source_admitted(base,input.data.path)&&native_source_admitted(base,input.thumbnail.path);
    if(!sources_admitted){
        const auto root=native_working_root(base);
        const auto import=[&](const FileBinding& binding,const std::string& bytes,bool thumb){
            const auto original_path=std::filesystem::path(wide_path(binding.path));
            auto extension=original_path.extension().wstring();for(auto& c:extension)c=towlower(c);
            if(extension==L".jpeg")extension=L".jpg";
            const auto filename=std::wstring(thumb?L"thumb":L"data")+extension;
            const auto staged=sns_image_working_file::Import(root,input.request_id,filename,bytes,binding.sha256,digest);
            try{upload->working_files_.push_back(staged.wstring());}catch(...){DeleteFileW(staged.c_str());throw;}
            const auto encoded=staged.u8string();
            FileBinding imported{std::string(reinterpret_cast<const char*>(encoded.data()),encoded.size()),binding.sha256,binding.bytes};
            pin_file(imported,upload->file_locks_);
            if(!native_source_admitted(base,imported.path))throw std::runtime_error("SNS_WORKING_NATIVE_SOURCE_NOT_ADMITTED");
            return imported;
        };
        upload->input_.data=import(input.data,data,false);
        if(input.thumbnail.path==input.data.path&&input.thumbnail.sha256==input.data.sha256&&input.thumbnail.bytes==input.data.bytes)
            upload->input_.thumbnail=upload->input_.data;
        else upload->input_.thumbnail=import(input.thumbnail,thumbnail,true);
    }
    upload->width_=dimensions.first;upload->height_=dimensions.second;
    upload->client_id_="sns_image_"+input.request_id;
    void* allocation=fn<void*(*)(size_t)>(base,0x680d0fc)(0x1b0);if(!allocation)throw std::bad_alloc();
    std::memset(allocation,0,0x1b0);field<uintptr_t>(allocation,0)=reinterpret_cast<uintptr_t>(base)+0x87c0bf8;
    field<LONG>(allocation,8)=1;field<LONG>(allocation,12)=1;
    void* media=static_cast<char*>(allocation)+0x10;
    // Exact initialization at 572f43d..572f57f, including nested URL strings.
    for(size_t offset:{0x08,0x28,0x48,0x68,0x98,0xb8,0xe0,0x110,0x130,0x160})
        field<MsvcString>(media,offset)=MsvcString{};
    field<int>(media,0x94)=-1;upload->media_=media;upload->control_=allocation;
    field<unsigned>(media,0)=2;
    set_empty_string(base,field<MsvcString>(media,8),upload->client_id_);
    set_empty_string(base,field<MsvcString>(media,0x28),upload->input_.data.path);
    set_empty_string(base,field<MsvcString>(media,0x48),upload->input_.thumbnail.path);
    set_empty_string(base,field<MsvcString>(media,0x68),input.original.path);
    field<float>(media,0x88)=static_cast<float>(upload->width_);field<float>(media,0x8c)=static_cast<float>(upload->height_);
    // Build the SAME local request as task vtable+68, without running the task,
    // scheduling a CDN transfer, or calling SnsPost. Stock 5f19cd0 invokes this
    // builder; 5f19cdc tests request+3f0, and 5f1ad4f destroys it only if ready.
    // This preflight separates local request rejection from transfer failure
    // without spending the owner's one allowed upload attempt.
    OwnedShared task;Shared view{media,allocation};const unsigned mode=10;
    fn<Shared*(*)(Shared*,Shared*,const unsigned*)>(base,0x4e92680)(&task.value,&view,&mode);
    if(!task.value.ptr || !task.value.control ||
       reinterpret_cast<uintptr_t>(virt<void*>(task.value.ptr,0x68))!=reinterpret_cast<uintptr_t>(base)+0x5f1b9b0)
        throw std::runtime_error("SNS_IMAGE_REQUEST_BUILDER_ABI_MISMATCH");
    alignas(16) std::array<unsigned char,0x3f8> request;request.fill(0xaa);
    virt<void*(*)(void*,void*)>(task.value.ptr,0x68)(task.value.ptr,request.data());
    const bool request_ready=request[0x3f0]==1;
    if(request_ready)fn<void(*)(void*)>(base,0x98b250)(request.data());
    upload->diagnostics_json_=nlohmann::json{{"source","native_upload_diagnostic"},
        {"diagnosticRevision","local-request-preflight-v1"},{"completionEvidence",false},
        {"nativeReturned",false},{"requestBuilderReady",request_ready},{"nativeUploadInvoked",false},
        {"sourcePathsAdmitted",true},{"sourcePathsInitiallyAdmitted",sources_admitted},
        {"dispatchBinding",{{"requestId",input.request_id},{"account",input.account}}}}.dump();
    return upload;
}
UploadSnapshot InspectImageUploadOnWechatThread(const ImageUpload& upload) {
    image_anchors(upload.module_);require_account(upload.module_,upload.input_.account);
    auto* media=upload.media_;if(!media)throw std::runtime_error("SNS_IMAGE_MODEL_MISSING");
    UploadSnapshot out;out.request_id=upload.input_.request_id;out.account=upload.input_.account;
    out.client_id=read_string(field<MsvcString>(media,8));out.original_sha256=upload.input_.original.sha256;
    out.original_bytes=upload.input_.original.bytes;out.width=upload.width_;out.height=upload.height_;
    if(out.client_id!=upload.client_id_ || read_string(field<MsvcString>(media,0x28))!=upload.input_.data.path ||
       read_string(field<MsvcString>(media,0x48))!=upload.input_.thumbnail.path ||
       read_string(field<MsvcString>(media,0x68))!=upload.input_.original.path ||
       field<float>(media,0x88)!=static_cast<float>(upload.width_) || field<float>(media,0x8c)!=static_cast<float>(upload.height_))
        throw std::runtime_error("SNS_IMAGE_NATIVE_BINDING_CHANGED");
    out.media_type=field<unsigned>(media,0);out.attempted=upload.attempted_;out.finished=field<BYTE>(media,0x198)==1;
    out.native_result_string=read_string(field<MsvcString>(media,0x98));
    out.evidence_json=upload.evidence_json_;
    out.buffer={read_string(field<MsvcString>(media,0xb8)),field<uint64_t>(media,0xd8)};
    const auto& list=field<NativeVector>(media,0x180);
    const auto begin=reinterpret_cast<uintptr_t>(list.begin),end=reinterpret_cast<uintptr_t>(list.end),cap=reinterpret_cast<uintptr_t>(list.capacity);
    if((!begin&&(end||cap)) || end<begin || cap<end || (end-begin)%16 || (cap-begin)%16 || cap-begin>16*16)
        throw std::runtime_error("SNS_IMAGE_THUMBNAILS_INVALID");
    for(auto p=list.begin;p!=list.end;++p){if(!p->ptr || !p->control)throw std::runtime_error("SNS_IMAGE_THUMBNAIL_MISSING");
        out.thumbnails.push_back({read_string(field<MsvcString>(p->ptr,0)),field<uint64_t>(p->ptr,0x20)});}
    return out;
}
// SEH-guarded, layout-agnostic snapshot of one unknown element: a short hex
// head plus the raw words that would be size/capacity under the MsvcString
// layout. No dereference beyond the element itself, and no URL or text leaves
// this function unredacted.
struct NativeItemWords { unsigned char head[16]; unsigned long long at16; unsigned long long at24; unsigned long long at32; };
void probe_native_item_words(const void* address,NativeItemWords* out) noexcept {
    if(!out)return;
    for(size_t i=0;i<16;++i)out->head[i]=0;
    out->at16=out->at24=out->at32=0;
    if(!address)return;
    __try {
        const auto* bytes=reinterpret_cast<const unsigned char*>(address);
        for(size_t i=0;i<16;++i)out->head[i]=bytes[i];
        out->at16=*reinterpret_cast<const unsigned long long*>(bytes+16);
        out->at24=*reinterpret_cast<const unsigned long long*>(bytes+24);
        out->at32=*reinterpret_cast<const unsigned long long*>(bytes+32);
    } __except(EXCEPTION_EXECUTE_HANDLER) { out->at16=out->at24=out->at32=0; }
}

UploadSnapshot RunImageUploadOnWechatThread(ImageUpload& upload) {
#if !SNS_NATIVE_ENABLE_IMAGE_UPLOAD
    (void)upload;throw std::runtime_error("SNS_IMAGE_UPLOAD_DISABLED_PENDING_SCHEDULER_ACCEPTANCE");
#else
    // The HTTP caller reserves the original durable journal before dispatch.
    if(upload.attempted_)throw std::runtime_error("SNS_IMAGE_ALREADY_ATTEMPTED_INSPECT_ORIGINAL");
    image_anchors(upload.module_);require_account(upload.module_,upload.input_.account);
    const auto before=InspectImageUploadOnWechatThread(upload);
    if(before.finished || !before.buffer.url.empty() || !before.thumbnails.empty())throw std::runtime_error("SNS_IMAGE_EXPECTED_FRESH_MODEL");
    if(!upload.diagnostics_json_.empty() && !nlohmann::json::parse(upload.diagnostics_json_).value("requestBuilderReady",false))
        throw std::runtime_error("SNS_IMAGE_REQUEST_BUILD_REJECTED_NO_UPLOAD");
    OwnedShared root;auto base=upload.module_;
    // 425c0 is a global factory with a single return-buffer argument, not a
    // member function. Passing account_context as RCX would overwrite it.
    fn<Shared*(*)(Shared*)>(base,0x425c0)(&root.value);
    if(!root.value.ptr)throw std::runtime_error("SNS_IMAGE_SERVICE_ROOT_MISSING");
    OwnedShared sns,service;
    fn<Shared*(*)(void*,Shared*)>(base,0x32c900)(root.value.ptr,&sns.value);
    if(!sns.value.ptr)throw std::runtime_error("SNS_IMAGE_SNS_ROOT_MISSING");
    fn<Shared*(*)(void*,Shared*)>(base,0x2d350c0)(sns.value.ptr,&service.value);
    if(!service.value.ptr)throw std::runtime_error("SNS_IMAGE_UPLOAD_SERVICE_MISSING");
    Shared item{upload.media_,upload.control_};NativeVector media{&item,&item+1,&item+1};
    MsvcString client;set_empty_string(base,client,upload.client_id_);NativeUploadResult result;
    upload.attempted_=true;
    bool returned=false,client_needs_free=true;
    const auto free_client=[&]{if(client_needs_free){client_needs_free=false;free_string(base,client);}};
    using json=nlohmann::json;
    // Immutable binding of this dispatch, persisted with every diagnostic so a
    // later lookup can tell which original request/account/slot it belongs to
    // without re-reading the native model.
    const json dispatch_binding={{"requestId",upload.input_.request_id},{"account",upload.input_.account},
        {"originalSha256",upload.input_.original.sha256},{"originalBytes",upload.input_.original.bytes},
        {"imageIndex",upload.input_.image_index},{"imageCount",upload.input_.image_count},
        {"clientId",upload.client_id_},{"width",upload.width_},{"height",upload.height_}};
    json diagnostic={{"source","native_upload_diagnostic"},{"diagnosticRevision","image-task-result-v1"},
        {"completionEvidence",false},{"nativeReturned",false},
        {"dispatchBinding",dispatch_binding}};
    upload.diagnostics_json_=diagnostic.dump();
    try {
        fn<NativeUploadResult*(*)(void*,NativeUploadResult*,MsvcString*,NativeVector*)>(base,0x4e90530)(service.value.ptr,&result,&client,&media);
        returned=true;
        // Copy non-sensitive outcome fields before any inspection can throw
        // and before the native result is destroyed. No URLs or paths here.
        const auto begin=reinterpret_cast<uintptr_t>(result.errors.begin),end=reinterpret_cast<uintptr_t>(result.errors.end),cap=reinterpret_cast<uintptr_t>(result.errors.capacity);
        const bool valid=(!begin&&!end&&!cap)||(begin&&end>=begin&&cap>=end&&(end-begin)%sizeof(Shared)==0&&(cap-begin)%sizeof(Shared)==0);
        diagnostic["nativeReturned"]=true;diagnostic["nativeCode"]=result.code;
        diagnostic["otherItemsPresent"]=result.errors.begin!=result.errors.end;diagnostic["otherItemsCountValid"]=valid;
        if(valid)diagnostic["otherItemsCount"]=(end-begin)/sizeof(Shared);
        // Capture per-task numeric results before the native result destructor
        // releases its shared ownership. The aggregate code can be zero while
        // an individual image task carries a failure code.
        if(valid&&result.errors.begin!=result.errors.end){
            json items=json::array();const auto itemCount=(end-begin)/sizeof(Shared);
            for(size_t index=0;index<itemCount&&index<8;++index){
                json item={{"index",index}};
                const auto* element=reinterpret_cast<const Shared*>(begin)+index;
                item["objectPresent"]=element->ptr!=nullptr;
                if(element->ptr){
                    const auto task=sns_image_task_diagnostic::Read(element->ptr,reinterpret_cast<uintptr_t>(base));
                    item["taskDiagnosticReadable"]=task.readable;
                    item["imageTaskLayoutMatched"]=task.imageTask;
                    if(task.imageTask){
                        item["taskResultCode"]=task.resultCode;
                        item["taskStateAt128"]=task.stateAt128;
                        item["taskStateAt129"]=task.stateAt129;
                        item["taskResultCodeSource"]="native_image_task_callback_29cabd0_offset_210";
                    }
                    NativeItemWords words{};probe_native_item_words(element->ptr,&words);
                    static const char* hex="0123456789abcdef";std::string head;
                    for(size_t i=0;i<16;++i){head+=hex[words.head[i]>>4];head+=hex[words.head[i]&15];}
                    item["headHex"]=head;
                    item["wordAt16"]=words.at16;item["wordAt24"]=words.at24;item["wordAt32"]=words.at32;
                }
                items.push_back(item);
            }
            diagnostic["errorItems"]=items;
        }
        upload.diagnostics_json_=diagnostic.dump();
        auto snapshot=InspectImageUploadOnWechatThread(upload);
        // The native call may only queue the CDN transfer. Give the completion
        // callback a bounded window to fill MD5/buffer/thumbnails/+0x198, and
        // record how long it took so a real asynchronous completion is
        // distinguishable from a silently dropped one.
        if(!snapshot.finished){
            for(int waited=0;waited<5000;waited+=250){
                Sleep(250);
                snapshot=InspectImageUploadOnWechatThread(upload);
                diagnostic["waitedMs"]=waited+250;
                if(snapshot.finished)break;
            }
        }
        diagnostic["snapshotCaptured"]=true;diagnostic["finished"]=snapshot.finished;
        diagnostic["bufferPresent"]=!snapshot.buffer.url.empty();diagnostic["bufferLength"]=snapshot.buffer.url.size();
        diagnostic["thumbnailCount"]=snapshot.thumbnails.size();
        diagnostic["nativeMd5Present"]=!snapshot.native_result_string.empty();
        upload.diagnostics_json_=diagnostic.dump();
        const auto code=result.code;const bool has_other_items=result.errors.begin!=result.errors.end;
        // Stock call site 4eacc61 and destructor 4e945c0 agree on the complete
        // 0x68-byte result. A CGI-result destructor has a different layout.
        returned=false;fn<void(*)(NativeUploadResult*)>(base,0x4e945c0)(&result);
        if(code || has_other_items || !snapshot.finished || snapshot.buffer.url.empty() || snapshot.thumbnails.empty() || snapshot.native_result_string.empty())
            throw std::runtime_error("SNS_IMAGE_UPLOAD_RESULT_UNVERIFIED_INSPECT_ORIGINAL");
        json binding={{"requestId",snapshot.request_id},{"account",snapshot.account},{"originalSha256",snapshot.original_sha256},
            {"originalBytes",snapshot.original_bytes},{"clientId",snapshot.client_id},{"imageIndex",upload.input_.image_index},
            {"imageCount",upload.input_.image_count},{"width",snapshot.width},{"height",snapshot.height}};
        json thumbs=json::array();for(const auto& t:snapshot.thumbnails)thumbs.push_back({{"url",t.url},{"type",t.type}});
        const json copied={{"binding",binding},{"mediaType",snapshot.media_type},{"finished",snapshot.finished},
            {"nativeOutcome","success"},{"nativeError",code},{"buffer",{{"url",snapshot.buffer.url},{"type",snapshot.buffer.type}}},
            {"thumbs",thumbs},{"nativeResultString",snapshot.native_result_string}};
        // This validates detached native values. It still does not confirm a
        // server post and cannot activate a capability or authorize a send.
        const auto evidence=sns_image_upload_evidence::Verify(binding,copied,digest);
        snapshot.evidence_json=upload.evidence_json_=evidence.dump();
        free_client();
        return snapshot;
    } catch(...) {
        if(returned)fn<void(*)(NativeUploadResult*)>(base,0x4e945c0)(&result);
        free_client();
        // Keep the attempted bit. In particular this is never an instruction
        // to create another upload ID or to invoke the native sender again.
        throw;
    }
#endif
}
}
