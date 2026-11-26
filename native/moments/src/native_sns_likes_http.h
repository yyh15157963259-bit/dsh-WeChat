#pragma once
#include "native_sns_comments_http.h"
#include "sns_like_snapshot.h"
#include "sns_like_wire.h"
namespace sns_likes_http {
using json=nlohmann::json;
struct Backend: sns_comments_http::Backend {
    std::function<sns_candidate::comments_candidate::RawResponse(HMODULE,const sns_like_wire::Spec&)> sendLike=
        sns_candidate::comments_candidate::SendLikeResponseOnWechatThread;
};
inline void Register(httplib::Server& server,std::function<bool(const httplib::Request&,httplib::Response&)> authorized,
                     const std::filesystem::path& directory,Backend backend={}){
    struct Store {std::mutex mutex;std::map<std::string,std::shared_ptr<sns_comments_http::State>> jobs;};
    auto store=std::make_shared<Store>();
    server.Post("/WeChatAgent/Sns/likes/result",[=](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        try{
            if(req.body.size()>2048)throw std::runtime_error("LIKE_REQUEST_TOO_LARGE");
            auto input=json::parse(req.body);const std::string id=input.at("requestId"),account=input.at("expectedAccount");
            if(!sns_text_http::valid_id(id)||account!=sns_text_http::RobotAccount())throw std::runtime_error("LIKE_RESULT_BINDING_INVALID");
            std::lock_guard lock(store->mutex);auto j=sns_text_http::read_journal(directory/(id+".json"));
            if(j.at("account")!=account)throw std::runtime_error("LIKE_ACCOUNT_CHANGED");
            res.set_content(j.dump(),"application/json");
        }catch(const std::exception& e){res.status=404;res.set_content(json{{"confirmed",false},{"error",e.what()}}.dump(),"application/json");}
    });
    auto action=[=](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        const bool submit=req.path=="/WeChatAgent/Sns/likes/create";
        try{
            if(req.body.size()>4096)throw std::runtime_error("LIKE_REQUEST_TOO_LARGE");
            const auto input=json::parse(req.body);
            const std::string id=input.at("requestId"),post=input.at("postId"),account=input.at("expectedAccount");
            if(!sns_text_http::valid_id(id)||account!=sns_text_http::RobotAccount())throw std::runtime_error("LIKE_BINDING_INVALID");
            const auto postId=sns_comments_http::PostId(post);const auto file=directory/(id+".json");
            const json binding={{"requestId",id},{"postId",post},{"account",account},{"operation","like"}};
            std::shared_ptr<sns_comments_http::State> state;
            bool created=false;
            {std::lock_guard lock(store->mutex);
                if(submit&&std::filesystem::exists(file)){
                    auto prior=sns_text_http::read_journal(file);
                    if(prior.at("binding")!=binding)throw std::runtime_error("LIKE_REQUEST_ID_CONFLICT");
                    res.set_content(prior.dump(),"application/json");return;
                }
                const auto key=(submit?"send-":"read-")+id;
                if(store->jobs.count(key))state=store->jobs.at(key);
                else{
                    if(store->jobs.size()>=64)throw std::runtime_error("LIKE_JOB_CAPACITY");
                    state=std::make_shared<sns_comments_http::State>();store->jobs[key]=state;
                    state->snapshot={{"requestId",id},{"postId",post},{"account",account},{"binding",binding},
                        {"phase","prepared"},{"nativeAttempted",false},{"confirmed",false},{"doNotResubmit",submit}};
                    if(submit)sns_text_http::write_durable(file,state->snapshot,true);
                    created=true;
                }
            }
            if(created){
                    state->job=backend.queue([=]{
                        json j=state->snapshot;
                        try{
                            auto before=backend.read(GetModuleHandleW(L"Weixin.dll"),account,postId);
                            sns_comments_http::CheckResponseBinding(before,account,post);
                            auto snap=sns_like_snapshot::Decode(before.protobuf,account,post);
                            j["before"]=snap;
                            if(!submit){j["snapshot"]=snap;j["phase"]="read";}
                            else if(snap.at("liked")==true){j["phase"]="already_liked";j["confirmed"]=true;j["liked"]=true;j["source"]="native_network_existing_like";}
                            else{
                                sns_like_wire::Spec spec{account,snap.at("postOwner"),id,postId};
                                j["nativeAttempted"]=true;j["phase"]="native_attempt_reserved";
                                j["requestWireHash"]=sns_text_http::sha256(sns_like_wire::Request(spec));
                                {std::lock_guard lock(store->mutex);sns_text_http::write_durable(file,j,false);}
                                auto response=backend.sendLike(GetModuleHandleW(L"Weixin.dll"),spec);
                                sns_comments_http::CheckResponseBinding(response,account,post);
                                auto after=sns_like_snapshot::Decode(response.protobuf,account,post);
                                if(after.at("postOwner")!=snap.at("postOwner"))throw std::runtime_error("LIKE_POST_OWNER_CHANGED");
                                j["snapshot"]=after;
                                j["directResponseProof"]={{"source","direct_original_native_rpc_callback"},
                                    {"requestId",id},{"responseSha256",sns_text_http::sha256(response.protobuf)},
                                    {"transportType",response.transport_type},{"transportCode",response.transport_code}};
                                j["liked"]=after.at("liked");j["confirmed"]=after.at("liked");
                                j["phase"]=after.at("liked")==true?"confirmed":"uncertain";
                                j["source"]="native_direct_like_response";
                            }
                        }catch(const std::exception& e){j["error"]=e.what();j["phase"]=j.value("nativeAttempted",false)?"uncertain":"failed_before_native";j["confirmed"]=false;}
                        catch(...){j["error"]="LIKE_NATIVE_RESULT_UNKNOWN";j["phase"]="uncertain";j["confirmed"]=false;}
                        if(submit)try{std::lock_guard lock(store->mutex);sns_text_http::write_durable(file,j,false);}
                            catch(...){j["confirmed"]=false;j["error"]="LIKE_RECEIPT_PERSIST_FAILED";j["phase"]="uncertain";}
                        {std::lock_guard lock(state->mutex);state->snapshot=j;state->finished=true;}state->changed.notify_all();
                    });
            }
            std::unique_lock lock(state->mutex);
            state->changed.wait_for(lock,std::chrono::seconds(17),[&]{return state->finished;});
            res.status=state->finished?200:202;res.set_content(state->snapshot.dump(),"application/json");
        }catch(const std::exception& e){res.status=409;res.set_content(json{{"confirmed",false},{"error",e.what()}}.dump(),"application/json");}
    };
    server.Post("/WeChatAgent/Sns/likes/status",action);
    server.Post("/WeChatAgent/Sns/likes/create",action);
}
}
