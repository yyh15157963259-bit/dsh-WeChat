#pragma once
#include "native_sns_images_http.h"
#include "native_sns_image_publish_api.h"
#include "sns_image_post_journal.h"

namespace sns_image_publish_http {
using json = nlohmann::json;
namespace fs = std::filesystem;
namespace native = sns_candidate::images_candidate;
using Upload = std::shared_ptr<native::ImageUpload>;

struct Publication {
    std::string requestId, account, text, audience, digest;
    json media;
};

struct Backend {
    std::function<bool()> writeEnabled = native::ImagePostWriteEnabled;
    std::function<bool()> accountVerified;
    std::shared_ptr<sns_images_http::Store> uploads = sns_images_http::SharedStore();
    std::function<std::unique_ptr<sns_candidate::NativeJob>(std::function<void()>)> queue = [](auto callback) {
        return sns_candidate::QueueOnWechatContext(GetModuleHandleW(L"Weixin.dll"), std::move(callback));
    };
    std::function<void(const Publication&, std::vector<Upload>)> submit = [](const Publication& spec, std::vector<Upload> uploads) {
        const auto audience = spec.audience == "only_me" ? sns_candidate::Audience::OnlyMe : sns_candidate::Audience::Public;
        auto post = native::PrepareImagePostOnWechatThread(GetModuleHandleW(L"Weixin.dll"), spec.requestId,
            spec.account, spec.text, audience, std::move(uploads));
        native::SubmitImagePostOnWechatThread(*post);
    };
    std::chrono::milliseconds wait{12000};
};

inline Publication Parse(const json& input, bool submit) {
    using sns_image_post_journal::require;
    require(input.is_object(), "SNS_IMAGE_POST_INPUT_INVALID");
    Publication spec;
    spec.requestId = input.value("requestId", "");
    spec.account = input.value("expectedAccount", "");
    require(sns_text_http::valid_id(spec.requestId) && spec.account == sns_text_http::RobotAccount(),
        "SNS_IMAGE_POST_ORIGINAL_ID_OR_ACCOUNT_INVALID");
    require(input.size() == (submit ? 6u : 2u), "SNS_IMAGE_POST_INPUT_FIELDS_INVALID");
    if (!submit) return spec;

    spec.text = input.at("text").get<std::string>();
    spec.audience = input.at("audience").get<std::string>();
    spec.digest = input.at("digest").get<std::string>();
    spec.media = input.at("media");
    require(sns_image_upload_evidence::hex(spec.digest, 64) && (spec.audience == "public" || spec.audience == "only_me") &&
        spec.text.size() <= 2000 && spec.text.find('\0') == std::string::npos && spec.media.is_array() &&
        !spec.media.empty() && spec.media.size() <= 9, "SNS_IMAGE_POST_INPUT_INVALID");
    for (const auto& media : spec.media) {
        sns_image_upload_evidence::keys(media, {"uploadRef", "sha256", "buffer", "thumbs"});
        require(sns_image_upload_evidence::hex(media.at("sha256").get<std::string>(), 64), "SNS_IMAGE_POST_MEDIA_HASH_INVALID");
    }
    return spec;
}

inline std::vector<Upload> RetainCompletedUploads(const Publication& spec, sns_images_http::Store& store) {
    using sns_image_post_journal::require;
    std::vector<Upload> uploads;
    std::lock_guard lock(store.mutex);
    for (size_t index = 0; index < spec.media.size(); ++index) {
        const auto& media = spec.media[index];
        const auto sha = media.at("sha256").get<std::string>();
        // Same ID derivation as the DSH gateway. Content-addressed evidence
        // from a different publication or slot cannot be borrowed here.
        const auto id = sns_text_http::sha256(spec.requestId + ":" + std::to_string(index) + ":" + sha).substr(0, 32);
        const auto found = store.states.find(id);
        require(found != store.states.end(), "SNS_IMAGE_POST_ORIGINAL_UPLOAD_NOT_RETAINED");
        auto& state = *found->second;
        std::lock_guard stateLock(state.mutex);
        require(state.id == id && state.account == spec.account && state.finished && state.reserved &&
            state.phase == "uploaded" && state.upload && state.evidence.is_object(), "SNS_IMAGE_POST_UPLOAD_NOT_COMPLETE");

        const auto& evidence = state.evidence;
        const auto& copied = evidence.at("payload");
        const auto& binding = copied.at("binding");
        sns_image_upload_evidence::Verify(binding, copied, sns_text_http::sha256, &evidence);
        require(binding.at("requestId") == id && binding.at("account") == spec.account &&
            binding.at("imageIndex") == index && binding.at("imageCount") == spec.media.size() &&
            binding.at("originalSha256") == sha, "SNS_IMAGE_POST_UPLOAD_BINDING_MISMATCH");
        const json expected = {{"uploadRef", evidence.at("uploadRef")}, {"sha256", sha},
            {"buffer", copied.at("buffer")}, {"thumbs", copied.at("thumbs")}};
        require(expected == media, "SNS_IMAGE_POST_UPLOAD_REFERENCE_MISMATCH");
        uploads.push_back(state.upload);
    }
    return uploads;
}

struct Job {
    std::mutex mutex;
    std::condition_variable changed;
    long long finishedAt = 0;
    std::unique_ptr<sns_candidate::NativeJob> handle;
};
struct Jobs {
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<Job>> active;
};

// The strict XmlLite receipt verifier (sns_image_post_xml/sns_image_post_response)
// is compiled into this translation unit and wired to publish/result. This flag
// advertises the compiled verifier, not an observed server receipt.
inline bool ReceiptVerifierWired() { return true; }

inline void Respond(httplib::Response& response, int status, const json& result) {
    response.status = status;
    response.set_content(result.dump(), "application/json");
}

inline void ReadResult(httplib::Response& response, const fs::path& directory, const Publication& spec) {
    auto result = sns_image_post_journal::ReadOriginal(directory, spec.requestId, spec.account, sns_text_http::sha256);
    if (result.value("confirmed", false)) {
        Respond(response, 200, result);
        return;
    }
    const auto admission = sns_image_post_journal::file(directory, spec.requestId, ".admission.json");
    const auto failure = sns_image_post_journal::file(directory, spec.requestId, ".failure.json");
    if (fs::exists(admission)) {
        const auto recorded = sns_text_http::read_journal(admission);
        sns_image_post_journal::require(recorded.at("requestId") == spec.requestId && recorded.at("account") == spec.account,
            "SNS_IMAGE_POST_ADMISSION_BINDING_MISMATCH");
        if (result.value("error", "") == "SNS_IMAGE_POST_ORIGINAL_NOT_FOUND") {
            result.erase("error");
            result["phase"] = "publication_admitted";
            result["account"] = spec.account;
        }
        if (fs::exists(failure)) {
            const auto stopped = sns_text_http::read_journal(failure);
            sns_image_post_journal::require(stopped.at("requestId") == spec.requestId && stopped.at("account") == spec.account,
                "SNS_IMAGE_POST_FAILURE_BINDING_MISMATCH");
            result["phase"] = "publication_uncertain";
            if (!result.contains("error")) result["error"] = stopped.at("error");
        }
        Respond(response, 202, result);
        return;
    }
    Respond(response, result.value("error", "") == "SNS_IMAGE_POST_ORIGINAL_NOT_FOUND" ? 404 : 202, result);
}

inline void RecordFailure(const fs::path& directory, const Publication& spec, const char* error) noexcept {
    try {
        sns_image_post_journal::create(sns_image_post_journal::file(directory, spec.requestId, ".failure.json"),
            {{"requestId", spec.requestId}, {"account", spec.account}, {"error", error}});
    } catch (...) {
        // The flushed admission survives even if a secondary diagnosis fails.
    }
}

inline void Register(httplib::Server& server, std::function<bool(const httplib::Request&, httplib::Response&)> authorized,
    const fs::path& directory, Backend backend) {
    auto jobs = std::make_shared<Jobs>();
    server.Post("/WeChatAgent/Sns/images/result", [authorized, directory, verifyAccount = backend.accountVerified](const auto& req, auto& res) {
        if (!authorized(req, res)) return;
        try {
            sns_image_post_journal::require(verifyAccount && verifyAccount(), "SNS_IMAGE_POST_ACCOUNT_UNVERIFIED");
            sns_image_post_journal::require(req.body.size() <= 1024, "SNS_IMAGE_POST_RESULT_TOO_LARGE");
            ReadResult(res, directory, Parse(json::parse(req.body), false));
        } catch (const std::exception& e) {
            Respond(res, 409, {{"confirmed", false}, {"doNotResubmit", true}, {"error", e.what()}});
        }
    });
    server.Post("/WeChatAgent/Sns/images/publish", [authorized, directory, jobs, backend](const auto& req, auto& res) {
        if (!authorized(req, res)) return;
        try {
            sns_image_post_journal::require(backend.accountVerified && backend.accountVerified(), "SNS_IMAGE_POST_ACCOUNT_UNVERIFIED");
            sns_image_post_journal::require(req.body.size() <= 256 * 1024, "SNS_IMAGE_POST_INPUT_TOO_LARGE");
            const auto body = json::parse(req.body);
            const auto spec = Parse(body, true);
            const auto payloadHash = sns_text_http::sha256(body.dump());
            const auto admission = sns_image_post_journal::file(directory, spec.requestId, ".admission.json");
            auto job = std::make_shared<Job>();
            std::vector<Upload> uploads;
            {
                std::lock_guard lock(jobs->mutex);
                if (fs::exists(admission)) {
                    const auto previous = sns_text_http::read_journal(admission);
                    sns_image_post_journal::require(previous.at("payloadHash") == payloadHash, "SNS_IMAGE_POST_REQUEST_CONFLICT");
                    ReadResult(res, directory, spec);
                    return;
                }
                if (fs::exists(sns_image_post_journal::file(directory, spec.requestId, ".reserve.json"))) {
                    Respond(res, 409, {{"confirmed", false}, {"doNotResubmit", true}, {"error", "SNS_IMAGE_POST_QUERY_ORIGINAL_ONLY"}});
                    return;
                }
                sns_image_post_journal::require(backend.writeEnabled(), "SNS_IMAGE_POST_DISABLED_PENDING_SERVER_ACCEPTANCE");
                uploads = RetainCompletedUploads(spec, *backend.uploads);
                for (auto it = jobs->active.begin(); it != jobs->active.end();) {
                    const auto current = it->second;
                    std::lock_guard jobLock(current->mutex);
                    if (current->finishedAt && sns_text_http::now() - current->finishedAt > 30) it = jobs->active.erase(it);
                    else ++it;
                }
                sns_image_post_journal::require(jobs->active.size() < 64, "SNS_IMAGE_POST_JOB_CAPACITY");
                // Create-new and flush before any queue/submit, including when
                // the worker returns after the HTTP client's wait expires.
                sns_image_post_journal::create(admission, {{"requestId", spec.requestId}, {"account", spec.account}, {"payloadHash", payloadHash}});
                jobs->active.emplace(spec.requestId, job);
            }
            try {
                std::weak_ptr<Job> weak = job;
                auto handle = backend.queue([weak, directory, spec, uploads = std::move(uploads), submit = backend.submit]() mutable {
                    auto job = weak.lock();
                    if (!job) return;
                    try { submit(spec, std::move(uploads)); }
                    catch (...) { RecordFailure(directory, spec, "SNS_IMAGE_POST_NATIVE_OUTCOME_UNCONFIRMED"); }
                    { std::lock_guard lock(job->mutex); job->finishedAt = sns_text_http::now(); }
                    job->changed.notify_all();
                });
                std::lock_guard lock(job->mutex);
                job->handle = std::move(handle);
            } catch (...) {
                RecordFailure(directory, spec, "SNS_IMAGE_POST_QUEUE_OUTCOME_UNCONFIRMED");
            }
            std::unique_lock lock(job->mutex);
            job->changed.wait_for(lock, backend.wait, [&] { return job->finishedAt != 0; });
            lock.unlock();
            ReadResult(res, directory, spec);
        } catch (const std::exception& e) {
            Respond(res, 409, {{"confirmed", false}, {"doNotResubmit", true}, {"error", e.what()}});
        }
    });
}
}
