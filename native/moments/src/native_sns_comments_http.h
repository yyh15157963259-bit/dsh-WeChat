#pragma once
#include "native_sns_comments_api.h"
#include "native_sns_candidate.h"
#include "sns_comment_snapshot.h"
#include "sns_comment_receipt.h"
#include "sns_comment_sync_journal.h"
#include "sns_emoji_material_store.h"
#include "native_sns_text_http.h"
#include "httplib.h"
#include "json.hpp"
#include <condition_variable>
#include <chrono>
#include <map>
#include <mutex>
#include <atomic>

namespace sns_comments_http {
using json=nlohmann::json;
inline json Capabilities() {
    bool ready=false;std::string error;
    try {sns_candidate::comments_candidate::CheckBinary(GetModuleHandleW(L"Weixin.dll"));ready=true;}
    catch(const std::exception& e){error=e.what();}
    return {{"protocol","dsh-sns-v1"},{"commentRefresh",ready},{"targetedReply",ready},
        {"likeState",ready},{"likeSubmit",ready},
        {"replyReceipt",ready},{"commentCompletenessVerified",false},
        {"commentSyncReceipt",sns_candidate::comments_candidate::SyncObserverReady()},
        {"ownPostTopLevelComment",ready&&sns_candidate::comments_candidate::SyncObserverReady()},
        {"ownPostEmojiComment",ready&&sns_candidate::comments_candidate::SyncObserverReady()},
        {"emojiMaterialBindingInstalled",true},{"commentEmojiSubmit",ready},
        {"commentEmojiReceipt",sns_candidate::comments_candidate::SyncObserverReady()},
        {"syncCallbacksObserved",sns_candidate::comments_candidate::SyncCallbacksObserved()},
        {"nativeCommentRevision","20261126-own-post-emoji-v6"},{"error",error}};
}
struct State {
    std::mutex mutex;std::condition_variable changed;
    bool finished=false;std::string error,id;json snapshot;
    ULONGLONG created=GetTickCount64();
    std::unique_ptr<sns_candidate::NativeJob> job;
};
struct Backend {
    std::function<std::unique_ptr<sns_candidate::NativeJob>(std::function<void()>)> queue=[](std::function<void()> callback){return sns_candidate::QueueOnWechatContext(GetModuleHandleW(L"Weixin.dll"),std::move(callback));};
    std::function<sns_candidate::comments_candidate::RawResponse(HMODULE,const std::string&,uint64_t)> read=sns_candidate::comments_candidate::ReadCommentsResponseOnWechatThread;
    std::function<sns_candidate::comments_candidate::RawResponse(HMODULE,const sns_comment_request_wire::Spec&)> send=sns_candidate::comments_candidate::SendCommentResponseOnWechatThread;
    std::function<json(const std::string&,const std::string&,const std::string&)> decode=sns_comment_snapshot::DecodeDetailResponse;
    std::function<void(sns_candidate::comments_candidate::SyncSink)> subscribe=[](auto sink){sns_candidate::comments_candidate::InstallSyncObserver(GetModuleHandleW(L"Weixin.dll"),std::move(sink));};
    std::function<bool()> syncReady=sns_candidate::comments_candidate::SyncObserverReady;
    std::function<sns_comment_request_wire::EmojiSpec(const std::string&,const std::string&)> resolveEmoji=
        [](const std::string& reference,const std::string& account){return sns_emoji_material_store::SharedStore()->Resolve(reference,account);};
};
inline void CheckResponseBinding(const sns_candidate::comments_candidate::RawResponse& response,
        const std::string& account,const std::string& post) {
    if(response.account!=account||response.post_id!=post||response.transport_type||response.transport_code)
        throw std::runtime_error("NATIVE_COMMENT_RESPONSE_BINDING_INVALID");
}
inline uint64_t PostId(const std::string& text) {
    if(text.empty()||text.size()>20||text[0]=='0')throw std::runtime_error("COMMENT_STABLE_ID_REQUIRED");
    uint64_t value=0;
    for(char c:text){if(c<'0'||c>'9'||value>(UINT64_MAX-unsigned(c-'0'))/10)throw std::runtime_error("COMMENT_STABLE_ID_REQUIRED");value=value*10+unsigned(c-'0');}
    return value;
}
inline void Register(httplib::Server& server,
        std::function<bool(const httplib::Request&,httplib::Response&)> authorized,const std::filesystem::path& directory,Backend backend={}) {
    struct Store{std::mutex mutex,journal;std::map<std::string,std::shared_ptr<State>> states;std::atomic<unsigned> next{0};};
    auto store=std::make_shared<Store>();
    try{backend.subscribe([store,directory](const sns_candidate::comments_candidate::SyncObservation& observation){
        for(const auto& packet:observation.action_groups)try{
            json result;{std::lock_guard lock(store->journal);
                result=sns_comment_sync_journal::Apply(directory,observation.account,packet,observation.sequence);}
            if(result.is_null())continue;
            std::shared_ptr<State> current;
            {std::lock_guard lock(store->mutex);auto it=store->states.find("reply-"+result.at("requestId").get<std::string>());
                if(it!=store->states.end())current=it->second;}
            if(current){{std::lock_guard lock(current->mutex);current->snapshot=result;current->finished=true;}current->changed.notify_all();}
        }catch(...){}
    });}catch(...){/* Read-only refresh remains available; syncReady stays false. */}
    server.Post("/WeChatAgent/Sns/comments/read",[store,authorized,backend](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        const auto reply=[&](int code,const json& body){res.status=code;res.set_content(body.dump(),"application/json");};
        try {
            if(req.body.size()>2048)throw std::runtime_error("COMMENT_REFRESH_REQUEST_TOO_LARGE");
            const auto input=json::parse(req.body);
            const std::string account=input.at("expectedAccount").get<std::string>();
            const std::string post=input.at("postId").get<std::string>();
            if(account!=sns_text_http::RobotAccount())throw std::runtime_error("NATIVE_SNS_ACCOUNT_MISMATCH");
            const auto post_id=PostId(post);
            auto state=std::make_shared<State>();
            state->id=std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64())+"-"+std::to_string(++store->next);
            {
                std::lock_guard lock(store->mutex);
                for(auto it=store->states.begin();it!=store->states.end();) {
                    auto prior=it->second;
                    std::lock_guard state_lock(prior->mutex);
                    if(prior->finished&&GetTickCount64()-prior->created>300000)it=store->states.erase(it);else ++it;
                }
                if(store->states.size()>=16)throw std::runtime_error("NATIVE_COMMENT_REFRESH_CAPACITY");
                store->states.emplace(state->id,state);
            }
            std::weak_ptr<State> weak=state;
            try {
                auto job=backend.queue([weak,account,post,post_id,backend](){
                    auto current=weak.lock();if(!current)return;
                    json snapshot;std::string error;
                    try {
                        const auto raw=backend.read(GetModuleHandleW(L"Weixin.dll"),account,post_id);
                        CheckResponseBinding(raw,account,post);
                        snapshot=backend.decode(raw.protobuf,account,post);
                        snapshot["transportProof"]={{"requestId",current->id},{"version","4.1.10.27"},{"pid",GetCurrentProcessId()},{"nativeNetworkCompleted",true}};
                    }catch(const std::exception& e){error=e.what();}catch(...){error="NATIVE_COMMENT_REFRESH_NATIVE_EXCEPTION";}
                    {std::lock_guard lock(current->mutex);current->snapshot=std::move(snapshot);current->error=std::move(error);current->finished=true;}
                    current->changed.notify_all();
                });
                std::lock_guard lock(state->mutex);state->job=std::move(job);
            }catch(const std::exception& e){std::lock_guard lock(state->mutex);state->error=e.what();state->finished=true;}
            std::unique_lock lock(state->mutex);
            if(!state->changed.wait_for(lock,std::chrono::seconds(17),[&]{return state->finished;})) {
                reply(504,{{"ok",false},{"error","NATIVE_COMMENT_REFRESH_TIMEOUT"},{"requestId",state->id},{"live_refresh",false},{"complete",false}});return;
            }
            if(!state->error.empty())reply(502,{{"ok",false},{"error",state->error},{"requestId",state->id},{"live_refresh",false},{"complete",false}});
            else reply(200,state->snapshot);
        }catch(const std::exception& e){reply(400,{{"ok",false},{"error",e.what()},{"live_refresh",false},{"complete",false}});}
    });
    const auto submit=[store,authorized,directory,backend](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        const auto reply=[&](int code,const json& body){res.status=code;res.set_content(body.dump(),"application/json");};
        try {
            if(req.body.size()>6000)throw std::runtime_error("COMMENT_REPLY_REQUEST_TOO_LARGE");
            const auto input=json::parse(req.body);
            const bool topLevel=req.path=="/WeChatAgent/Sns/comments/create";
            const bool emoji=input.value("contentKind",std::string("text"))=="emoji";
            if(input.value("contentKind",std::string("text"))!="text"&&!emoji)
                throw std::runtime_error("COMMENT_CONTENT_KIND_INVALID");
            if(!emoji&&input.contains("nativeCommentMaterialRef"))throw std::runtime_error("COMMENT_UNEXPECTED_EMOJI_MATERIAL");
            const auto id=input.at("requestId").get<std::string>();
            if(!sns_text_http::valid_id(id))throw std::runtime_error("COMMENT_REQUEST_ID_INVALID");
            json binding={{"requestId",id},{"expectedAccount",input.at("expectedAccount")},
                {"postId",input.at("postId")},{"parentCommentId",topLevel?json(nullptr):input.at("parentCommentId")},
                {"targetWxid",topLevel?input.at("expectedAccount"):input.at("targetWxid")},{"text",input.at("text")},{"digest",input.at("digest")}};
            if(emoji){
                binding["contentKind"]="emoji";
                binding["nativeCommentMaterialRef"]=input.at("nativeCommentMaterialRef");
                // Lookup verifies the exact current-process material. Repeated
                // original submissions still return their durable result below.
            }
            if(topLevel){
                if(input.contains("parentCommentId")||input.contains("targetWxid"))throw std::runtime_error("COMMENT_ROOT_HAS_REPLY_BINDING");
                binding["kind"]="top_level";
            }
            const auto account=binding.at("expectedAccount").get<std::string>();
            const auto post=binding.at("postId").get<std::string>();
            const auto parent=topLevel?std::string():binding.at("parentCommentId").get<std::string>();
            const auto target=binding.at("targetWxid").get<std::string>();
            const auto text=binding.at("text").get<std::string>();
            if(account!=sns_text_http::RobotAccount()||!sns_comment_request_wire::identifier(target)||
               (!emoji&&text.empty())||(emoji&&!text.empty())||text.size()>800||text.find('\0')!=std::string::npos||
               (!text.empty()&&!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0)))
                throw std::runtime_error("COMMENT_REPLY_BINDING_INVALID");
            PostId(post);if(!topLevel)PostId(parent);
            const auto hash=sns_text_http::sha256(binding.dump());
            const auto file=directory/(id+".json");
            auto state=std::make_shared<State>();state->id=id;
            {
                std::lock_guard lock(store->mutex);
                std::lock_guard journal_lock(store->journal);
                if(std::filesystem::exists(file)) {
                    const auto prior=sns_text_http::read_journal(file);
                    if(prior.at("payloadHash")!=hash)throw std::runtime_error("COMMENT_REQUEST_ID_CONFLICT");
                    reply(200,prior);return;
                }
                if(store->states.size()>=32)throw std::runtime_error("NATIVE_COMMENT_REPLY_CAPACITY");
                state->snapshot={{"requestId",id},{"payloadHash",hash},{"confirmed",false},
                    {"phase","reserved"},{"nativeAttempted",false},{"binding",binding}};
                sns_text_http::write_durable(file,state->snapshot,true);
                store->states.emplace("reply-"+id,state);
            }
            std::weak_ptr<State> weak=state;
            try {
                auto job=backend.queue([weak,binding,file,backend,store](){
                    auto current=weak.lock();if(!current)return;
                    json result;{std::lock_guard lock(current->mutex);result=current->snapshot;}
                    try {
                        const auto account=binding.at("expectedAccount").get<std::string>();
                        const auto post=binding.at("postId").get<std::string>();
                        const bool topLevel=binding.value("kind",std::string())=="top_level";
                        const auto parent=topLevel?std::string():binding.at("parentCommentId").get<std::string>();
                        const auto target=binding.at("targetWxid").get<std::string>();
                        const auto raw=backend.read(GetModuleHandleW(L"Weixin.dll"),account,PostId(post));
                        CheckResponseBinding(raw,account,post);
                        const auto fresh=backend.decode(raw.protobuf,account,post);
                        const bool sync=backend.syncReady();
                        if(topLevel&&!sync)throw std::runtime_error("NATIVE_TOP_LEVEL_COMMENT_SYNC_RECEIPT_REQUIRED");
                        if(fresh.at("complete")!=true&&!sync)throw std::runtime_error("NATIVE_COMMENT_SNAPSHOT_COMPLETENESS_UNVERIFIED");
                        sns_comment_request_wire::Spec spec;
                        spec.ownWxid=account;spec.postOwner=fresh.at("post").at("username");
                        spec.targetWxid=target;spec.text=binding.at("text");spec.requestId=binding.at("requestId");
                        spec.postId=PostId(post);spec.topLevel=topLevel;
                        if(binding.value("contentKind",std::string("text"))=="emoji"){
                            if(!sync)throw std::runtime_error("NATIVE_EMOJI_SYNC_RECEIPT_REQUIRED");
                            spec.contentKind=sns_comment_request_wire::ContentKind::Emoji;
                            spec.emojis.push_back(backend.resolveEmoji(
                                binding.at("nativeCommentMaterialRef").get<std::string>(),account));
                        }
                        if(topLevel){
                            if(spec.postOwner!=account||target!=account)throw std::runtime_error("COMMENT_ROOT_OWN_POST_REQUIRED");
                        }else{
                        std::vector<json> matches;
                        for(const auto& c:fresh.at("comments")) {
                            if(c.at("comment_id")==parent)matches.push_back(c);
                        }
                        if(matches.size()!=1||matches[0].at("from_username")!=target||
                           matches[0].at("deleted")!=false||matches[0].at("native_type")!=2)
                            throw std::runtime_error("COMMENT_TARGET_NOT_UNIQUE_OR_CHANGED");
                        const auto& c=matches[0];spec.targetNickname=c.at("from_name");
                        spec.parentCommentIdLegacy=c.at("legacy_comment_id").get<uint32_t>();
                        const auto wide=c.at("comment_64id").get<std::string>();
                        spec.parentCommentId64=wide=="0"?0:PostId(wide);
                        spec.parentType=c.at("native_type");spec.parentSource=c.at("native_source");spec.parentTime=c.at("create_time");
                        }
                        const auto wire=sns_comment_request_wire::MakeCommentRequestWire(spec);
                        result["nativeAttempted"]=true;result["phase"]="native_attempt_reserved";
                        result["nativeSpec"]=sns_comment_sync_journal::SaveSpec(spec);
                        result["nativeRequestWireHash"]=sns_text_http::sha256(wire);
                        json baselineIds=json::array();
                        for(const auto& comment:fresh.at("comments"))baselineIds.push_back(comment.at("comment_id"));
                        if(spec.contentKind==sns_comment_request_wire::ContentKind::Emoji){
                            if(baselineIds.size()>512)throw std::runtime_error("NATIVE_EMOJI_BASELINE_LIMIT");
                            result["baselineCommentIds"]=baselineIds;
                        }
                        // Keep a bounded diagnostic summary in the durable journal.
                        // Count agreement alone never upgrades baseline completeness.
                        result["baselineProof"]={{"source","native_network"},{"complete",fresh.at("complete")},
                            {"responseSha256",sns_text_http::sha256(raw.protobuf)},
                            {"commentCount",baselineIds.size()},{"commentIdsSha256",sns_text_http::sha256(baselineIds.dump())}};
                        {std::lock_guard lock(store->journal);sns_text_http::write_durable(file,result,false);}
                        const auto response=backend.send(GetModuleHandleW(L"Weixin.dll"),spec);
                        CheckResponseBinding(response,account,post);
                        result["directResponseProof"]={{"source","direct_original_native_rpc_callback"},
                            {"requestId",spec.requestId},{"account",account},{"postId",post},
                            {"responseSha256",sns_text_http::sha256(response.protobuf)},
                            {"responseBytes",response.protobuf.size()},{"transportType",response.transport_type},
                            {"transportCode",response.transport_code},{"commentReceiptConfirmed",false}};
                        if(sync){
                            const auto accepted=sns_comment_snapshot::DecodeDetailResponse(response.protobuf,account,post);
                            if(accepted.at("post").at("username")!=spec.postOwner)throw std::runtime_error("COMMENT_POST_OWNER_CHANGED");
                            result["phase"]="awaiting_native_sync_receipt";result["confirmed"]=false;
                        }else{
                            const auto baseline=sns_comment_receipt::CompleteBaseline::Capture(fresh);
                            const auto receipt=sns_comment_receipt::VerifyServerResponse(response.protobuf,spec,baseline);
                            for(auto it=receipt.begin();it!=receipt.end();++it)result[it.key()]=it.value();
                            result["phase"]="confirmed";
                        }
                    }catch(const std::exception& e){result["error"]=e.what();result["phase"]=result.value("nativeAttempted",false)?"uncertain":"failed_before_native";result["confirmed"]=false;}
                    catch(...){result["error"]="NATIVE_COMMENT_RESULT_UNKNOWN";result["phase"]="uncertain";result["confirmed"]=false;}
                    try {std::lock_guard lock(store->journal);
                        const auto prior=sns_text_http::read_journal(file);
                        if(prior.value("confirmed",false)&&prior.at("payloadHash")==result.at("payloadHash"))result=prior;
                        else sns_text_http::write_durable(file,result,false);
                    }catch(...){result["confirmed"]=false;result["error"]="NATIVE_COMMENT_RECEIPT_PERSIST_FAILED";}
                    {std::lock_guard lock(current->mutex);if(!current->snapshot.value("confirmed",false))current->snapshot=std::move(result);current->finished=true;}
                    current->changed.notify_all();
                });
                std::lock_guard lock(state->mutex);state->job=std::move(job);
            }catch(const std::exception& e){std::lock_guard lock(state->mutex);state->snapshot["error"]=e.what();state->snapshot["phase"]="queue_failed";state->finished=true;sns_text_http::write_durable(file,state->snapshot,false);}
            std::unique_lock lock(state->mutex);
            state->changed.wait_for(lock,std::chrono::seconds(17),[&]{return state->finished;});
            reply(state->finished?200:202,state->snapshot);
        }catch(const std::exception& e){reply(409,{{"confirmed",false},{"error",e.what()}});}
    };
    server.Post("/WeChatAgent/Sns/comments/reply",submit);
    server.Post("/WeChatAgent/Sns/comments/create",submit);
    server.Post("/WeChatAgent/Sns/comments/result",[authorized,directory,store](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        try {
            if(req.body.size()>2048)throw std::runtime_error("COMMENT_RESULT_REQUEST_TOO_LARGE");
            const auto input=json::parse(req.body);const auto id=input.at("requestId").get<std::string>();
            if(!sns_text_http::valid_id(id)||input.at("expectedAccount")!=sns_text_http::RobotAccount())throw std::runtime_error("COMMENT_RESULT_BINDING_INVALID");
            const auto file=directory/(id+".json");
            if(!std::filesystem::exists(file))throw std::runtime_error("COMMENT_REQUEST_NOT_FOUND");
            std::lock_guard lock(store->journal);const auto result=sns_text_http::read_journal(file);
            if(result.at("binding").at("expectedAccount")!=input.at("expectedAccount"))throw std::runtime_error("COMMENT_RESULT_ACCOUNT_CHANGED");
            res.set_content(result.dump(),"application/json");
        }catch(const std::exception& e){res.status=404;res.set_content(json{{"confirmed",false},{"error",e.what()}}.dump(),"application/json");}
    });
}
}
