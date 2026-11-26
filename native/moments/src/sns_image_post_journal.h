#pragma once
#include <Windows.h>
#include <filesystem>
#include <fstream>
#include "sns_image_post_response.h"
// Immutable, create-once stage records. A partial reservation remains a
// tombstone; neither recovery nor lookup can dispatch a native request.
namespace sns_image_post_journal {
using json=nlohmann::json;using Hash=sns_image_post_binding::Hash;
inline void require(bool value,const char* code){sns_image_post_binding::require(value,code);}
inline std::filesystem::path file(const std::filesystem::path& directory,const std::string& id,const char* stage){
 require(sns_image_upload_evidence::hex(id,32),"SNS_IMAGE_POST_ORIGINAL_ID_REQUIRED");return directory/(id+stage);
}
inline void create(const std::filesystem::path& path,const json& value){
 const auto data=value.dump();require(data.size()<=20*1024*1024,"SNS_IMAGE_POST_JOURNAL_TOO_LARGE");
 std::filesystem::create_directories(path.parent_path());
 HANDLE handle=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr);
 require(handle!=INVALID_HANDLE_VALUE,GetLastError()==ERROR_FILE_EXISTS?"SNS_IMAGE_POST_ORIGINAL_ALREADY_RESERVED_DO_NOT_RESUBMIT":"SNS_IMAGE_POST_JOURNAL_CREATE_FAILED");
 DWORD written=0;const bool ok=WriteFile(handle,data.data(),static_cast<DWORD>(data.size()),&written,nullptr)&&written==data.size()&&FlushFileBuffers(handle);
 CloseHandle(handle);require(ok,"SNS_IMAGE_POST_JOURNAL_WRITE_FAILED_DO_NOT_RESUBMIT");
}
inline json read(const std::filesystem::path& path){
 require(std::filesystem::file_size(path)<=20*1024*1024,"SNS_IMAGE_POST_JOURNAL_TOO_LARGE");std::ifstream stream(path,std::ios::binary);require(bool(stream),"SNS_IMAGE_POST_JOURNAL_READ_FAILED");return json::parse(stream);
}
inline std::string hex(const std::string& value){const char* chars="0123456789abcdef";std::string out;out.reserve(value.size()*2);for(unsigned char c:value){out+=chars[c>>4];out+=chars[c&15];}return out;}
inline std::string unhex(const std::string& value){
 require(value.size()<=16*1024*1024&&value.size()%2==0&&value.find_first_not_of("0123456789abcdef")==std::string::npos,"SNS_IMAGE_POST_RESPONSE_JOURNAL_INVALID");
 const auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};std::string out;out.reserve(value.size()/2);
 for(size_t i=0;i<value.size();i+=2)out.push_back(static_cast<char>((digit(value[i])<<4)|digit(value[i+1])));return out;
}
inline void Reserve(const std::filesystem::path& directory,const json& binding,const Hash& hash){
 const auto& p=sns_image_post_binding::Validate(binding,hash);const auto id=p.at("requestId").get<std::string>();
 create(file(directory,id,".reserve.json"),binding);
}
inline void Dispatch(const std::filesystem::path& directory,const json& binding,const Hash& hash){
 const auto& p=sns_image_post_binding::Validate(binding,hash);const auto id=p.at("requestId").get<std::string>();
 require(read(file(directory,id,".reserve.json"))==binding,"SNS_IMAGE_POST_RESERVATION_BINDING_CHANGED");
 create(file(directory,id,".dispatch.json"),{{"requestId",id},{"account",p.at("account")},{"bindingSha256",binding.at("bindingSha256")},{"nativeSubmitReserved",true}});
}
inline void NativeReturn(const std::filesystem::path& directory,const json& binding,int type,int code){
 const auto& p=binding.at("payload");create(file(directory,p.at("requestId"),".native-return.json"),{{"requestId",p.at("requestId")},{"account",p.at("account")},
  {"bindingSha256",binding.at("bindingSha256")},{"transportType",type},{"transportCode",code}});
}
inline void Response(const std::filesystem::path& directory,const json& binding,const std::string& raw,const Hash& hash){
 const auto& p=binding.at("payload");require(!raw.empty()&&raw.size()<=8*1024*1024,"SNS_IMAGE_POST_RESPONSE_SIZE_INVALID");
 create(file(directory,p.at("requestId"),".response.json"),{{"requestId",p.at("requestId")},{"account",p.at("account")},
  {"bindingSha256",binding.at("bindingSha256")},{"responseSha256",sns_image_post_binding::digest(raw,hash)},{"responseHex",hex(raw)}});
}
inline json ReadOriginal(const std::filesystem::path& directory,const std::string& id,const std::string& account,const Hash& hash){
 const auto reservation=file(directory,id,".reserve.json");if(!std::filesystem::exists(reservation))return {{"requestId",id},{"confirmed",false},{"doNotResubmit",true},{"error","SNS_IMAGE_POST_ORIGINAL_NOT_FOUND"}};
 const auto binding=read(reservation);const auto& p=sns_image_post_binding::Validate(binding,hash);
 require(p.at("requestId")==id&&p.at("account")==account,"SNS_IMAGE_POST_ORIGINAL_ACCOUNT_OR_ID_MISMATCH");
 json pending={{"requestId",id},{"account",account},{"confirmed",false},{"doNotResubmit",true},{"phase","publication_uncertain"},{"bindingSha256",binding.at("bindingSha256")}};
 const auto native=file(directory,id,".native-return.json"),response=file(directory,id,".response.json"),receipt=file(directory,id,".receipt.json");
 if(!std::filesystem::exists(native)||!std::filesystem::exists(file(directory,id,".dispatch.json")))return pending;
 const auto dispatched=read(file(directory,id,".dispatch.json")),returned=read(native);
 const auto stage=[&](const json& v){require(v.at("requestId")==id&&v.at("account")==account&&v.at("bindingSha256")==binding.at("bindingSha256"),"SNS_IMAGE_POST_STAGE_BINDING_MISMATCH");};
 stage(dispatched);stage(returned);pending["transportType"]=returned.at("transportType");pending["transportCode"]=returned.at("transportCode");
 if(returned.at("transportType")!=0||returned.at("transportCode")!=0){pending["error"]="SNS_IMAGE_POST_NATIVE_RETURN_UNCERTAIN";return pending;}
 if(!std::filesystem::exists(response)){pending["error"]="SNS_IMAGE_POST_ORIGINAL_RESPONSE_NOT_RECORDED";return pending;}
 const auto saved=read(response);stage(saved);
 const auto raw=unhex(saved.at("responseHex"));require(saved.at("responseSha256")==sns_image_post_binding::digest(raw,hash),"SNS_IMAGE_POST_STORED_RESPONSE_CHANGED");
 json verified;
 try{verified=sns_image_post_response::Verify(raw,binding,id,account,p.at("clientId"),hash);}catch(const std::exception& e){pending["error"]=e.what();return pending;}
 if(!std::filesystem::exists(receipt)){pending["error"]="SNS_IMAGE_POST_STRICT_RECEIPT_NOT_COMMITTED";return pending;}
 require(read(receipt)==verified,"SNS_IMAGE_POST_STORED_RECEIPT_CHANGED");verified["doNotResubmit"]=true;return verified;
}
}
