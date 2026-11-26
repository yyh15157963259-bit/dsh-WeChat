#include "native_sns_candidate.h"
#include <wincrypt.h>
#include <array>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <vector>
#pragma comment(lib, "Advapi32.lib")
#ifndef SNS_NATIVE_ENABLE_SUBMIT
#define SNS_NATIVE_ENABLE_SUBMIT 0
#endif
namespace sns_candidate {
namespace {
constexpr char kHash[] = "f487e4f56930456a25fb0d7b058c77e2dcd364e268d49bdfff4dc0e3be26ba36";
struct Shared { void* ptr{}; void* control{}; };
static_assert(sizeof(Shared) == 16);
struct MsvcString { char data[16]{}; size_t size{}; size_t capacity{15}; };
static_assert(sizeof(MsvcString) == 32);
struct CoOptions {
    MsvcString name;
    void* option0{}; void* option1{}; void* option2{};
    int priority{-1}; int flags{(-2147483647 - 1)};
};
static_assert(sizeof(CoOptions) == 64);
static_assert(sizeof(std::function<void()>) == 64, "Native std::function ABI must be x64 release MSVC");
template<class F> F fn(HMODULE base, size_t rva) {
    return reinterpret_cast<F>(reinterpret_cast<uintptr_t>(base) + rva);
}
template<class T> T& field(void* p, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<char*>(p) + offset);
}
template<class F> F virt(void* p, size_t offset) {
    if (!p) throw std::runtime_error("Native service unavailable");
    return reinterpret_cast<F>(*reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(p) + offset));
}
void drop(Shared& p) {
    auto control = p.control; p = {};
    if (!control) return;
    if (InterlockedDecrement(&field<volatile LONG>(control, 8)) == 0) {
        virt<void(*)(void*)>(control, 0)(control);
        if (InterlockedDecrement(&field<volatile LONG>(control, 12)) == 0)
            virt<void(*)(void*)>(control, 8)(control);
    }
}
struct OwnedShared { Shared value; ~OwnedShared() { drop(value); } };
std::string read_string(const MsvcString& s) {
    if (s.size > s.capacity || s.size > 1024 * 1024) throw std::runtime_error("Bad native string");
    const char* data = s.capacity < 16 ? s.data : *reinterpret_cast<const char* const*>(s.data);
    if (!data && s.size) throw std::runtime_error("Null native string");
    return s.size ? std::string(data, s.size) : std::string();
}
void free_string(HMODULE base, MsvcString& s) {
    if (s.capacity >= 16) {
        void* data = *reinterpret_cast<void**>(s.data);
        if (s.capacity + 1 >= 4096) {
            void* allocation = static_cast<void**>(data)[-1];
            const auto delta = reinterpret_cast<uintptr_t>(data) - reinterpret_cast<uintptr_t>(allocation);
            if (delta < 8 || delta > 39) throw std::runtime_error("Bad native aligned allocation");
            data = allocation;
        }
        fn<void(*)(void*)>(base, 0x680d140)(data);
    }
    s = {};
}
void set_empty_string(HMODULE base, MsvcString& target, const std::string& value) {
    if (target.size != 0 || target.capacity != 15) throw std::runtime_error("Expected empty native string");
    if (value.size() <= 15) std::memcpy(target.data, value.c_str(), value.size() + 1);
    else {
        // The native destructor's small-allocation path requires <4096 bytes.
        if (value.size() >= 4095) throw std::runtime_error("Text allocation too large");
        void* data = fn<void*(*)(size_t)>(base, 0x680d0fc)(value.size() + 1);
        if (!data) throw std::bad_alloc();
        std::memcpy(data, value.c_str(), value.size() + 1);
        *reinterpret_cast<void**>(target.data) = data;
        target.capacity = value.size();
    }
    target.size = value.size();
}
std::string hash_file(HMODULE module) {
    std::vector<wchar_t> path(32768);
    DWORD length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length == path.size()) throw std::runtime_error("Module path unavailable");
    std::ifstream in(std::wstring(path.data(), length), std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read module file");
    HCRYPTPROV provider{}; HCRYPTHASH hash{};
    if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT))
        throw std::runtime_error("Cannot acquire hash provider");
    if (!CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash)) {
        CryptReleaseContext(provider, 0); throw std::runtime_error("Cannot create hash");
    }
    bool ok = true; std::array<char, 65536> buffer;
    while (in) {
        in.read(buffer.data(), buffer.size());
        if (in.gcount() && !CryptHashData(hash, reinterpret_cast<const BYTE*>(buffer.data()), static_cast<DWORD>(in.gcount()), 0)) { ok = false; break; }
    }
    BYTE digest[32]{}; DWORD size = sizeof(digest);
    ok = ok && in.eof() && CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0);
    CryptDestroyHash(hash); CryptReleaseContext(provider, 0);
    if (!ok || size != 32) throw std::runtime_error("Module hash failed");
    constexpr char hex[] = "0123456789abcdef"; std::string result;
    for (BYTE b : digest) { result += hex[b >> 4]; result += hex[b & 15]; }
    return result;
}
void guard(HMODULE module) {
    if (!module || GetModuleHandleW(L"Weixin.dll") != module || hash_file(module) != kHash)
        throw std::runtime_error("Unsupported Weixin binary");
    struct Anchor { size_t rva; std::initializer_list<BYTE> bytes; };
    const Anchor anchors[] = {
        {0x410c0, {0x48,0x8b,0x05,0x59,0x9a,0x7f,0x0a,0xc3}},
        {0x3ec5290, {0x55,0x56,0x57,0x48,0x81,0xec,0x50,0x02,0,0}},
        {0x3ec5523, {0xc7,0x82,0x28,0x02,0,0,1,0,0,0}},
        {0x3ec68c0, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54}},
        {0x3ec74b4, {0x48,0x83,0x79,0x08,0x00,0x74,0x22}},
        {0x3ec774d, {0x49,0x89,0x7e,0x08,0x49,0x8b,0x7e,0x10,0x49,0x89,0x76,0x10}},
        {0x3b87510, {0x55,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54}},
        {0x426b9, {0x48,0x8b,0x91,0x18,0x03,0,0}},
        {0x362dc3, {0x49,0x8b,0x41,0x38}},
    };
    for (const auto& a : anchors)
        if (std::memcmp(fn<const void*>(module, a.rva), a.bytes.begin(), a.bytes.size()))
            throw std::runtime_error("Loaded module instruction mismatch");
    if (*fn<uintptr_t*>(module, 0x85c6488) != reinterpret_cast<uintptr_t>(module) + 0x1cbd2f0)
        throw std::runtime_error("Native shared control mismatch");
}
void* account_context(HMODULE base) {
    auto result = fn<void*(*)()>(base, 0x410c0)();
    if (!result) throw std::runtime_error("Account context unavailable");
    return result;
}
std::string account(HMODULE base) {
    void* context = account_context(base);
    auto str = virt<const MsvcString*(*)(void*)>(context, 0x20)(context);
    if (!str) throw std::runtime_error("No logged-in account");
    return read_string(*str);
}
void require_account(HMODULE base, const std::string& expected) {
    if (expected.empty() || account(base) != expected) throw std::runtime_error("Account mismatch");
}
}
NativeJob::~NativeJob() {
    Shared job{job_, job_control_}; drop(job);
    Shared scope{scope_owner_, scope_control_}; drop(scope);
}
std::unique_ptr<NativeJob> QueueOnWechatContext(HMODULE base, std::function<void()> callback) {
    guard(base);
    if (!callback) throw std::runtime_error("Empty native callback");
    // The live v1 probe exercised the heap-target handoff. Wrap every callback
    // in a callable containing a 64-byte std::function, forcing the same branch
    // instead of depending on a newly introduced inline-functor move case.
    std::function<void()> heapCallback = [callback=std::move(callback)]() { callback(); };
    // Native co_launch reads std::function's target at +0x38 and moves it using
    // _Func_base vtable slots. Verify the release-MSVC layout before the call.
    if (!field<void*>(&heapCallback, 0x38) || field<void*>(&heapCallback, 0x38)==&heapCallback)
        throw std::runtime_error("Expected heap function ABI");
    auto result = std::unique_ptr<NativeJob>(new NativeJob());
    OwnedShared queue, job;
    fn<Shared*(*)(void*,Shared*)>(base, 0x426b0)(account_context(base), &queue.value);
    if (!queue.value.ptr) throw std::runtime_error("Native queue unavailable");
    void* scope = field<void*>(queue.value.ptr, 0x10);
    if (!scope) throw std::runtime_error("Native co_scope unavailable");
    CoOptions options;
    fn<Shared*(*)(void*,Shared*,const CoOptions*,std::function<void()>*)>(base, 0x362d90)(scope, &job.value, &options, &heapCallback);
    if (!job.value.ptr) throw std::runtime_error("co_launch returned no job; inspect callback result before retry");
    result->job_ = job.value.ptr; result->job_control_ = job.value.control; job.value = {};
    result->scope_owner_ = queue.value.ptr; result->scope_control_ = queue.value.control; queue.value = {};
    return result;
}
Draft::~Draft() { Shared p{object_, control_}; drop(p); }
std::unique_ptr<Draft> PrepareTextOnWechatThread(HMODULE base, const std::string& expected,
    const std::string& text, Audience audience) {
    guard(base); require_account(base, expected);
    if (audience != Audience::Public && audience != Audience::OnlyMe) throw std::runtime_error("Unsupported audience");
    if (text.empty() || text.size() > 2000 || text.find('\0') != std::string::npos)
        throw std::runtime_error("Expected 1..2000 UTF-8 bytes without NUL");
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0))
        throw std::runtime_error("Invalid UTF-8");
    auto draft = std::unique_ptr<Draft>(new Draft()); draft->module_ = base;
    void* allocation = fn<void*(*)(size_t)>(base, 0x680d0fc)(0x298);
    if (!allocation) throw std::bad_alloc();
    std::memset(allocation, 0, 0x298);
    field<uintptr_t>(allocation, 0) = reinterpret_cast<uintptr_t>(base) + 0x85c6488;
    field<LONG>(allocation, 8) = 1; field<LONG>(allocation, 12) = 1;
    void* model = static_cast<char*>(allocation) + 0x10;
    // Source: native factory 5731c19..5731c65. Text wrapper 572c960
    // passes origin 1 at 572c9a9 and its +60 getter returns style 2.
    fn<void*(*)(void*,unsigned)>(base, 0x3ec5290)(model, 1);
    draft->object_ = model; draft->control_ = allocation;
    if (field<unsigned>(model, 0x30) != 2 || field<unsigned>(model, 0x228) != 1)
        throw std::runtime_error("Native model initialization mismatch");
    set_empty_string(base, field<MsvcString>(model, 0x60), text);
    field<unsigned>(model, 0x228) = static_cast<unsigned>(audience);
    // Match native publish-model preparation at 57338b5..57338c3.
    // Constructor leaves createTime at zero; the UI preparation fills it via
    // the account context's +0x48 slot before XML serialization/submission.
    void* context = account_context(base);
    field<unsigned>(model, 0x38) = virt<unsigned(*)(void*)>(context, 0x48)(context);
    draft->text_ = text;
    draft->preview_.account = expected;
    draft->preview_.client_id = read_string(field<MsvcString>(model, 0x40));
    draft->preview_.content_style = field<unsigned>(model, 0x30);
    draft->preview_.origin = field<unsigned>(model, 0x34);
    draft->preview_.audience = static_cast<unsigned>(audience);
    // Native job callback 2d70a7c builds the inner object with 3ec7480.
    // Candidate only: test the builder's real behavior before deployment.
    const bool object_present = field<void*>(model, 0x08) != nullptr;
    const bool control_present = field<void*>(model, 0x10) != nullptr;
    if (object_present != control_present)
        throw std::runtime_error("Native inner object/control mismatch");
    if (!object_present) fn<void(*)(void*)>(base, 0x3ec7480)(model);
    draft->preview_.native_object_ready = field<void*>(model,0x08) && field<void*>(model,0x10);
    if (!draft->preview_.native_object_ready)
        throw std::runtime_error("Native object builder did not produce a shared object");
    MsvcString xml;
    fn<MsvcString*(*)(void*,MsvcString*)>(base, 0x3ec68c0)(model, &xml);
    try { draft->preview_.xml = read_string(xml); }
    catch (...) { free_string(base, xml); throw; }
    free_string(base, xml);
    if (draft->preview_.client_id.empty() || draft->preview_.xml.find("TimelineObject") == std::string::npos)
        throw std::runtime_error("Native XML preview incomplete");
    return draft;
}
void SubmitTextOnWechatThread(Draft& draft) {
#if !SNS_NATIVE_ENABLE_SUBMIT
    (void)draft;
    throw std::runtime_error("Native submit disabled pending probe/context/receipt acceptance");
#else
    if (draft.attempted_) throw std::runtime_error("Already attempted; inspect receipt, do not resend");
    guard(draft.module_); require_account(draft.module_, draft.preview_.account);
    void* context = account_context(draft.module_);
    OwnedShared root, locator, service;
    virt<Shared*(*)(void*,Shared*)>(context, 0x60)(context, &root.value);
    virt<Shared*(*)(void*,Shared*)>(root.value.ptr, 0x30)(root.value.ptr, &locator.value);
    uintptr_t type_key = reinterpret_cast<uintptr_t>(draft.module_) + 0x85a6c48;
    fn<Shared*(*)(void*,Shared*,uintptr_t*)>(draft.module_, 0x1b0270)(locator.value.ptr, &service.value, &type_key);
    if (!service.value.ptr) throw std::runtime_error("SNS service unavailable");
    require_account(draft.module_, draft.preview_.account);
    if (!draft.preview_.native_object_ready || !field<void*>(draft.object_,0x08) || !field<void*>(draft.object_,0x10))
        throw std::runtime_error("Native inner object unavailable; submit refused");
    if (read_string(field<MsvcString>(draft.object_,0x60)) != draft.text_ ||
        read_string(field<MsvcString>(draft.object_,0x40)) != draft.preview_.client_id ||
        field<unsigned>(draft.object_,0x30) != 2 || field<unsigned>(draft.object_,0x34) != 1 ||
        field<unsigned>(draft.object_,0x228) != draft.preview_.audience)
        throw std::runtime_error("Prepared text/account/audience/clientId changed; stop");
    Shared input{draft.object_, draft.control_};
    InterlockedIncrement(&field<volatile LONG>(input.control, 8));
    draft.attempted_ = true;
    // By-value shared_ptr argument consumed by the native callee; do not drop
    // this temporary again. Keep draft's separate owning reference until done.
    fn<void(*)(void*,Shared*)>(draft.module_, 0x3b87510)(service.value.ptr, &input);
#endif
}
}
#include "native_sns_comments_impl.h"
#include "native_sns_emoji_material_impl.h"
#include "native_sns_images_impl.h"
#include "native_sns_image_publish_impl.h"
