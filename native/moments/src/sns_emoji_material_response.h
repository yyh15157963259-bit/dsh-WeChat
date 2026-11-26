#pragma once
#include "sns_wire.h"
#include "sns_emoji_material_request_wire.h"
#include "json.hpp"
#include <functional>
#include <set>

namespace sns_emoji_material_response {
using json=nlohmann::json;
using Hash=std::function<std::string(const std::string&)>;
// Hash-pinned 4.1.10.27 evidence: 3e0f0b0 maps this nine-string
// EmojiInfo into SnsEmojiData; 3e0fcc0 writes the names below as XML keys.
// 4c8f250 copies field1 into EmoticonDataInfo+10, named md5 by 22c3810.
inline const char* SemanticName(unsigned field) {
    static constexpr const char* names[]={"unknown","md5","url","thumb_url",
        "designer_id","encrypt_url","aes_key","product_id","extern_url","extern_md5"};
    return field<=9?names[field]:names[0];
}
inline std::vector<sns_wire::Field> ItemFields(const std::string& raw) {
    if(raw.size()>256*1024)throw std::runtime_error("EMOJI_RESOLVE_ITEMS_INVALID");
    auto fields=sns_wire::parse(raw);std::set<unsigned> seen;
    for(const auto& field:fields)
        if(field.number<1||field.number>9||field.type!=2||!seen.insert(field.number).second||field.bytes.size()>65536)
            throw std::runtime_error("EMOJI_RESOLVE_ITEM_SCHEMA_INVALID");
    return fields;
}
// This constructs the DATA BUFFER only. It grants no SNS sending eligibility.
// 3e0ff60: native SnsEmojiInfo+10 -> SKBuiltinBuffer+8 bytes -> EmojiInfo
// constructor56966b0/parser5d9fe0 -> 3e0f0b0. Thus field2's payload is
// SKBuiltinBuffer(length tag1, serialized nine-string EmojiInfo tag2).
// The caller must separately bind account/request/original asset/provenance.
inline std::string MakeSnsDataBufferCandidate(const std::string& item,const std::string& requestedMd5) {
    sns_emoji_material_request_wire::MakeRequestWire(requestedMd5);
    const auto fields=ItemFields(item);
    const auto* md5=sns_wire::one(fields,1,2,true);
    if(md5->bytes!=requestedMd5)throw std::runtime_error("EMOJI_MATERIAL_IDENTITY_MISMATCH");
    std::string canonical;
    for(unsigned n=1;n<=9;++n)if(const auto* field=sns_wire::one(fields,n,2,false))canonical+=sns_wire::bytes(n,field->bytes);
    return sns_wire::integer(1,canonical.size())+sns_wire::bytes(2,canonical);
}
// Validate the actual nested wrapper consumed by 3e0ff60, independently of
// the BatchEmojiDownLoad envelope. This is structural/identity evidence only;
// no account/request/asset provenance and no send eligibility is issued here.
inline json InspectSnsDataBufferCandidate(const std::string& raw,const std::string& requestedMd5,const Hash& hash) {
    if(!hash||raw.empty()||raw.size()>256*1024+32)throw std::runtime_error("SNS_EMOJI_DATA_BUFFER_INVALID");
    const auto buffer=sns_wire::parse(raw);
    if(buffer.size()!=2)throw std::runtime_error("SNS_EMOJI_DATA_BUFFER_SCHEMA_INVALID");
    const auto size=sns_wire::one(buffer,1,0,true)->integer;
    const auto& item=sns_wire::one(buffer,2,2,true)->bytes;
    if(size!=item.size()||!size)throw std::runtime_error("SNS_EMOJI_DATA_BUFFER_LENGTH_MISMATCH");
    MakeSnsDataBufferCandidate(item,requestedMd5); // Strict known fields and exact MD5.
    const auto digest=hash(raw);
    if(digest.size()!=64||digest.find_first_not_of("0123456789abcdef")!=std::string::npos)
        throw std::runtime_error("SNS_EMOJI_DATA_BUFFER_HASH_INVALID");
    json fields=json::array();
    for(const auto& field:ItemFields(item))fields.push_back({{"field",field.number},{"semantic",SemanticName(field.number)},{"bytes",field.bytes.size()}});
    return {{"schema","sns_emoji_data_buffer_v1"},{"md5",requestedMd5},{"identityVerified",true},
        {"bufferSha256",digest},{"fields",fields},{"commentEligible",false},{"nativeCommentMaterialRef",nullptr},
        {"missing",{"account_query_original_asset_provenance","native_comment_send_admission","original_request_server_receipt"}}};
}
inline json Decode(const std::string& raw,const std::string& requestedMd5,const Hash& hash) {
    sns_emoji_material_request_wire::MakeRequestWire(requestedMd5);
    if(!hash||raw.empty()||raw.size()>2*1024*1024)throw std::runtime_error("EMOJI_RESOLVE_RESPONSE_INVALID");
    const auto digest=[&](const std::string& value){auto result=hash(value);if(result.size()!=64||result.find_first_not_of("0123456789abcdef")!=std::string::npos)throw std::runtime_error("EMOJI_RESOLVE_HASH_INVALID");return result;};
    const auto fields=sns_wire::parse(raw);
    const auto* base=sns_wire::one(fields,1,2,true);
    const auto baseFields=sns_wire::parse(base->bytes);
    const auto* ret=sns_wire::one(baseFields,1,0,true);
    // Do not return server error strings: they may contain credentials or URLs.
    sns_wire::one(baseFields,2,2,false);
    if(ret->integer!=0)throw std::runtime_error("EMOJI_RESOLVE_SERVER_REJECTED");
    json unknown=json::array(),items=json::array(),echoLengths=json::array();
    const auto* count=sns_wire::one(fields,2,0,false);
    const auto* opcode=sns_wire::one(fields,4,0,false);
    sns_wire::one(fields,6,2,false);
    if((count&&count->integer>4096)||(opcode&&opcode->integer>UINT32_MAX))throw std::runtime_error("EMOJI_RESOLVE_SCALAR_INVALID");
    size_t literalMatches=0,matchingItems=0;
    for(const auto& field:fields){
        if(field.number>7){unknown.push_back(field.number);continue;}
        if(field.number==3){
            if(field.type!=2||field.bytes.size()>65536||echoLengths.size()>=64)throw std::runtime_error("EMOJI_RESOLVE_LIST_INVALID");
            echoLengths.push_back(field.bytes.size());literalMatches+=field.bytes==requestedMd5;
        }else if(field.number==5){
            if(field.type!=2||field.bytes.size()>256*1024||items.size()>=64)throw std::runtime_error("EMOJI_RESOLVE_ITEMS_INVALID");
            auto nested=ItemFields(field.bytes);json detached=json::array();
            const auto* itemMd5=sns_wire::one(nested,1,2,false);
            bool itemMatches=false;
            if(itemMd5){sns_emoji_material_request_wire::MakeRequestWire(itemMd5->bytes);itemMatches=itemMd5->bytes==requestedMd5;}
            matchingItems+=itemMatches;
            for(const auto& child:nested){
                detached.push_back({{"field",child.number},{"bytes",child.bytes.size()},{"sha256",digest(child.bytes)},
                    {"semantic",SemanticName(child.number)},{"literalMatchesRequestedDigest",child.bytes==requestedMd5}});
            }
            items.push_back({{"wireSha256",digest(field.bytes)},{"md5MatchesRequested",itemMatches},{"fields",detached}});
        }else if(field.number==7){if(field.type!=0||field.integer>255)throw std::runtime_error("EMOJI_RESOLVE_FLAGS_INVALID");}
    }
    // Field meanings are proven, but a server lookup is not SNS eligibility.
    // Neither this redacted result nor the candidate buffer is an opaque ref.
    const bool identityVerified=items.size()==1&&matchingItems==1;
    return {{"responseSchema","batch_emoji_download_named_v2"},{"nativeEnvelopeAccepted",true},
        {"requestedMd5",requestedMd5},{"responseSha256",digest(raw)},
        {"declaredField2",count?json(count->integer):json(nullptr)},
        {"field4",opcode?json(opcode->integer):json(nullptr)},
        {"field3Lengths",echoLengths},{"field3LiteralMatchCount",literalMatches},
        {"items",items},{"unknownFields",unknown},{"schemaPending",false},{"fieldSemanticsVerified",true},
        {"identityVerified",identityVerified},{"serverMaterialResolved",false},{"commentEligible",false},{"nativeCommentMaterialRef",nullptr},
        {"missing",{"sns_comment_material_provenance","original_asset_digest_binding","sns_comment_native_admission"}}};
}
}
