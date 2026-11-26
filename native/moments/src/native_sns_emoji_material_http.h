#pragma once
#include "native_sns_emoji_material_api.h"
#include "native_sns_candidate.h"
#include "native_sns_text_http.h"
#include "sns_emoji_material_response.h"
#include "sns_emoji_material_store.h"
#include "httplib.h"
#include <condition_variable>
#include <map>
#include <mutex>

namespace sns_emoji_material_http {
using json=nlohmann::json;
struct State {
    std::mutex mutex;std::condition_variable changed;
    std::string id,account,md5,error;json result;
    // Bounded private response retained for this exact original query. It may
    // contain CDN URLs/AES material; Snapshot must never serialize it. Keeping
    // it allows a later strict native material mapper to consume the original
    // response instead of querying again or reconstructing material from hashes.
    std::string response_wire;
    bool finished=false;ULONGLONG created=GetTickCount64();
    std::unique_ptr<sns_candidate::NativeJob> job;
};
struct Backend {
    std::chrono::milliseconds wait{15000};
    std::function<std::unique_ptr<sns_candidate::NativeJob>(std::function<void()>)> queue=[](auto callback){return sns_candidate::QueueOnWechatContext(GetModuleHandleW(L"Weixin.dll"),std::move(callback));};
    std::function<sns_candidate::comments_candidate::RawResponse(HMODULE,const std::string&,const std::string&)> read=sns_candidate::comments_candidate::ReadEmojiMaterialResponseOnWechatThread;
};
inline json Snapshot(const State& state){
    json value={{"requestId",state.id},{"account",state.account},{"md5",state.md5},
        {"finished",state.finished},{"readOnly",true},{"source",state.finished&&state.error.empty()?"native_network":"native_read_request"},
        {"commentEligible",false},{"nativeCommentMaterialRef",nullptr},{"doNotResubmit",true}};
    if(!state.finished)value["state"]="pending_query_original";
    else if(!state.error.empty()){value["state"]="unverified";value["error"]=state.error;}
    else{value["state"]=state.result.value("schemaPending",true)?"native_response_schema_pending":"native_material_admission_pending";value["nativeNetworkCompleted"]=true;value["materialResponse"]=state.result;}
    return value;
}
inline void Register(httplib::Server& server,std::function<bool(const httplib::Request&,httplib::Response&)> authorized,Backend backend={}){
    struct Store {std::mutex mutex;std::map<std::string,std::shared_ptr<State>> states;};
    auto store=std::make_shared<Store>();
    server.Post("/WeChatAgent/Sns/emoji/bind-original",[store,authorized](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        try{
            if(req.body.size()>8192)throw std::runtime_error("EMOJI_BIND_REQUEST_INVALID");
            const auto input=json::parse(req.body);
            const auto id=input.at("requestId").get<std::string>();
            const auto account=input.at("expectedAccount").get<std::string>();
            if(input.size()!=7||!sns_text_http::valid_id(id)||account!=sns_text_http::RobotAccount())
                throw std::runtime_error("EMOJI_BIND_REQUEST_INVALID");
            std::shared_ptr<State> state;
            {std::lock_guard lock(store->mutex);auto it=store->states.find(id);
                if(it==store->states.end())throw std::runtime_error("EMOJI_RESOLVE_ORIGINAL_NOT_FOUND");
                state=it->second;}
            std::lock_guard lock(state->mutex);
            if(state->account!=account||!state->finished||!state->error.empty()||state->response_wire.empty())
                throw std::runtime_error("EMOJI_BIND_ORIGINAL_UNAVAILABLE");
            const auto material=sns_emoji_material_store::SharedStore()->RegisterFromOriginal(
                id,account,state->md5,state->response_wire,input.at("path").get<std::string>(),
                input.at("sha256").get<std::string>(),input.at("bytes").get<uint64_t>(),
                input.at("width").get<uint32_t>(),input.at("height").get<uint32_t>());
            res.set_content(material.dump(),"application/json");
        }catch(const std::exception&){res.status=409;res.set_content(json{{"error","EMOJI_BIND_ORIGINAL_OR_ASSET_UNVERIFIED"},{"commentEligible",false}}.dump(),"application/json");}
    });
    const auto route=[store,authorized,backend](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        const auto reply=[&](int status,const json& value){res.status=status;res.set_content(value.dump(),"application/json");};
        try{
            if(req.body.size()>1024)throw std::runtime_error("EMOJI_RESOLVE_REQUEST_INVALID");
            const auto input=json::parse(req.body);
            const bool lookup=req.path=="/WeChatAgent/Sns/emoji/resolve-result";
            if(!input.is_object()||input.size()!=(lookup?2:3))throw std::runtime_error("EMOJI_RESOLVE_REQUEST_INVALID");
            const auto id=input.at("requestId").get<std::string>(),account=input.at("expectedAccount").get<std::string>();
            if(!sns_text_http::valid_id(id)||account!=sns_text_http::RobotAccount())throw std::runtime_error("EMOJI_RESOLVE_BINDING_INVALID");
            const std::string md5=lookup?"":input.at("md5").get<std::string>();
            if(!lookup)sns_emoji_material_request_wire::MakeRequestWire(md5);
            std::shared_ptr<State> state;bool launch=false;
            {std::lock_guard lock(store->mutex);
                const auto it=store->states.find(id);
                if(it!=store->states.end()){
                    state=it->second;
                    if(state->account!=account||(!lookup&&state->md5!=md5)){reply(409,{{"error","EMOJI_RESOLVE_REQUEST_CONFLICT"}});return;}
                }else{
                    if(lookup){reply(404,{{"error","EMOJI_RESOLVE_ORIGINAL_NOT_FOUND"},{"doNotResubmit",true}});return;}
                    // Do not evict uncertain requests: a repeated ID must not
                    // dispatch a second native request after a timeout.
                    if(store->states.size()>=32){reply(429,{{"error","EMOJI_RESOLVE_CAPACITY"}});return;}
                    state=std::make_shared<State>();state->id=id;state->account=account;state->md5=md5;
                    store->states.emplace(id,state);launch=true;
                }
            }
            if(launch){
                try{
                    auto job=backend.queue([state,backend]{
                        json result;std::string error,responseWire;
                        try{
                            const auto raw=backend.read(GetModuleHandleW(L"Weixin.dll"),state->account,state->md5);
                            if(raw.account!=state->account||raw.transport_type||raw.transport_code)throw std::runtime_error("EMOJI_RESOLVE_NATIVE_BINDING_INVALID");
                            result=sns_emoji_material_response::Decode(raw.protobuf,state->md5,sns_text_http::sha256);
                            responseWire=raw.protobuf; // Decode enforces the 2 MiB bound.
                        }catch(...){error="EMOJI_RESOLVE_NATIVE_OR_SCHEMA_UNVERIFIED";}
                        {std::lock_guard lock(state->mutex);state->result=std::move(result);state->response_wire=std::move(responseWire);state->error=std::move(error);state->finished=true;}
                        state->changed.notify_all();
                    });
                    std::lock_guard lock(state->mutex);state->job=std::move(job);
                }catch(...){std::lock_guard lock(state->mutex);state->error="EMOJI_RESOLVE_NATIVE_DISPATCH_UNVERIFIED";state->finished=true;}
            }
            std::unique_lock lock(state->mutex);
            if(launch)state->changed.wait_for(lock,backend.wait,[&]{return state->finished;});
            reply(!state->finished?202:state->error.empty()?200:502,Snapshot(*state));
        }catch(...){reply(400,{{"error","EMOJI_RESOLVE_REQUEST_REJECTED"},{"commentEligible",false}});}
    };
    server.Post("/WeChatAgent/Sns/emoji/resolve",route);
    server.Post("/WeChatAgent/Sns/emoji/resolve-result",route);
}
}
