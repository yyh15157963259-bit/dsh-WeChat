#pragma once
#include "native_sns_candidate.h"
#include <cstdint>
#include <vector>

// Internal candidate API. There is deliberately no capability advertisement or
// HTTP write route until the CDN scheduler/retry behavior has been accepted.
namespace sns_candidate::images_candidate {
struct FileBinding {
    std::string path, sha256;
    uint64_t bytes = 0;
};
struct ImageInput {
    std::string request_id, account;
    unsigned image_index = 0, image_count = 1;
    // Prepared local image files, not an inspection thumbnail or a sticker ID.
    // A caller must retain the original binding even if native preparation
    // creates a different data/thumbnail file.
    FileBinding original, data, thumbnail;
};
struct UploadedUrl { std::string url; uint64_t type = 0; };
struct UploadSnapshot {
    std::string request_id, account, client_id, original_sha256;
    uint64_t original_bytes = 0;
    unsigned width = 0, height = 0, media_type = 0;
    bool attempted = false, finished = false;
    // Native CDN-result MD5. This is distinct from original_sha256, and is
    // not proof that the uploaded rendition preserves the original bytes.
    std::string native_result_string;
    // A real completed native job must produce this evidence. Observing a
    // finished bit after uncertainty cannot fabricate it.
    std::string evidence_json;
    UploadedUrl buffer;
    std::vector<UploadedUrl> thumbnails;
    // Upload completion is never a server post receipt.
};
class ImageUpload {
public:
    ~ImageUpload();
    ImageUpload(const ImageUpload&) = delete;
    ImageUpload& operator=(const ImageUpload&) = delete;
    // Detached observations only: no native call and never completion evidence.
    const std::string& diagnostics_json() const noexcept { return diagnostics_json_; }
private:
    ImageUpload() = default;
    friend struct ImagePublishAccess;
    friend std::unique_ptr<ImageUpload> PrepareImageUploadOnWechatThread(HMODULE, const ImageInput&);
    friend UploadSnapshot InspectImageUploadOnWechatThread(const ImageUpload&);
    friend UploadSnapshot RunImageUploadOnWechatThread(ImageUpload&);
    HMODULE module_ = nullptr;
    void* media_ = nullptr;
    void* control_ = nullptr;
    std::vector<HANDLE> file_locks_;
    std::vector<std::wstring> working_files_;
    ImageInput input_;
    std::string client_id_;
    std::string evidence_json_;
    std::string diagnostics_json_;
    unsigned width_ = 0, height_ = 0;
    bool attempted_ = false;
};
// Reads/hashes and pins original/prepared files, validates static image headers,
// and creates the native media object. Does not queue a CDN task or publish.
std::unique_ptr<ImageUpload> PrepareImageUploadOnWechatThread(HMODULE, const ImageInput&);
UploadSnapshot InspectImageUploadOnWechatThread(const ImageUpload&);
// Compile gate defaults OFF. Even an enabled call requires durable reservation
// by its caller; it performs one upload job and never invokes SnsPost.
UploadSnapshot RunImageUploadOnWechatThread(ImageUpload&);
}
