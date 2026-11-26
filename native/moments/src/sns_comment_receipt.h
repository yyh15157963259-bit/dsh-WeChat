#pragma once
#include "sns_comment_snapshot.h"
#include "sns_comment_request_wire.h"
#include <set>
namespace sns_comment_receipt {
using json=nlohmann::json;
class CompleteBaseline {
    std::string own_,post_,owner_;
    std::set<std::string> ids_;
public:
    static CompleteBaseline Capture(const json& snapshot) {
        if(snapshot.at("complete")!=true || snapshot.at("live_refresh")!=true ||
           snapshot.at("source")!="native_network")
            throw std::runtime_error("NATIVE_COMMENT_SNAPSHOT_COMPLETENESS_UNVERIFIED");
        CompleteBaseline value;
        value.own_=snapshot.at("own_wxid");value.post_=snapshot.at("post").at("id");
        value.owner_=snapshot.at("post").at("username");
        for(const auto& comment:snapshot.at("comments")) {
            const auto id=comment.at("comment_id").get<std::string>();
            if(comment.at("post_id")!=value.post_ || id=="0" || !value.ids_.insert(id).second)
                throw std::runtime_error("NATIVE_COMMENT_BASELINE_IDENTITY_INVALID");
        }
        return value;
    }
    bool Matches(const sns_comment_request_wire::Spec& request) const {
        return own_==request.ownWxid && post_==std::to_string(request.postId) && owner_==request.postOwner;
    }
    bool Contains(const std::string& id) const {return ids_.count(id)!=0;}
};
// raw must come directly from the native completion of this exact request;
// callers cannot submit a claimed receipt or reconcile from a cached snapshot.
inline json VerifyServerResponse(const std::string& raw,
        const sns_comment_request_wire::Spec& request,const CompleteBaseline& baseline) {
    if(!baseline.Matches(request))throw std::runtime_error("NATIVE_COMMENT_BASELINE_BINDING_MISMATCH");
    sns_comment_request_wire::MakeCommentRequestWire(request);
    const auto snapshot=sns_comment_snapshot::DecodeDetailResponse(raw,request.ownWxid,std::to_string(request.postId));
    if(snapshot.at("post").at("username")!=request.postOwner)throw std::runtime_error("NATIVE_COMMENT_RECEIPT_POST_OWNER_MISMATCH");
    const auto parent=std::to_string(request.parentCommentId64?request.parentCommentId64:request.parentCommentIdLegacy);
    if(!baseline.Contains(parent))throw std::runtime_error("NATIVE_COMMENT_BASELINE_PARENT_MISSING");
    std::vector<json> matches;
    for(const auto& c:snapshot.at("comments")) {
        if(c.at("native_type")==2 && !c.at("deleted").get<bool>() &&
           c.at("from_username")==request.ownWxid && c.at("to_username")==request.targetWxid &&
           c.at("parent_comment_id")==parent && c.at("content")==request.text &&
           c.at("parent_legacy_comment_id")==request.parentCommentIdLegacy &&
           c.at("parent_comment_64id")==std::to_string(request.parentCommentId64) &&
           c.at("content_kind")=="text" && c.at("media_unread")==false &&
           c.at("comment_content_type")==0 &&
           !baseline.Contains(c.at("comment_id").get<std::string>()))matches.push_back(c);
    }
    if(matches.size()!=1)throw std::runtime_error("NATIVE_COMMENT_RECEIPT_UNVERIFIED");
    return {{"confirmed",true},{"source","native_server_receipt"},{"requestId",request.requestId},
        {"postId",std::to_string(request.postId)},{"parentCommentId",parent},
        {"targetWxid",request.targetWxid},{"fromWxid",request.ownWxid},
        {"text",request.text},{"replyCommentId",matches[0].at("comment_id")}};
}
}
