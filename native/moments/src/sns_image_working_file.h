#pragma once
#include <windows.h>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>

// Import a selected immutable rendition into WeChat's own working directory.
// Never changes the original, replaces an existing file, or changes its bytes.
namespace sns_image_working_file {
namespace fs=std::filesystem;
inline void require(bool value,const char* code){if(!value)throw std::runtime_error(code);}
inline void directory(const fs::path& path){
    if(!CreateDirectoryW(path.c_str(),nullptr))require(GetLastError()==ERROR_ALREADY_EXISTS,"SNS_WORKING_DIRECTORY_CREATE_FAILED");
    const DWORD attributes=GetFileAttributesW(path.c_str());
    require(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY)&&!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),"SNS_WORKING_DIRECTORY_UNSAFE");
}
inline fs::path Import(const fs::path& nativeRoot,const std::string& requestId,const std::wstring& filename,
        const std::string& bytes,const std::string& expectedSha,
        const std::function<std::string(const std::string&)>& sha256){
    require(requestId.size()==32&&requestId.find_first_not_of("0123456789abcdef")==std::string::npos,"SNS_WORKING_REQUEST_INVALID");
    require(filename==L"data.jpg"||filename==L"data.png"||filename==L"data.bmp"||filename==L"thumb.jpg"||filename==L"thumb.png"||filename==L"thumb.bmp","SNS_WORKING_FILENAME_INVALID");
    require(!bytes.empty()&&bytes.size()<=20*1024*1024&&sha256(bytes)==expectedSha,"SNS_WORKING_BYTES_CHANGED");
    require(nativeRoot.is_absolute()&&fs::is_directory(nativeRoot),"SNS_WORKING_ROOT_MISSING");
    const auto root=fs::canonical(nativeRoot);
    const auto staging=root/L"WeChatAgentSnsWorking";directory(staging);
    const auto parent=staging/fs::path(requestId);directory(parent);
    const auto target=parent/filename;
    HANDLE file=CreateFileW(target.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    require(file!=INVALID_HANDLE_VALUE,"SNS_WORKING_FILE_EXISTS_OR_UNAVAILABLE");
    DWORD written=0;
    const bool ok=WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr)&&written==bytes.size()&&FlushFileBuffers(file);
    CloseHandle(file);
    if(!ok){DeleteFileW(target.c_str());throw std::runtime_error("SNS_WORKING_FILE_WRITE_FAILED");}
    return target;
}
}
