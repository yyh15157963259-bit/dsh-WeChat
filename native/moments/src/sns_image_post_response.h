#pragma once
#include "sns_wire.h"
#include "json.hpp"
#include "sns_image_post_binding.h"
// Actual response bytes must come from the original native RPC callback. A
// refresh/search of a similar-looking post is never an input to Verify.
namespace sns_image_post_response {
using json=nlohmann::json;
inline std::string bytes(const std::vector<sns_wire::Field>& f,unsigned n){return sns_wire::one(f,n,2,true)->bytes;}
inline uint64_t number(const std::vector<sns_wire::Field>& f,unsigned n){return sns_wire::one(f,n,0,true)->integer;}
inline json DecodeEnvelope(const std::string& raw,const std::string& expectedAccount){
    if(raw.empty()||raw.size()>8*1024*1024||expectedAccount.empty())throw std::runtime_error("SNS_IMAGE_POST_ENVELOPE_INVALID");
    const auto response=sns_wire::parse(raw),base=sns_wire::parse(bytes(response,1));
    if(number(base,1)!=0)throw std::runtime_error("SNS_IMAGE_POST_SERVER_REJECTED");
    const auto object=sns_wire::parse(bytes(response,2));
    const auto id=number(object,1);const auto account=bytes(object,2);
    if(!id||account!=expectedAccount)throw std::runtime_error("SNS_IMAGE_POST_SERVER_IDENTITY_MISMATCH");
    // SnsObject field5 is SKBuiltinBuffer; converter 3e31db0 reads proto+20,
    // nested +8 string and hands it to the actual XML parser 3e35b50.
    const auto desc=sns_wire::parse(bytes(object,5));
    const auto xml=bytes(desc,2);
    if(xml.empty()||xml.size()>2*1024*1024||number(desc,1)!=xml.size()||xml.find('\0')!=std::string::npos)
        throw std::runtime_error("SNS_IMAGE_POST_OBJECT_DESC_INVALID");
    return {{"source","native_server_post_response"},{"serverId",std::to_string(id)},
        {"account",account},{"objectXml",xml},{"publicationConfirmed",false},
        {"remaining","exact original request XML text/audience/ordered material verification"}};
}
inline json Verify(const std::string& raw,const json& binding,const std::string& callbackRequestId,
 const std::string& callbackAccount,const std::string& callbackClientId,const sns_image_post_binding::Hash& hash){
 const auto& expected=sns_image_post_binding::Validate(binding,hash);
 sns_image_post_binding::require(expected.at("requestId")==callbackRequestId&&expected.at("account")==callbackAccount&&
  expected.at("clientId")==callbackClientId,"SNS_IMAGE_POST_CALLBACK_BINDING_MISMATCH");
 const auto envelope=DecodeEnvelope(raw,callbackAccount);
 const auto xml=envelope.at("objectXml").get<std::string>();const auto timeline=sns_image_post_xml::Inspect(xml);
 sns_image_post_binding::require(timeline.at("text")==expected.at("text")&&
  timeline.at("private")== (expected.at("audience")=="only_me"?1:0),"SNS_IMAGE_POST_SERVER_BODY_OR_AUDIENCE_MISMATCH");
 sns_image_post_binding::require(timeline.at("media")==expected.at("xmlMedia"),"SNS_IMAGE_POST_SERVER_ORDERED_MATERIAL_MISMATCH");
 if(!timeline.at("serverId").is_null())sns_image_post_binding::require(timeline.at("serverId")==envelope.at("serverId"),"SNS_IMAGE_POST_SERVER_XML_ID_MISMATCH");
 return {{"confirmed",true},{"publicationConfirmed",true},{"source","native_server_receipt"},
  {"requestId",callbackRequestId},{"account",callbackAccount},{"clientId",callbackClientId},
  {"serverId",envelope.at("serverId")},{"text",expected.at("text")},{"audience",expected.at("audience")},
  {"media",expected.at("media")},{"requestBindingSha256",binding.at("bindingSha256")},
  {"serverResponseSha256",sns_image_post_binding::digest(raw,hash)},{"serverXmlSha256",sns_image_post_binding::digest(xml,hash)},
  {"receiptBindingSource","direct_original_native_rpc_callback"}};
}
}
