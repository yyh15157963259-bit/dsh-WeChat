#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <memory>
#include <functional>
#include <string>

// Candidate ABI for exactly Weixin 4.1.10.27. Not a live-accepted sender.
// Calls must run through the host's verified WeChat execution context.
namespace sns_candidate {
class NativeJob {
public:
    ~NativeJob();
    NativeJob(const NativeJob&) = delete;
    NativeJob& operator=(const NativeJob&) = delete;
private:
    NativeJob() = default;
    friend std::unique_ptr<NativeJob> QueueOnWechatContext(HMODULE, std::function<void()>);
    void* scope_owner_ = nullptr;
    void* scope_control_ = nullptr;
    void* job_ = nullptr;
    void* job_control_ = nullptr;
};
// Mirrors co_launch used by SNS service. Callable from a host worker; callback
// runs in the native context. Retain returned job and the containing module.
// Callback must catch exceptions and store an explicit result for the caller.
std::unique_ptr<NativeJob> QueueOnWechatContext(HMODULE, std::function<void()> callback);
enum class Audience : unsigned { Public = 1, OnlyMe = 2 };
struct Preview {
    std::string account, client_id, xml;
    unsigned content_style = 0, audience = 0, origin = 0;
    bool native_object_ready = false;
};
class Draft {
public:
    ~Draft();
    Draft(const Draft&) = delete;
    Draft& operator=(const Draft&) = delete;
    const Preview& preview() const { return preview_; }
    bool native_attempted() const { return attempted_; }
private:
    Draft() = default;
    friend std::unique_ptr<Draft> PrepareTextOnWechatThread(HMODULE, const std::string&, const std::string&, Audience);
    friend void SubmitTextOnWechatThread(Draft&);
    HMODULE module_ = nullptr;
    void* object_ = nullptr;
    void* control_ = nullptr;
    Preview preview_;
    std::string text_;
    bool attempted_ = false;
};
// Full on-disk SHA-256 and loaded instruction/vtable anchors are checked first.
// This constructs native data and XML, with no SnsPost call.
std::unique_ptr<Draft> PrepareTextOnWechatThread(HMODULE module,
    const std::string& expected_account, const std::string& utf8_text, Audience audience);
// Disabled unless built with SNS_NATIVE_ENABLE_SUBMIT=1. A returned call means
// dispatched only; use a new server SNS ID/account/content receipt for delivery.
// Each Draft permits one attempt; exceptions/timeouts must not trigger a resend.
void SubmitTextOnWechatThread(Draft& draft);
}
