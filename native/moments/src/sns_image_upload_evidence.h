#pragma once
#include "json.hpp"
#include <cstdint>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

// Validates VALUES copied by a trusted native adapter. This header never reads
// a live pointer, uploads anything, or verifies a server publication receipt.
// The adapter must independently bind the copied result to its native job and
// rehash the immutable original file. HashFn must implement real SHA-256 over
// the exact supplied bytes; it must not be a caller-provided claimed digest.
namespace sns_image_upload_evidence {
using json=nlohmann::json;
using HashFn=std::function<std::string(const std::string&)>;
inline void require(bool ok,const char* error){if(!ok)throw std::runtime_error(error);}
inline bool hex(std::string_view s,size_t count){return s.size()==count&&s.find_first_not_of("0123456789abcdef")==std::string_view::npos;}
inline bool identifier(std::string_view s){
    if(s.empty()||s.size()>128)return false;
    for(unsigned char c:s)if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.'||c=='@'))return false;
    return true;
}
inline void keys(const json& value,std::initializer_list<const char*> required,std::initializer_list<const char*> optional={}){
    require(value.is_object(),"UPLOAD_EVIDENCE_OBJECT_REQUIRED");std::set<std::string> allowed;
    for(auto k:required){allowed.insert(k);require(value.contains(k),"UPLOAD_EVIDENCE_FIELD_MISSING");}
    for(auto k:optional)allowed.insert(k);
    for(auto it=value.begin();it!=value.end();++it)require(allowed.count(it.key())!=0,"UPLOAD_EVIDENCE_UNKNOWN_FIELD");
}
inline uint64_t integer(const json& x,uint64_t low,uint64_t high){
    require(x.is_number_integer()&&!x.is_boolean(),"UPLOAD_EVIDENCE_INTEGER_REQUIRED");
    if(x.is_number_unsigned()){const auto n=x.get<uint64_t>();require(n>=low&&n<=high,"UPLOAD_EVIDENCE_INTEGER_RANGE");return n;}
    const auto n=x.get<int64_t>();require(n>=0&&uint64_t(n)>=low&&uint64_t(n)<=high,"UPLOAD_EVIDENCE_INTEGER_RANGE");return uint64_t(n);
}
inline std::string string(const json& x,size_t max,bool empty=false){
    require(x.is_string(),"UPLOAD_EVIDENCE_STRING_REQUIRED");const auto s=x.get<std::string>();
    require((empty||!s.empty())&&s.size()<=max&&s.find('\0')==std::string::npos,"UPLOAD_EVIDENCE_STRING_INVALID");return s;
}
inline bool url(std::string_view s){
    if(s.size()>4096)return false;size_t start;
    if(s.substr(0,8)=="https://")start=8;else if(s.substr(0,7)=="http://")start=7;else return false;
    const auto end=s.find_first_of("/?",start);const auto authority=s.substr(start,end==s.npos?s.size()-start:end-start);
    if(authority.empty()||authority.size()>253||authority.find('@')!=s.npos||authority.find(':')!=s.npos)return false;
    // Native image CDN values are DNS authorities. Reject credentials, ports,
    // IP literals, empty labels and non-ASCII/escaped host names.
    if(authority.find('.')==s.npos)return false;bool letters=false;size_t label=0;
    for(size_t i=0;i<authority.size();++i){const unsigned char c=authority[i];
        if(c=='.'){if(!label||authority[i-1]=='-')return false;label=0;continue;}
        if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-')||(!label&&c=='-')||++label>63)return false;
        letters|=(c>='A'&&c<='Z')||(c>='a'&&c<='z');
    }
    if(!label||authority.back()=='-'||!letters)return false;
    for(size_t i=0;i<s.size();++i){const unsigned char c=s[i];
        if(c<=32||c>=127||c=='#'||c=='\\'||c=='"'||c=='<'||c=='>')return false;
        if(c=='%'){if(i+2>=s.size())return false;for(int j=1;j<=2;++j){auto d=s[i+j];if(!((d>='0'&&d<='9')||(d>='a'&&d<='f')||(d>='A'&&d<='F')))return false;}i+=2;}
    }
    return end!=s.npos&&s[end]=='/'&&end+1<s.size();
}
inline json Binding(const json& b){
    keys(b,{"requestId","account","originalSha256","originalBytes","clientId","imageIndex","imageCount","width","height"});
    const auto request=string(b.at("requestId"),32),account=string(b.at("account"),128),sha=string(b.at("originalSha256"),64),client=string(b.at("clientId"),128);
    require(hex(request,32)&&identifier(account)&&hex(sha,64)&&identifier(client),"UPLOAD_BINDING_FORMAT_INVALID");
    const auto count=integer(b.at("imageCount"),1,9),index=integer(b.at("imageIndex"),0,8);
    require(index<count,"UPLOAD_IMAGE_ORDER_INVALID");
    return {{"requestId",request},{"account",account},{"originalSha256",sha},{"originalBytes",integer(b.at("originalBytes"),1,32ULL*1024*1024)},
        {"clientId",client},{"imageIndex",index},{"imageCount",count},{"width",integer(b.at("width"),1,32768)},{"height",integer(b.at("height"),1,32768)}};
}
inline json Location(const json& v){
    keys(v,{"url","type"});const auto value=string(v.at("url"),4096);
    require(url(value),"UPLOAD_URL_INVALID");require(integer(v.at("type"),1,1)==1,"UPLOAD_URL_TYPE_INVALID");
    return {{"url",value},{"type",1}};
}
inline json Payload(const json& copied){
    keys(copied,{"binding","mediaType","finished","nativeOutcome","nativeError","buffer","thumbs","nativeResultString"});
    require(integer(copied.at("mediaType"),2,2)==2,"UPLOAD_MEDIA_TYPE_INVALID");
    require(copied.at("finished").is_boolean()&&copied.at("finished")==true,"UPLOAD_NOT_FINISHED");
    require(string(copied.at("nativeOutcome"),32)=="success"&&integer(copied.at("nativeError"),0,0)==0,"UPLOAD_NATIVE_RESULT_UNVERIFIED");
    const auto& thumbs=copied.at("thumbs");require(thumbs.is_array()&&!thumbs.empty()&&thumbs.size()<=4,"UPLOAD_THUMBS_INVALID");
    json normalized=json::array();std::set<std::string> seen;
    for(const auto& thumb:thumbs){auto t=Location(thumb);require(seen.insert(t.at("url")).second,"UPLOAD_THUMB_DUPLICATE");normalized.push_back(std::move(t));}
    json result={{"binding",Binding(copied.at("binding"))},{"mediaType",2},{"finished",true},{"nativeOutcome","success"},{"nativeError",0},{"buffer",Location(copied.at("buffer"))},{"thumbs",normalized}};
    result["nativeResultString"]=string(copied.at("nativeResultString"),4096);
    return result;
}
inline std::string Digest(const json& payload,const HashFn& sha256){
    require(bool(sha256),"UPLOAD_SHA256_IMPLEMENTATION_REQUIRED");const auto digest=sha256(payload.dump());
    require(hex(digest,64),"UPLOAD_SHA256_RESULT_INVALID");return digest;
}
// expected is an immutable job binding, copied is the actual detached native
// snapshot. prior is the persisted result for the same request/image slot;
// passing it makes reuse idempotent and rejects payload/request conflicts.
inline json Verify(const json& expected,const json& copied,const HashFn& sha256,const json* prior=nullptr){
    const auto binding=Binding(expected),payload=Payload(copied);
    require(binding==payload.at("binding"),"UPLOAD_ORIGINAL_BINDING_MISMATCH");
    const auto digest=Digest(payload,sha256),ref="sns-upload-v1:"+digest;
    if(prior){
        keys(*prior,{"version","source","complete","publicationConfirmed","uploadRef","payloadSha256","payload"});
        const auto priorPayload=Payload(prior->at("payload"));const auto priorDigest=Digest(priorPayload,sha256);
        require(prior->at("version")==1&&prior->at("source")=="native_upload_snapshot"&&prior->at("complete")==true&&prior->at("publicationConfirmed")==false&&
            prior->at("payloadSha256")==priorDigest&&prior->at("uploadRef")=="sns-upload-v1:"+priorDigest,"UPLOAD_PRIOR_EVIDENCE_INVALID");
        require(priorPayload==payload,"UPLOAD_REQUEST_CONFLICT");
    }
    return {{"version",1},{"source","native_upload_snapshot"},{"complete",true},{"publicationConfirmed",false},{"uploadRef",ref},{"payloadSha256",digest},{"payload",payload}};
}
}
