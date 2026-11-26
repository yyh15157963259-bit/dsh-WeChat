#pragma once
#include "native_sns_images_api.h"
namespace sns_candidate::images_candidate {
bool ImagePostWriteEnabled() noexcept;
struct ImagePostPreview {
    std::string request_id,account,client_id,text,xml,request_wire,binding_json;
    Audience audience=Audience::OnlyMe;
    std::vector<std::string> upload_evidence;
};
struct ImagePostResponse {
    std::string request_id,account,client_id,protobuf;
    int transport_type=0,transport_code=0;
    std::string binding_sha256,receipt_json,receipt_error;
};
class ImagePost {
public:
    ~ImagePost();
    ImagePost(const ImagePost&)=delete;
    ImagePost& operator=(const ImagePost&)=delete;
    const ImagePostPreview& preview()const{return preview_;}
    bool attempted()const{return attempted_;}
    const ImagePostResponse& original_response()const{return response_;}
private:
    ImagePost()=default;
    friend std::unique_ptr<ImagePost> PrepareImagePostOnWechatThread(HMODULE,const std::string&,const std::string&,const std::string&,Audience,std::vector<std::shared_ptr<ImageUpload>>);
    friend ImagePostResponse SubmitImagePostOnWechatThread(ImagePost&);
    HMODULE module_{};void* model_{};void* control_{};
    ImagePostPreview preview_;bool attempted_=false;
    ImagePostResponse response_;
    std::vector<std::shared_ptr<ImageUpload>> uploads_;
};
// Uses actual native uploaded media objects, retaining original file locks.
// No upload occurs here. There must be no partial/uncertain upload evidence.
std::unique_ptr<ImagePost> PrepareImagePostOnWechatThread(HMODULE,const std::string& requestId,
    const std::string& account,const std::string& text,Audience,std::vector<std::shared_ptr<ImageUpload>>);
// One raw SnsPost RPC, retries=0. The API durably reserves the sealed original
// before dispatch, retains transport/response, and only returns a receipt after
// strict original/XML verification and persistence. Compile gate defaults OFF.
ImagePostResponse SubmitImagePostOnWechatThread(ImagePost&);
// Disk/original-only lookup, no model creation, reservation, native RPC or retry.
std::string ReadImagePostOriginalResultOnWechatThread(HMODULE,const std::string& requestId,const std::string& account);
}
