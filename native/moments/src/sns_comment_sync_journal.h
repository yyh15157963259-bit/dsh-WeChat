#pragma once
#include "sns_comment_sync_receipt.h"
#include "native_sns_comments_api.h"
#include "native_sns_text_http.h"
namespace sns_comment_sync_journal {
using json=nlohmann::json;
using Spec=sns_comment_request_wire::Spec;
inline json SaveSpec(const Spec& s){json saved={{"own",s.ownWxid},{"owner",s.postOwner},{"target",s.targetWxid},
    {"nickname",s.targetNickname},{"text",s.text},{"requestId",s.requestId},{"post",std::to_string(s.postId)},
    {"parentLegacy",s.parentCommentIdLegacy},{"parentWide",std::to_string(s.parentCommentId64)},
    {"type",s.parentType},{"source",s.parentSource},{"time",s.parentTime},{"topLevel",s.topLevel}};
    if(s.contentKind==sns_comment_request_wire::ContentKind::Emoji){
        saved["wireRevision"]=2;
        saved["contentKind"]="emoji";saved["emojis"]=json::array();
        for(const auto& emoji:s.emojis)saved["emojis"].push_back({{"md5",emoji.md5},{"width",emoji.width},{"height",emoji.height}});
    }
    return saved;
}
inline Spec LoadSpec(const json& j){Spec s;s.ownWxid=j.at("own");s.postOwner=j.at("owner");s.targetWxid=j.at("target");
    s.targetNickname=j.at("nickname");s.text=j.at("text");s.requestId=j.at("requestId");
    s.postId=std::stoull(j.at("post").get<std::string>());s.parentCommentIdLegacy=j.at("parentLegacy");
    s.parentCommentId64=std::stoull(j.at("parentWide").get<std::string>());s.parentType=j.at("type");
    s.parentSource=j.at("source");s.parentTime=j.at("time");s.topLevel=j.value("topLevel",false);
    const auto kind=j.value("contentKind",std::string("text"));
    if(kind=="emoji"){
        s.contentKind=sns_comment_request_wire::ContentKind::Emoji;
        for(const auto& emoji:j.at("emojis"))s.emojis.push_back({emoji.at("md5"),emoji.at("width"),emoji.at("height")});
    }else if(kind!="text")throw std::runtime_error("NATIVE_COMMENT_JOURNAL_CONTENT_KIND_INVALID");
    return s;
}
// Hash reconstruction for RECEIPT CORRELATION ONLY. Never pass this to a
// sender. Existing pub12 journals retain their exact old wire hash and remain
// attempted; a newer encoder must not rewrite or rearm the original request.
inline std::string RecordedWire(const Spec& s,const json& saved){
    const auto current=sns_comment_request_wire::MakeCommentRequestWire(s);
    if(s.contentKind!=sns_comment_request_wire::ContentKind::Emoji)return current;
    const auto revision=saved.value("wireRevision",1);
    if(revision==2)return current;
    if(revision!=1)throw std::runtime_error("NATIVE_EMOJI_JOURNAL_WIRE_REVISION_UNKNOWN");
    using sns_wire::parse;using sns_wire::one;using sns_wire::bytes;using sns_wire::integer;
    const auto request=parse(current),group=parse(one(request,2,2)->bytes);
    const auto action=parse(one(group,3,2)->bytes);
    std::string legacyAction;
    for(const auto& f:action){
        if(f.number==18)continue;
        legacyAction+=f.type==0?integer(f.number,f.number==23?0:f.integer):bytes(f.number,f.bytes);
    }
    std::string legacyGroup=integer(1,s.postId)+bytes(3,legacyAction);
    if(const auto* ref=one(group,4,2,false))legacyGroup+=bytes(4,ref->bytes);
    return bytes(2,legacyGroup)+bytes(3,s.requestId);
}
// Caller holds the shared journal mutex. Does not create files, reserve or send.
inline json Apply(const std::filesystem::path& directory,const std::string& account,
                  const std::string& packet,uint64_t sequence){
    using sns_comment_snapshot::text;
    const auto group=sns_wire::parse(packet);const auto id=text(group,5,true);
    if(!sns_text_http::valid_id(id))return nullptr;
    const auto file=directory/(id+".json");if(!std::filesystem::exists(file))return nullptr;
    auto state=sns_text_http::read_journal(file);
    if(state.value("confirmed",false))return nullptr;
    if(!state.value("nativeAttempted",false)||!state.contains("nativeSpec"))return nullptr;
    const auto spec=LoadSpec(state.at("nativeSpec"));const auto& b=state.at("binding");
    const json parent=spec.topLevel?json(nullptr):json(std::to_string(spec.parentCommentId64?spec.parentCommentId64:spec.parentCommentIdLegacy));
    if(state.at("requestId")!=id||spec.requestId!=id||b.at("requestId")!=id||b.at("expectedAccount")!=account||
       b.at("postId")!=std::to_string(spec.postId)||b.at("parentCommentId")!=parent||
       b.at("targetWxid")!=spec.targetWxid||b.at("text")!=spec.text||
       state.at("payloadHash")!=sns_text_http::sha256(b.dump())||
       (spec.topLevel&&b.value("kind",std::string())!="top_level")||
       state.at("nativeRequestWireHash")!=sns_text_http::sha256(RecordedWire(spec,state.at("nativeSpec"))))
        throw std::runtime_error("NATIVE_COMMENT_SYNC_JOURNAL_BINDING_MISMATCH");
    json receipt;
    if(spec.contentKind==sns_comment_request_wire::ContentKind::Emoji){
        if(b.value("contentKind",std::string())!="emoji"||!b.contains("nativeCommentMaterialRef"))
            throw std::runtime_error("NATIVE_EMOJI_JOURNAL_BINDING_MISMATCH");
        const auto ids=state.at("baselineCommentIds").get<std::set<std::string>>();
        receipt=sns_comment_sync_receipt::VerifyEmojiActionGroup(packet,spec,account,ids);
    }else receipt=sns_comment_sync_receipt::VerifyActionGroup(packet,spec,account);
    for(auto it=receipt.begin();it!=receipt.end();++it)state[it.key()]=it.value();
    state["phase"]="confirmed";state.erase("error");
    state["syncProof"]={{"sequence",sequence},{"account",account},
        {"nativeServerPacketSha256",sns_text_http::sha256(packet)}};
    sns_text_http::write_durable(file,state,false);return state;
}
}
