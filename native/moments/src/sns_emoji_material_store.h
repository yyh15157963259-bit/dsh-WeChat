#pragma once
#include <Windows.h>
#include <bcrypt.h>
#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include "sns_emoji_material_response.h"
#include "sns_comment_request_wire.h"
#pragma comment(lib,"bcrypt.lib")

// Native-process-only material admission. Call RegisterFromOriginal exclusively
// with the retained response of the bound native query, after its account and
// transport result have been checked. This module has no HTTP registration.
namespace sns_emoji_material_store {
using json=nlohmann::json;
inline void require(bool value,const char* error){if(!value)throw std::runtime_error(error);}
inline bool hex(const std::string& value,size_t size){
    return value.size()==size&&value.find_first_not_of("0123456789abcdef")==std::string::npos;
}
inline std::string encode_hex(const unsigned char* data,size_t size){
    constexpr char alphabet[]="0123456789abcdef";
    std::string result;result.reserve(size*2);
    for(size_t i=0;i<size;++i){result+=alphabet[data[i]>>4];result+=alphabet[data[i]&15];}
    return result;
}
inline std::string hash(const std::string& data,LPCWSTR algorithm,ULONG size){
    BCRYPT_ALG_HANDLE provider=nullptr;
    require(BCryptOpenAlgorithmProvider(&provider,algorithm,nullptr,0)>=0,"SNS_EMOJI_MATERIAL_HASH_UNAVAILABLE");
    std::array<unsigned char,32> output{};
    const auto status=BCryptHash(provider,nullptr,0,
        reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),static_cast<ULONG>(data.size()),output.data(),size);
    BCryptCloseAlgorithmProvider(provider,0);
    require(status>=0,"SNS_EMOJI_MATERIAL_HASH_FAILED");
    return encode_hex(output.data(),size);
}
inline std::string sha256(const std::string& data){return hash(data,BCRYPT_SHA256_ALGORITHM,32);}
inline uint32_t big32(const std::string& data,size_t at){
    uint32_t value=0;
    for(size_t i=0;i<4;++i)value=(value<<8)|static_cast<unsigned char>(data[at+i]);
    return value;
}
inline std::pair<uint32_t,uint32_t> dimensions(const std::string& data){
    uint32_t width=0,height=0;
    if(data.size()>=33&&data.compare(0,8,"\x89PNG\r\n\x1a\n",8)==0){
        require(big32(data,8)==13&&data.compare(12,4,"IHDR")==0,"SNS_EMOJI_MATERIAL_PNG_HEADER_INVALID");
        width=big32(data,16);height=big32(data,20);
    }else if(data.size()>=14&&(data.compare(0,6,"GIF87a")==0||data.compare(0,6,"GIF89a")==0)){
        width=static_cast<unsigned char>(data[6])|(uint32_t(static_cast<unsigned char>(data[7]))<<8);
        height=static_cast<unsigned char>(data[8])|(uint32_t(static_cast<unsigned char>(data[9]))<<8);
    }else throw std::runtime_error("SNS_EMOJI_MATERIAL_PNG_OR_GIF_REQUIRED");
    require(width&&height&&width<=12000&&height<=12000&&uint64_t(width)*height<=24000000,
        "SNS_EMOJI_MATERIAL_DIMENSIONS_INVALID");
    return {width,height};
}
inline void verify_asset(const std::string& assetPath,const std::string& expectedSha,const std::string& expectedMd5,
                         uint64_t expectedBytes,uint32_t expectedWidth,uint32_t expectedHeight){
    require(!assetPath.empty()&&assetPath.size()<=4094&&assetPath.find('\0')==std::string::npos&&
        hex(expectedSha,64)&&sns_comment_request_wire::md5(expectedMd5)&&expectedBytes&&expectedBytes<=8*1024*1024,
        "SNS_EMOJI_MATERIAL_ASSET_BINDING_INVALID");
    const auto path=std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(assetPath.data()),assetPath.size()));
    require(path.is_absolute()&&path==path.lexically_normal(),"SNS_EMOJI_MATERIAL_ABSOLUTE_PATH_REQUIRED");
    for(auto part=path;!part.empty();part=part.parent_path()){
        const auto attributes=GetFileAttributesW(part.c_str());
        require(attributes!=INVALID_FILE_ATTRIBUTES&&!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),
            "SNS_EMOJI_MATERIAL_REPARSE_PATH_REJECTED");
        if(part==part.parent_path())break;
    }
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    require(file!=INVALID_HANDLE_VALUE,"SNS_EMOJI_MATERIAL_ASSET_UNAVAILABLE");
    struct CloseFile{HANDLE value;~CloseFile(){CloseHandle(value);}} close{file};
    BY_HANDLE_FILE_INFORMATION information{};LARGE_INTEGER size{};
    require(GetFileType(file)==FILE_TYPE_DISK&&GetFileInformationByHandle(file,&information)&&GetFileSizeEx(file,&size)&&
        !(information.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&information.nNumberOfLinks==1&&
        uint64_t(size.QuadPart)==expectedBytes,"SNS_EMOJI_MATERIAL_ASSET_CHANGED");
    std::string data(static_cast<size_t>(expectedBytes),'\0');DWORD read=0;
    require(ReadFile(file,data.data(),static_cast<DWORD>(data.size()),&read,nullptr)&&read==data.size(),
        "SNS_EMOJI_MATERIAL_ASSET_READ_FAILED");
    require(sha256(data)==expectedSha&&hash(data,BCRYPT_MD5_ALGORITHM,16)==expectedMd5,"SNS_EMOJI_MATERIAL_ASSET_DIGEST_MISMATCH");
    require(dimensions(data)==std::make_pair(expectedWidth,expectedHeight),"SNS_EMOJI_MATERIAL_ASSET_DIMENSIONS_MISMATCH");
}
class Store {
    struct Material {json publicBinding;std::string buffer,sourcePath;};
    std::mutex mutex_;
    std::map<std::string,Material> materials_;
    std::map<std::string,std::string> queries_;
public:
    json RegisterFromOriginal(const std::string& queryId,const std::string& account,const std::string& md5,
            const std::string& rawWire,const std::string& assetPath,const std::string& sha,
            uint64_t bytes,uint32_t width,uint32_t height){
        require(hex(queryId,32)&&sns_comment_request_wire::identifier(account),"SNS_EMOJI_MATERIAL_QUERY_BINDING_INVALID");
        const auto decoded=sns_emoji_material_response::Decode(rawWire,md5,sha256);
        require(decoded.at("identityVerified")==true&&decoded.at("unknownFields").empty()&&
            (decoded.at("declaredField2").is_null()||decoded.at("declaredField2")==1),
            "SNS_EMOJI_MATERIAL_ORIGINAL_QUERY_UNVERIFIED");
        const auto fields=sns_wire::parse(rawWire);
        const auto* item=sns_wire::one(fields,5,2,true);
        const auto buffer=sns_emoji_material_response::MakeSnsDataBufferCandidate(item->bytes,md5);
        const auto inspected=sns_emoji_material_response::InspectSnsDataBufferCandidate(buffer,md5,sha256);
        verify_asset(assetPath,sha,md5,bytes,width,height);
        json binding={{"account",account},{"queryId",queryId},{"md5",md5},{"sha256",sha},{"bytes",bytes},
            {"width",width},{"height",height},{"queryResponseSha256",decoded.at("responseSha256")},
            {"materialBufferSha256",inspected.at("bufferSha256")},{"source","native_network_original_query"},
            {"commentEligible",true},{"eligibleFor","native_comment_request_construction"},{"serverCommentConfirmed",false}};
        std::lock_guard lock(mutex_);
        const auto previous=queries_.find(queryId);
        if(previous!=queries_.end()){
            const auto& material=materials_.at(previous->second);
            auto expected=material.publicBinding;expected.erase("nativeCommentMaterialRef");
            require(expected==binding&&material.buffer==buffer&&material.sourcePath==assetPath,
                "SNS_EMOJI_MATERIAL_ORIGINAL_QUERY_CONFLICT");
            return material.publicBinding;
        }
        require(materials_.size()<256,"SNS_EMOJI_MATERIAL_CAPACITY");
        std::array<unsigned char,32> random{};
        require(BCryptGenRandom(nullptr,random.data(),static_cast<ULONG>(random.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0,
            "SNS_EMOJI_MATERIAL_RANDOM_UNAVAILABLE");
        const auto reference="sns-emoji-v1:"+encode_hex(random.data(),random.size());
        require(materials_.find(reference)==materials_.end(),"SNS_EMOJI_MATERIAL_REFERENCE_COLLISION");
        binding["nativeCommentMaterialRef"]=reference;
        materials_.emplace(reference,Material{binding,buffer,assetPath});
        try{queries_.emplace(queryId,reference);}catch(...){materials_.erase(reference);throw;}
        return binding;
    }
    json Lookup(const std::string& reference,const std::string& account){
        require(reference.rfind("sns-emoji-v1:",0)==0&&hex(reference.substr(13),64),"SNS_EMOJI_MATERIAL_REFERENCE_INVALID");
        std::lock_guard lock(mutex_);const auto found=materials_.find(reference);
        require(found!=materials_.end(),"SNS_EMOJI_MATERIAL_REFERENCE_UNKNOWN");
        require(found->second.publicBinding.at("account")==account,"SNS_EMOJI_MATERIAL_ACCOUNT_MISMATCH");
        return found->second.publicBinding;
    }
    sns_comment_request_wire::EmojiSpec Resolve(const std::string& reference,const std::string& account){
        const auto material=Lookup(reference,account);
        std::string sourcePath;
        {std::lock_guard lock(mutex_);sourcePath=materials_.at(reference).sourcePath;}
        verify_asset(sourcePath,material.at("sha256").get<std::string>(),material.at("md5").get<std::string>(),
            material.at("bytes").get<uint64_t>(),material.at("width").get<uint32_t>(),material.at("height").get<uint32_t>());
        return {material.at("md5").get<std::string>(),material.at("width").get<uint32_t>(),material.at("height").get<uint32_t>()};
    }
};
inline std::shared_ptr<Store> SharedStore(){static auto store=std::make_shared<Store>();return store;}
}
