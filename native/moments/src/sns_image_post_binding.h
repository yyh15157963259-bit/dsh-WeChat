#pragma once
#include "sns_image_upload_evidence.h"
#include "sns_image_post_xml.h"
#include "sns_wire.h"
// Immutable publication binding. Only a native adapter holding real completed
// upload objects may create it; this pure validator never schedules or sends.
namespace sns_image_post_binding {
using json=nlohmann::json;using Hash=sns_image_upload_evidence::HashFn;
using sns_image_upload_evidence::require;
inline std::string digest(const std::string& bytes,const Hash& hash){
 require(bool(hash),"SNS_IMAGE_POST_HASH_REQUIRED");const auto d=hash(bytes);
 require(sns_image_upload_evidence::hex(d,64),"SNS_IMAGE_POST_HASH_INVALID");return d;
}
inline json Create(const std::string& requestId,const std::string& account,const std::string& clientId,
 const std::string& text,const std::string& audience,const std::string& xml,const std::string& wire,
 const std::vector<json>& uploads,const std::vector<json>& originalBindings,const Hash& hash){
 require(sns_image_upload_evidence::hex(requestId,32)&&sns_image_upload_evidence::identifier(account)&&
  sns_image_upload_evidence::identifier(clientId),"SNS_IMAGE_POST_BINDING_IDENTITY_INVALID");
 require((audience=="public"||audience=="only_me")&&!uploads.empty()&&uploads.size()<=9,"SNS_IMAGE_POST_BINDING_INPUT_INVALID");
 require(originalBindings.size()==uploads.size(),"SNS_IMAGE_POST_ORIGINAL_UPLOAD_BINDINGS_REQUIRED");
 require(text.size()<=2000&&text.find('\0')==std::string::npos,"SNS_IMAGE_POST_BINDING_TEXT_INVALID");
 const auto parsed=sns_wire::parse(wire);std::set<unsigned> seen;
 for(const auto& field:parsed)require((field.number==2||field.number==3||field.number==5||field.number==6||field.number==7||field.number==9||field.number==13||field.number==16||field.number==28||field.number==38)&&seen.insert(field.number).second,"SNS_IMAGE_POST_REQUEST_SCHEMA_INVALID");
 const auto data=sns_wire::parse(sns_wire::one(parsed,2,2,true)->bytes);
 require(data.size()==2&&sns_wire::one(data,1,0,true)->integer==xml.size()&&sns_wire::one(data,2,2,true)->bytes==xml,"SNS_IMAGE_POST_REQUEST_XML_MISMATCH");
 require(sns_wire::one(parsed,7,2,true)->bytes==clientId&&sns_wire::one(parsed,5,0,true)->integer==(audience=="only_me"?1u:0u),"SNS_IMAGE_POST_REQUEST_IDENTITY_OR_AUDIENCE_MISMATCH");
 for(unsigned n:{3,6,9,13})require(sns_wire::one(parsed,n,0,true)->integer==0,"SNS_IMAGE_POST_REQUEST_COUNTER_MISMATCH");
 // Older sealed requests omit these fields. New requests mirror the stock
 // serializer's explicit zero values and current optional provider buffer.
 for(unsigned n:{16,38})if(const auto* field=sns_wire::one(parsed,n,0,false))
  require(field->integer==0,"SNS_IMAGE_POST_REQUEST_COUNTER_MISMATCH");
 if(const auto* field=sns_wire::one(parsed,28,2,false)){
  const auto buffer=sns_wire::parse(field->bytes);
  const auto* payload=sns_wire::one(buffer,2,2,true);
  require(buffer.size()==2&&!payload->bytes.empty()&&sns_wire::one(buffer,1,0,true)->integer==payload->bytes.size(),"SNS_IMAGE_POST_NATIVE_METADATA_INVALID");
 }
 const auto timeline=sns_image_post_xml::Inspect(xml);
 require(timeline.at("text")==text&&timeline.at("private")== (audience=="only_me"?1:0),"SNS_IMAGE_POST_NATIVE_XML_BODY_OR_AUDIENCE_MISMATCH");
 require(timeline.at("media").size()==uploads.size(),"SNS_IMAGE_POST_NATIVE_XML_MEDIA_COUNT_MISMATCH");
 json references=json::array(),materials=json::array(),originals=json::array();std::set<std::string> originalRequests;
 for(size_t i=0;i<uploads.size();++i){
  const auto& evidence=uploads[i];const auto& payload=evidence.at("payload");const auto& binding=payload.at("binding");
  sns_image_upload_evidence::Verify(originalBindings[i],payload,hash,&evidence);
  require(binding.at("account")==account&&binding.at("imageIndex")==i&&binding.at("imageCount")==uploads.size(),"SNS_IMAGE_POST_ORDERED_UPLOAD_BINDING_MISMATCH");
  require(originalRequests.insert(binding.at("requestId").get<std::string>()).second,"SNS_IMAGE_POST_UPLOAD_REQUEST_REUSED");
  const json material={{"buffer",payload.at("buffer")},{"thumbs",payload.at("thumbs")},{"width",binding.at("width")},{"height",binding.at("height")}};
  require(timeline.at("media")[i]==material,"SNS_IMAGE_POST_NATIVE_XML_UPLOAD_MISMATCH");materials.push_back(material);
  references.push_back({{"uploadRef",evidence.at("uploadRef")},{"sha256",binding.at("originalSha256")},{"buffer",payload.at("buffer")},{"thumbs",payload.at("thumbs")}});
  originals.push_back(binding);
 }
 json payload={{"requestId",requestId},{"account",account},{"clientId",clientId},{"text",text},{"audience",audience},
  {"xmlSha256",digest(xml,hash)},{"requestWireSha256",digest(wire,hash)},{"media",references},{"xmlMedia",materials},{"originalUploads",originals}};
 return {{"schema","native_image_post_binding_v1"},{"bindingSha256",digest(payload.dump(),hash)},{"payload",payload},{"publicationConfirmed",false}};
}
inline const json& Validate(const json& binding,const Hash& hash){
 require(binding.at("schema")=="native_image_post_binding_v1"&&binding.at("publicationConfirmed")==false&&
  binding.at("bindingSha256")==digest(binding.at("payload").dump(),hash),"SNS_IMAGE_POST_SEALED_BINDING_CHANGED");
 return binding.at("payload");
}
}
