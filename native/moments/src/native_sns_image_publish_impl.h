#pragma once
// Include AFTER native_sns_images_impl.h and native_sns_comments_impl.h.
#include "native_sns_image_publish_api.h"
#include "sns_wire.h"
#include "sns_image_post_response.h"
#include "sns_image_post_journal.h"
#ifndef SNS_NATIVE_ENABLE_IMAGE_PUBLISH
#define SNS_NATIVE_ENABLE_IMAGE_PUBLISH 0
#endif
namespace sns_candidate::images_candidate {
bool ImagePostWriteEnabled() noexcept { return SNS_NATIVE_ENABLE_IMAGE_PUBLISH != 0; }
struct ImagePublishAccess {
    static Shared media(const ImageUpload& u){return {u.media_,u.control_};}
    static const ImageInput& input(const ImageUpload& u){return u.input_;}
    static HMODULE module(const ImageUpload& u){return u.module_;}
};
namespace {
std::filesystem::path image_post_journal_directory(){
 wchar_t path[32768];const auto size=GetModuleFileNameW(nullptr,path,32768);
 if(!size||size>=32768)throw std::runtime_error("SNS_IMAGE_POST_JOURNAL_LOCATION_UNAVAILABLE");
 return std::filesystem::path(std::wstring(path,size)).parent_path()/"sns-native-image-post-journal";
}
void post_anchors(HMODULE base){
    guard(base);
    const BYTE start[]={0x55,0x41,0x57,0x41,0x56,0x41,0x55};
    const BYTE metadataStart[]={0x55,0x41,0x57,0x41,0x56,0x56,0x57,0x53};
    if(std::memcmp(fn<const void*>(base,0x4eb0b90),start,sizeof(start)) ||
       std::memcmp(fn<const void*>(base,0x2e57b0),metadataStart,sizeof(metadataStart)) ||
       *fn<uintptr_t*>(base,0x8b3df78+0x48)!=reinterpret_cast<uintptr_t>(base)+0x4dbe1b0 ||
       *fn<uintptr_t*>(base,0x8b3dff8+0x48)!=reinterpret_cast<uintptr_t>(base)+0x4dc0290)
        throw std::runtime_error("SNS_IMAGE_POST_ABI_MISMATCH");
}
std::string image_post_xml(HMODULE base,void* model){
    MsvcString xml;fn<MsvcString*(*)(void*,MsvcString*)>(base,0x3ec68c0)(model,&xml);
    try{auto out=read_string(xml);free_string(base,xml);return out;}
    catch(...){free_string(base,xml);throw;}
}
// Confirmed mappings: request.field2 SKBuiltinBuffer contains XML (len1,
// bytes2), field7 is native model clientId+40; field5 is only-me boolean.
// Stock 4eaf130 invokes this provider with selector zero. Preserve its current
// output without interpreting it, logging it, or inventing replacement values.
std::string image_post_metadata(HMODULE base){
    MsvcString value;
    std::string bytes;
    try{fn<void(*)(MsvcString*,unsigned)>(base,0x2e57b0)(&value,0);bytes=read_string(value);}
    catch(...){free_string(base,value);throw;}
    free_string(base,value);return bytes;
}
std::string image_post_wire(const ImagePostPreview& p,const std::string& metadata){
    using sns_wire::integer;using sns_wire::bytes;
    auto wire=bytes(2,integer(1,p.xml.size())+bytes(2,p.xml))+integer(3,0)+
        integer(5,p.audience==Audience::OnlyMe?1:0)+integer(6,0)+bytes(7,p.client_id)+
        integer(9,0)+integer(13,0)+integer(16,0);
    if(!metadata.empty())wire+=bytes(28,integer(1,metadata.size())+bytes(2,metadata));
    return wire+integer(38,0);
}
void native_wire_string(HMODULE base,MsvcString& target,const std::string& wire){
    if(wire.size()<4095){set_empty_string(base,target,wire);return;}
    if(wire.size()>1024*1024)throw std::runtime_error("SNS_IMAGE_POST_REQUEST_TOO_LARGE");
    void* allocation=fn<void*(*)(size_t)>(base,0x680d0fc)(wire.size()+40);
    if(!allocation)throw std::bad_alloc();
    auto aligned=(reinterpret_cast<uintptr_t>(allocation)+39)&~uintptr_t(31);
    reinterpret_cast<void**>(aligned)[-1]=allocation;
    *reinterpret_cast<void**>(target.data)=reinterpret_cast<void*>(aligned);
    target.capacity=wire.size();target.size=wire.size();
    std::memcpy(reinterpret_cast<void*>(aligned),wire.c_str(),wire.size()+1);
}
}
ImagePost::~ImagePost(){Shared p{model_,control_};drop(p);}
std::unique_ptr<ImagePost> PrepareImagePostOnWechatThread(HMODULE base,const std::string& requestId,
        const std::string& expected,const std::string& text,Audience audience,std::vector<std::shared_ptr<ImageUpload>> uploads){
    post_anchors(base);require_account(base,expected);
    if(!hex_string(requestId,32)||uploads.empty()||uploads.size()>9||text.size()>2000||text.find('\0')!=std::string::npos||
       (audience!=Audience::Public&&audience!=Audience::OnlyMe)||
       (!text.empty()&&!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0)))
        throw std::runtime_error("SNS_IMAGE_POST_INPUT_INVALID");
    auto post=std::unique_ptr<ImagePost>(new ImagePost());post->module_=base;post->uploads_=std::move(uploads);
    auto& preview=post->preview_;preview.request_id=requestId;preview.account=expected;preview.text=text;preview.audience=audience;
    std::vector<nlohmann::json> originalBindings;
    for(size_t i=0;i<post->uploads_.size();++i){const auto& u=post->uploads_[i];
        if(!u||ImagePublishAccess::module(*u)!=base)throw std::runtime_error("SNS_IMAGE_POST_UPLOAD_MISSING");
        auto snapshot=InspectImageUploadOnWechatThread(*u);const auto& input=ImagePublishAccess::input(*u);
        if(snapshot.account!=expected||!snapshot.attempted||!snapshot.finished||snapshot.evidence_json.empty()||
           input.image_index!=i||input.image_count!=post->uploads_.size())
            throw std::runtime_error("SNS_IMAGE_POST_UPLOAD_BINDING_MISMATCH");
        preview.upload_evidence.push_back(snapshot.evidence_json);
        originalBindings.push_back({{"requestId",input.request_id},{"account",input.account},{"originalSha256",input.original.sha256},
            {"originalBytes",input.original.bytes},{"clientId",snapshot.client_id},{"imageIndex",input.image_index},
            {"imageCount",input.image_count},{"width",snapshot.width},{"height",snapshot.height}});
    }
    void* control=fn<void*(*)(size_t)>(base,0x680d0fc)(0x298);if(!control)throw std::bad_alloc();
    std::memset(control,0,0x298);field<uintptr_t>(control,0)=reinterpret_cast<uintptr_t>(base)+0x85c6488;
    field<LONG>(control,8)=1;field<LONG>(control,12)=1;
    auto* model=static_cast<char*>(control)+16;
    fn<void*(*)(void*,unsigned)>(base,0x3ec5290)(model,6);post->model_=model;post->control_=control;
    if(field<unsigned>(model,0x34)!=6||field<void*>(model,0x118)||field<void*>(model,0x120)||field<void*>(model,0x128))
        throw std::runtime_error("SNS_IMAGE_POST_MODEL_INIT_MISMATCH");
    field<unsigned>(model,0x30)=1;field<unsigned>(model,0x228)=static_cast<unsigned>(audience);
    set_empty_string(base,field<MsvcString>(model,0x60),text);
    auto* entries=static_cast<Shared*>(fn<void*(*)(size_t)>(base,0x680d0fc)(post->uploads_.size()*sizeof(Shared)));
    if(!entries)throw std::bad_alloc();
    auto& list=field<NativeVector>(model,0x118);list={entries,entries,entries+post->uploads_.size()};
    for(const auto& upload:post->uploads_){Shared entry=ImagePublishAccess::media(*upload);InterlockedIncrement(&field<volatile LONG>(entry.control,8));*list.end++=entry;}
    void* context=account_context(base);field<unsigned>(model,0x38)=virt<unsigned(*)(void*)>(context,0x48)(context);
    preview.client_id=read_string(field<MsvcString>(model,0x40));
    if(preview.client_id.empty())throw std::runtime_error("SNS_IMAGE_POST_CLIENT_ID_MISSING");
    fn<void(*)(void*)>(base,0x3ec7480)(model);
    if(!field<void*>(model,8)||!field<void*>(model,16))throw std::runtime_error("SNS_IMAGE_POST_OBJECT_MISSING");
    preview.xml=image_post_xml(base,model);preview.request_wire=image_post_wire(preview,image_post_metadata(base));
    std::vector<nlohmann::json> evidence;
    for(const auto& value:preview.upload_evidence)evidence.push_back(nlohmann::json::parse(value));
    preview.binding_json=sns_image_post_binding::Create(preview.request_id,preview.account,preview.client_id,
        preview.text,preview.audience==Audience::OnlyMe?"only_me":"public",preview.xml,preview.request_wire,evidence,originalBindings,digest).dump();
    return post;
}
ImagePostResponse SubmitImagePostOnWechatThread(ImagePost& post){
#if !SNS_NATIVE_ENABLE_IMAGE_PUBLISH
    (void)post;throw std::runtime_error("SNS_IMAGE_POST_DISABLED_PENDING_REQUEST_RECEIPT_ACCEPTANCE");
#else
    if(post.attempted_)throw std::runtime_error("SNS_IMAGE_POST_ALREADY_ATTEMPTED_INSPECT_ORIGINAL");
    auto base=post.module_;post_anchors(base);require_account(base,post.preview_.account);
    const auto& p=post.preview_;
    const auto sealed=nlohmann::json::parse(p.binding_json);
    const auto& immutable=sns_image_post_binding::Validate(sealed,digest);
    if(immutable.at("requestId")!=p.request_id||immutable.at("account")!=p.account||immutable.at("clientId")!=p.client_id||
       immutable.at("xmlSha256")!=digest(p.xml)||immutable.at("requestWireSha256")!=digest(p.request_wire))
        throw std::runtime_error("SNS_IMAGE_POST_ORIGINAL_BINDING_CHANGED");
    if(read_string(field<MsvcString>(post.model_,0x40))!=p.client_id||image_post_xml(base,post.model_)!=p.xml||
       read_string(field<MsvcString>(post.model_,0x60))!=p.text||field<unsigned>(post.model_,0x228)!=static_cast<unsigned>(p.audience))
        throw std::runtime_error("SNS_IMAGE_POST_PREVIEW_CHANGED");
    for(size_t i=0;i<post.uploads_.size();++i)if(InspectImageUploadOnWechatThread(*post.uploads_[i]).evidence_json!=p.upload_evidence[i])
        throw std::runtime_error("SNS_IMAGE_POST_UPLOAD_CHANGED");
    alignas(8) unsigned char request[0x1a0]{};fn<void*(*)(void*)>(base,0x4da2bb0)(request);
    struct RequestCleanup{void* p;~RequestCleanup(){virt<void(*)(void*,unsigned)>(p,0)(p,0);}} cleanup{request};
    MsvcString input;native_wire_string(base,input,p.request_wire);bool parsed=false;
    try{parsed=fn<bool(*)(void*,const MsvcString*)>(base,0x5d9f00)(request,&input);}catch(...){free_string(base,input);throw;}
    free_string(base,input);if(!parsed)throw std::runtime_error("SNS_IMAGE_POST_PROTOBUF_REJECTED");
    const auto size=virt<size_t(*)(void*)>(request,0x40)(request);std::string roundtrip(size,'\0');
    if(size!=p.request_wire.size()||fn<char*(*)(void*,char*)>(base,0x5da0b0)(request,roundtrip.data())!=roundtrip.data()+size||roundtrip!=p.request_wire)
        throw std::runtime_error("SNS_IMAGE_POST_REQUEST_CHANGED");
    comments_candidate::CgiOptions options;options.retries=0;MsvcString extra;comments_candidate::CgiResult result;
    struct ResultCleanup{HMODULE b;comments_candidate::CgiResult& r;~ResultCleanup(){drop(r.response);free_string(b,r.message);}} resultCleanup{base,result};
    void* context=account_context(base);void* baseRequest=virt<void*(*)(void*)>(context,0x10)(context);
    if(!baseRequest)throw std::runtime_error("SNS_IMAGE_POST_ACCOUNT_UNAVAILABLE");
    const auto journal=image_post_journal_directory();
    sns_image_post_journal::Reserve(journal,sealed,digest);
    sns_image_post_journal::Dispatch(journal,sealed,digest);
    post.attempted_=true;
    post.response_.request_id=p.request_id;post.response_.account=p.account;post.response_.client_id=p.client_id;
    post.response_.binding_sha256=sealed.at("bindingSha256").get<std::string>();
    fn<comments_candidate::CgiResult*(*)(comments_candidate::CgiResult*,void*,void*,const MsvcString*,const comments_candidate::CgiOptions*)>
        (base,0x4eb0b90)(&result,baseRequest,request,&extra,&options);
    post.response_.transport_type=result.type;post.response_.transport_code=result.code;
    sns_image_post_journal::NativeReturn(journal,sealed,result.type,result.code);
    require_account(base,p.account);
    if(result.type||result.code)throw std::runtime_error("SNS_IMAGE_POST_NATIVE_RESULT_UNCERTAIN_INSPECT_ORIGINAL");
    auto* response=result.response.ptr;
    if(!response||field<uintptr_t>(response,0)!=reinterpret_cast<uintptr_t>(base)+0x8b3dff8)
        throw std::runtime_error("SNS_IMAGE_POST_RESPONSE_TYPE_MISMATCH");
    const auto count=virt<size_t(*)(void*)>(response,0x40)(response);
    if(!count||count>8*1024*1024)throw std::runtime_error("SNS_IMAGE_POST_RESPONSE_SIZE_INVALID");
    std::string raw(count,'\0');
    if(fn<char*(*)(void*,char*)>(base,0x5da0b0)(response,raw.data())!=raw.data()+count)
        throw std::runtime_error("SNS_IMAGE_POST_RESPONSE_SERIALIZATION_FAILED");
    // Preserve original raw bytes before strict verification can reject them.
    // A later original-result reader may inspect these, never resubmit.
    post.response_.protobuf=std::move(raw);
    try{
        sns_image_post_journal::Response(journal,sealed,post.response_.protobuf,digest);
        const auto receipt=sns_image_post_response::Verify(post.response_.protobuf,sealed,p.request_id,p.account,p.client_id,digest);
        sns_image_post_journal::create(sns_image_post_journal::file(journal,p.request_id,".receipt.json"),receipt);
        post.response_.receipt_json=receipt.dump();
    }
    catch(const std::exception& e){post.response_.receipt_error=e.what();throw;}
    return post.response_;
#endif
}
std::string ReadImagePostOriginalResultOnWechatThread(HMODULE base,const std::string& requestId,const std::string& expected){
    post_anchors(base);require_account(base,expected);
    return sns_image_post_journal::ReadOriginal(image_post_journal_directory(),requestId,expected,digest).dump();
}
}
