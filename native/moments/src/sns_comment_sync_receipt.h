#pragma once
#include "sns_comment_snapshot.h"
#include "sns_comment_request_wire.h"
namespace sns_comment_sync_receipt {
using json=nlohmann::json;
// Accept raw bytes ONLY from the account-bound native SNS sync completion,
// cmdid=46. Never expose a route accepting a caller's claimed server packet.
// Schema proof: 2c3bf40 -> SnsActionGroup -> 4732e70 -> named DB columns.
inline json VerifyActionGroup(const std::string& raw,
        const sns_comment_request_wire::Spec& request,const std::string& observedAccount) {
    if(request.contentKind!=sns_comment_request_wire::ContentKind::Text)
        throw std::runtime_error("NATIVE_COMMENT_SYNC_TEXT_REQUEST_REQUIRED");
    sns_comment_request_wire::MakeCommentRequestWire(request);
    using sns_comment_snapshot::text;using sns_comment_snapshot::number;
    if(observedAccount!=request.ownWxid)throw std::runtime_error("NATIVE_COMMENT_SYNC_ACCOUNT_MISMATCH");
    const auto group=sns_wire::parse(raw);
    if(number(group,1,true)!=request.postId || text(group,5,true)!=request.requestId)
        throw std::runtime_error("NATIVE_COMMENT_SYNC_REQUEST_MISMATCH");
    const auto action=sns_wire::parse(text(group,3,true));
    const auto reference=sns_wire::parse(text(group,4,!request.topLevel));
    if(text(action,1,true)!=request.ownWxid || text(action,2,true)!=request.postOwner ||
       number(action,5,true)!=2 || number(action,6)!=0 || text(action,8,true)!=request.text ||
       (number(action,9)&0xffffffffULL)!=request.parentCommentIdLegacy ||
       number(action,12)!=request.parentCommentId64 || number(action,23)!=0)
        throw std::runtime_error("NATIVE_COMMENT_SYNC_BINDING_MISMATCH");
    if(request.topLevel){
        if(!reference.empty())throw std::runtime_error("NATIVE_COMMENT_SYNC_ROOT_HAS_REFERENCE");
    }else if(text(reference,1,true)!=request.targetWxid||number(reference,5,true)!=request.parentType)
        throw std::runtime_error("NATIVE_COMMENT_SYNC_BINDING_MISMATCH");
    for(const auto& field:action)if(field.number==14||field.number==16||field.number==17||field.number==25)
        throw std::runtime_error("NATIVE_COMMENT_SYNC_NON_TEXT_ACTION");
    const auto narrow=number(action,10)&0xffffffffULL,wide=number(action,13);
    const auto reply=std::to_string(wide?wide:narrow);
    const auto parent=std::to_string(request.parentCommentId64?request.parentCommentId64:request.parentCommentIdLegacy);
    if(reply=="0" || reply==parent)throw std::runtime_error("NATIVE_COMMENT_SYNC_NEW_ID_MISSING");
    // A server-populated reference comment ID, when present, must agree too.
    if((number(reference,10)!=0 && (number(reference,10)&0xffffffffULL)!=request.parentCommentIdLegacy) ||
       (number(reference,13)!=0 && number(reference,13)!=request.parentCommentId64))
        throw std::runtime_error("NATIVE_COMMENT_SYNC_REFERENCE_MISMATCH");
    json receipt={{"confirmed",true},{"source","native_server_receipt"},
        {"correlation","native_sns_sync_client_id"},{"requestId",request.requestId},
        {"postId",std::to_string(request.postId)},{"parentCommentId",parent},
        {"targetWxid",request.targetWxid},{"fromWxid",request.ownWxid},
        {"text",request.text},{"replyCommentId",reply}};
    if(request.topLevel){receipt["kind"]="top_level";receipt["parentCommentId"]=nullptr;receipt["commentId"]=reply;}
    return receipt;
}
// Independent strict emoji predicate. Call ONLY for account-bound native sync
// bytes, with the IDs observed before the original request. No public route or
// readiness flag is introduced by this offline-tested parser.
inline json VerifyEmojiActionGroup(const std::string& raw,
        const sns_comment_request_wire::Spec& request,const std::string& observedAccount,
        const std::set<std::string>& previousCommentIds) {
    using sns_comment_request_wire::ContentKind;
    if(request.contentKind!=ContentKind::Emoji)throw std::runtime_error("NATIVE_EMOJI_EXPLICIT_REQUEST_REQUIRED");
    sns_comment_request_wire::MakeCommentRequestWire(request);
    using sns_comment_snapshot::text;using sns_comment_snapshot::number;
    if(observedAccount!=request.ownWxid)throw std::runtime_error("NATIVE_EMOJI_ACCOUNT_MISMATCH");
    const auto group=sns_wire::parse(raw);
    for(const auto& field:group)if(field.number!=1&&field.number!=3&&field.number!=4&&field.number!=5)
        throw std::runtime_error("NATIVE_EMOJI_UNKNOWN_GROUP_FIELD");
    if(number(group,1,true)!=request.postId||text(group,5,true)!=request.requestId)
        throw std::runtime_error("NATIVE_EMOJI_REQUEST_MISMATCH");
    const auto action=sns_wire::parse(text(group,3,true));
    const auto reference=sns_wire::parse(text(group,4,!request.topLevel));
    for(const auto& field:action)if(!(field.number==1||field.number==2||field.number==4||field.number==5||
            field.number==6||field.number==7||field.number==8||field.number==9||field.number==10||
            field.number==12||field.number==13||field.number==17||field.number==18||field.number==23))
        throw std::runtime_error("NATIVE_EMOJI_UNKNOWN_OR_MIXED_ACTION");
    for(const auto& field:reference)if(field.number!=1&&field.number!=3&&field.number!=5&&
            field.number!=6&&field.number!=10&&field.number!=13)
        throw std::runtime_error("NATIVE_EMOJI_UNKNOWN_REFERENCE_FIELD");
    if(text(action,1,true)!=request.ownWxid||text(action,2,true)!=request.postOwner||
       text(action,4,true)!=request.postOwner||number(action,5,true)!=2||number(action,6)!=0||
       number(action,7)!=request.parentTime||text(action,8,true)!=request.text||
       (number(action,9)&0xffffffffULL)!=request.parentCommentIdLegacy||
       number(action,12)!=request.parentCommentId64||number(action,23,true)!=1||
       number(action,18,true)!=request.emojis.size())
        throw std::runtime_error("NATIVE_EMOJI_BINDING_MISMATCH");
    if(request.topLevel) {
        if(!reference.empty())throw std::runtime_error("NATIVE_EMOJI_ROOT_HAS_REFERENCE");
    }else if(text(reference,1,true)!=request.targetWxid||text(reference,3)!=request.targetNickname||
            number(reference,5,true)!=request.parentType||number(reference,6)!=request.parentSource)
        throw std::runtime_error("NATIVE_EMOJI_TARGET_MISMATCH");
    if((number(reference,10)!=0&&(number(reference,10)&0xffffffffULL)!=request.parentCommentIdLegacy)||
       (number(reference,13)!=0&&number(reference,13)!=request.parentCommentId64))
        throw std::runtime_error("NATIVE_EMOJI_REFERENCE_MISMATCH");
    const auto decoded=sns_comment_snapshot::DecodeEmojiList(action,17);
    if(!decoded["metadata_complete"].get<bool>()||decoded["items"].size()!=request.emojis.size())
        throw std::runtime_error("NATIVE_EMOJI_MATERIAL_UNREAD_OR_COUNT_MISMATCH");
    for(size_t i=0;i<request.emojis.size();++i) {
        const auto& actual=decoded["items"][i];const auto& expected=request.emojis[i];
        if(actual["md5"]!=expected.md5||actual["width"]!=expected.width||actual["height"]!=expected.height)
            throw std::runtime_error("NATIVE_EMOJI_MATERIAL_MISMATCH");
    }
    const auto wide=number(action,13),narrow=number(action,10)&0xffffffffULL;
    const auto reply=std::to_string(wide?wide:narrow);
    const auto parent=std::to_string(request.parentCommentId64?request.parentCommentId64:request.parentCommentIdLegacy);
    if(reply=="0"||reply==parent||previousCommentIds.count(reply))
        throw std::runtime_error("NATIVE_EMOJI_NEW_ID_MISSING");
    json receipt={{"confirmed",true},{"source","native_server_receipt"},
        {"correlation","native_sns_sync_client_id"},{"requestId",request.requestId},
        {"postId",std::to_string(request.postId)},{"parentCommentId",parent},
        {"targetWxid",request.targetWxid},{"fromWxid",request.ownWxid},
        {"text",request.text},{"replyCommentId",reply},{"contentKind","emoji"},
        {"emojiInfo",decoded["items"]}};
    if(request.topLevel){receipt["kind"]="top_level";receipt["parentCommentId"]=nullptr;receipt["commentId"]=reply;}
    return receipt;
}
}
