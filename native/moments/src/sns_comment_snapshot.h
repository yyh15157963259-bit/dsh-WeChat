#pragma once
#include "sns_emoji_material_response.h"
#include "sns_wire.h"
#include "json.hpp"
#include <set>
namespace sns_comment_snapshot {
using json=nlohmann::json;
inline std::string text(const std::vector<sns_wire::Field>& f,unsigned n,bool required=false) {
    const auto* v=sns_wire::one(f,n,2,required);return v?v->bytes:std::string();
}
inline uint64_t number(const std::vector<sns_wire::Field>& f,unsigned n,bool required=false) {
    const auto* v=sns_wire::one(f,n,0,required);return v?v->integer:0;
}
inline std::string stable(const std::vector<sns_wire::Field>& f,unsigned wide,unsigned narrow) {
    const auto w=number(f,wide),s=number(f,narrow);
    // Narrow IDs are native int32 values; the XML writer preserves their u32
    // bit pattern. Wide IDs are preferred exactly as the existing XML reader.
    return std::to_string(w?w:(s&0xffffffffULL));
}
inline bool emojiMd5(const std::string& value) {
    return value.size()==32&&value.find_first_not_of("0123456789abcdef")==std::string::npos;
}
inline json DecodeEmojiInfo(const std::string& raw) {
    json result={{"md5",nullptr},{"width",nullptr},{"height",nullptr},{"size",nullptr},
        {"desc",nullptr},{"ret",nullptr},{"expired_time",nullptr},
        {"sns_emoji_data_present",false},{"unknown_fields",json::array()},
        {"metadata_complete",false},{"media_unread",true}};
    try {
        const auto fields=sns_wire::parse(raw);
        for(const auto& f:fields)if(f.number>8)result["unknown_fields"].push_back(f.number);
        for(const auto& item:std::vector<std::pair<unsigned,const char*>>{{1,"md5"},{6,"desc"}}) {
            const auto* f=sns_wire::one(fields,item.first,2,false);
            if(f)result[item.second]=f->bytes;
        }
        for(const auto& item:std::vector<std::pair<unsigned,const char*>>{{3,"width"},{4,"height"},
                {5,"size"},{7,"ret"},{8,"expired_time"}}) {
            const auto* f=sns_wire::one(fields,item.first,0,false);
            if(f) {
                if(item.first!=7&&f->integer>UINT32_MAX)throw std::runtime_error("Emoji uint32 overflow");
                if(item.first==7) {
                    const auto signedValue=int32_t(uint32_t(f->integer));
                    if(f->integer!=uint64_t(int64_t(signedValue))&&f->integer!=uint32_t(signedValue))
                        throw std::runtime_error("Emoji int32 overflow");
                    result[item.second]=signedValue;
                }else result[item.second]=f->integer;
            }
        }
        const auto* data=sns_wire::one(fields,2,2,false);
        if(data){result["sns_emoji_data_present"]=true;result["sns_emoji_data_bytes"]=data->bytes.size();}
        // The native response legitimately carries field2. Reuse the pinned
        // nine-string schema already verified by the material resolver; never
        // expose its URLs/keys or infer permission to send from this snapshot.
        bool dataValid=!data;
        if(data){
            const auto wrapper=sns_wire::parse(data->bytes);
            if(wrapper.size()!=2)throw std::runtime_error("Emoji data wrapper schema");
            const auto length=sns_wire::one(wrapper,1,0,true)->integer;
            const auto& item=sns_wire::one(wrapper,2,2,true)->bytes;
            if(item.empty()||length!=item.size())throw std::runtime_error("Emoji data wrapper length");
            sns_emoji_material_response::MakeSnsDataBufferCandidate(item,result["md5"].get<std::string>());
            dataValid=true;result["sns_emoji_data_identity_verified"]=true;
        }
        const bool complete=result["md5"].is_string()&&emojiMd5(result["md5"].get<std::string>())&&
            result["width"].is_number_unsigned()&&result["width"].get<uint64_t>()>0&&
            result["height"].is_number_unsigned()&&result["height"].get<uint64_t>()>0&&
            !result["ret"].is_null()&&result["ret"]==0&&
            !result["expired_time"].is_null()&&result["expired_time"]==0&&
            result["unknown_fields"].empty()&&dataValid&&
            (result["desc"].is_null()||result["desc"].get<std::string>().find('\0')==std::string::npos);
        result["metadata_complete"]=complete;result["media_unread"]=!complete;
        if(!complete)result["unread_reason"]="missing_unknown_or_unverified_emoji_metadata";
    }catch(const std::exception&){result["unread_reason"]="invalid_or_ambiguous_emoji_wire";}
    return result;
}
inline json DecodeEmojiList(const std::vector<sns_wire::Field>& fields,unsigned listTag,unsigned countTag=0) {
    json result={{"items",json::array()},{"declared_count",nullptr},{"present",false},
        {"metadata_complete",false},{"media_unread",false}};
    bool valid=true;
    if(countTag)try{
        const auto* count=sns_wire::one(fields,countTag,0,false);
        if(count){result["declared_count"]=count->integer;if(count->integer)result["present"]=true;}
    }catch(const std::exception&){valid=false;result["present"]=true;}
    for(const auto& field:fields)if(field.number==listTag) {
        result["present"]=true;
        if(field.type!=2||result["items"].size()>=64){valid=false;continue;}
        auto item=DecodeEmojiInfo(field.bytes);
        valid=valid&&item["metadata_complete"].get<bool>();
        result["items"].push_back(std::move(item));
    }
    if(countTag&&(result["declared_count"].is_null()||result["declared_count"]!=result["items"].size()))valid=false;
    result["metadata_complete"]=valid;
    result["media_unread"]=result["present"].get<bool>()&&!valid;
    return result;
}
inline json DecodeDetailResponse(const std::string& raw,const std::string& own,const std::string& postId) {
    auto response=sns_wire::parse(raw);
    const auto base=sns_wire::parse(text(response,1,true));
    if(number(base,1,true)!=0)throw std::runtime_error("Native SNS server rejected detail request");
    const auto object=sns_wire::parse(text(response,2,true));
    const auto id=std::to_string(number(object,1,true)),owner=text(object,2,true);
    if(id=="0" || id!=postId || own.empty() || owner.empty())
        throw std::runtime_error("Native SNS detail identity mismatch");
    json comments=json::array();std::set<std::string> ids;
    for(const auto& field:object)if(field.number==12) {
        if(field.type!=2)throw std::runtime_error("Invalid SNS comment list wire type");
        auto c=sns_wire::parse(field.bytes);
        const auto cid=stable(c,12,7),parent=stable(c,11,8),from=text(c,1,true);
        if(cid=="0" || from.empty() || !ids.insert(cid).second)
            throw std::runtime_error("Native SNS comment identity missing or duplicated");
        const auto ref=text(c,9);
        // Never infer a parent from a username or similar body. Parent refs
        // come only from SnsCommentInfo fields 11/8, proven by native XML code.
        const auto to=parent=="0"?owner:ref;
        const auto images=number(c,20);
        const auto emoji=DecodeEmojiList(c,15,16);
        bool imageMedia=images!=0;
        for(const auto& mediaField:c)if(mediaField.number==21)imageMedia=true;
        const bool media=imageMedia||emoji["present"].get<bool>();
        comments.push_back(json{{"post_id",id},{"comment_id",cid},{"type",2},
            {"legacy_comment_id",number(c,7)&0xffffffffULL},{"comment_64id",std::to_string(number(c,12))},
            {"parent_legacy_comment_id",number(c,8)&0xffffffffULL},{"parent_comment_64id",std::to_string(number(c,11))},
            {"native_source",number(c,3)},
            {"native_type",number(c,4)},{"from_username",from},{"from_name",text(c,2)},
            {"to_username",to},{"to_name",""},{"content",text(c,5)},
            {"create_time",number(c,6)},{"deleted",number(c,13)!=0},
            {"parent_comment_id",parent=="0"?json(nullptr):json(parent)},
            {"reference_present",parent!="0"},{"relation_quality",parent=="0"?"native_root":"native_reference_ids"},
            {"content_kind",media?"media_or_mixed":"text"},
            {"media_unread",imageMedia||emoji["media_unread"].get<bool>()},
            {"emoji_info",emoji["items"]},{"emoji_declared_count",emoji["declared_count"]},
            {"emoji_metadata_complete",emoji["metadata_complete"]},{"comment_content_type",number(c,19)},
            {"source","native_network"}});
    }
    const auto* count10=sns_wire::one(object,10,0,false);
    const auto* count11=sns_wire::one(object,11,0,false);
    const bool bothCountsMatch=count10&&count11&&count10->integer==comments.size()&&count11->integer==comments.size();
    return json{{"own_wxid",own},{"post",{{"id",id},{"username",owner}}},
        {"comments",comments},{"live_refresh",true},{"source","native_network"},
        {"complete",false},
        {"completeness_evidence",{{"field10",count10?json(count10->integer):json(nullptr)},
            {"field11",count11?json(count11->integer):json(nullptr)},{"returned_comments",comments.size()},
            {"counts_match",bothCountsMatch},{"semantics_verified",false},
            {"missing","total/count and truncation semantics must be verified before complete=true"}}}};
}
}
