#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <regex>
#include <stdexcept>
#include <string>
#include <iterator>

namespace sns_config {

inline std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) throw std::runtime_error("NATIVE_SNS_ACCOUNT_UTF8_INVALID");
    std::string result(static_cast<size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), result.data(), size, nullptr, nullptr) != size)
        throw std::runtime_error("NATIVE_SNS_ACCOUNT_UTF8_INVALID");
    return result;
}

// Deployment-local configuration. No account identifier is stored in source.
// Set BIGFISH_NATIVE_WECHAT_ACCOUNT in the Weixin process environment.
inline const std::string& Account() {
    static const std::string account = [] {
        wchar_t value[256]{};
        const DWORD size = GetEnvironmentVariableW(
            L"BIGFISH_NATIVE_WECHAT_ACCOUNT", value, static_cast<DWORD>(std::size(value)));
        if (size == 0 || size >= std::size(value))
            throw std::runtime_error("BIGFISH_NATIVE_WECHAT_ACCOUNT_REQUIRED");
        const auto configured = Utf8(std::wstring(value, size));
        if (!std::regex_match(configured, std::regex("[A-Za-z0-9_@.-]{1,120}")))
            throw std::runtime_error("BIGFISH_NATIVE_WECHAT_ACCOUNT_INVALID");
        return configured;
    }();
    return account;
}

}  // namespace sns_config
