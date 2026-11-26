#pragma once
#include "native_sns_candidate.h"
#include "native_sns_config.h"
#include "httplib.h"
#include "json.hpp"
#include <bcrypt.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <regex>
#include <chrono>
#include <vector>
#pragma comment(lib,"bcrypt.lib")

namespace sns_text_http {
using json=nlohmann::json;
namespace fs=std::filesystem;
inline const std::string& RobotAccount(){return sns_config::Account();}
inline long long now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
inline std::string sha256(const std::string& data) {
    BCRYPT_ALG_HANDLE alg{}; BCRYPT_HASH_HANDLE hash{}; DWORD size{},used{};
    if (BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) throw std::runtime_error("Hash provider unavailable");
    if (BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&size),sizeof(size),&used,0)<0) {
        BCryptCloseAlgorithmProvider(alg,0); throw std::runtime_error("Hash size unavailable");
    }
    std::vector<BYTE> object(size); BYTE digest[32]{};
    bool ok=BCryptCreateHash(alg,&hash,object.data(),size,nullptr,0,0)>=0;
    if(ok) ok=BCryptHashData(hash,reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),static_cast<ULONG>(data.size()),0)>=0;
    if(ok) ok=BCryptFinishHash(hash,digest,sizeof(digest),0)>=0;
    if(hash) BCryptDestroyHash(hash); BCryptCloseAlgorithmProvider(alg,0);
    if(!ok) throw std::runtime_error("Hash failed");
    std::string result; constexpr char hex[]="0123456789abcdef";
    for(BYTE b:digest) { result+=hex[b>>4]; result+=hex[b&15]; } return result;
}
inline bool valid_id(const std::string& id) { return std::regex_match(id,std::regex("[a-f0-9]{32}")); }
inline json payload(const json& input) {
    std::string account=input.value("expectedAccount","");
    std::string text=input.value("text","");
    std::string audience=input.value("audience","only_me");
    if(account!=RobotAccount()) throw std::runtime_error("Only the configured account is enabled");
    if(text.empty() || text.size()>2000 || text.find('\0')!=std::string::npos ||
       !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),static_cast<int>(text.size()),nullptr,0))
        throw std::runtime_error("Expected 1..2000 valid UTF-8 text bytes without NUL");
    if(audience!="only_me" && audience!="public") throw std::runtime_error("Only public and only_me are supported");
    return json{{"account",account},{"text",text},{"audience",audience}};
}
inline json read_journal(const fs::path& file) {
    if(fs::file_size(file)>65536) throw std::runtime_error("Oversized SNS journal; stop");
    std::ifstream in(file,std::ios::binary); if(!in) throw std::runtime_error("Cannot read SNS journal");
    auto result=json::parse(in); if(!result.is_object()) throw std::runtime_error("Invalid SNS journal"); return result;
}
inline void write_durable(const fs::path& file,const json& data,bool create) {
    fs::create_directories(file.parent_path());
    fs::path target=create ? file : fs::path(file.wstring()+L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64())+L".tmp");
    HANDLE handle=CreateFileW(target.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr);
    if(handle==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot reserve/write SNS journal; no retry");
    std::string text=data.dump(2); DWORD written{};
    bool ok=WriteFile(handle,text.data(),static_cast<DWORD>(text.size()),&written,nullptr) && written==text.size() && FlushFileBuffers(handle);
    CloseHandle(handle);
    if(!ok) throw std::runtime_error("SNS journal flush failed; inspect before retry");
    if(!create && !MoveFileExW(target.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("SNS journal replacement failed; inspect before retry");
}
struct State {
    std::mutex mutex;
    std::string id,hash,account,text,audience,status="preparing",error;
    long long created=now(); bool reserved=false,nativeAttempted=false;
    sns_candidate::Preview preview;
    std::unique_ptr<sns_candidate::Draft> draft;
    std::vector<std::unique_ptr<sns_candidate::NativeJob>> jobs;
};
inline json journal(const State& s) {
    return json{{"requestId",s.id},{"payloadHash",s.hash},{"account",s.account},{"audience",s.audience},
        {"clientId",s.preview.client_id},{"created",s.created},{"phase",s.status},
        {"submitReserved",s.reserved},{"nativeAttempted",s.nativeAttempted},{"publishAccepted",false}};
}
inline json snapshot(const State& s) {
    json result=journal(s);result["status"]=s.status;result["error"]=s.error;
    result["nativeSendInvoked"]=s.nativeAttempted;
    if(!s.preview.client_id.empty()) result["preview"]={{"account",s.preview.account},{"clientId",s.preview.client_id},
        {"contentStyle",s.preview.content_style},{"audience",s.preview.audience},{"origin",s.preview.origin},{"nativeObjectReady",s.preview.native_object_ready},{"xml",s.preview.xml}};
    return result;
}
// Caller holds the store mutex, serializing prepare/submit journal reservations.
inline void reject_recent_duplicate(const fs::path& directory,const std::string& id,const std::string& hash) {
    if(!fs::exists(directory))return;
    unsigned count=0;
    for(const auto& entry:fs::directory_iterator(directory)) {
        if(entry.path().extension()!=L".json") continue;
        if(++count>5000) throw std::runtime_error("Journal scan limit reached; inspect logs");
        if(entry.path().stem().string()==id) continue;
        auto previous=read_journal(entry.path());
        if(previous.value("payloadHash","")==hash && previous.value("submitReserved",false) && now()-previous.value("created",0LL)<1800)
            throw std::runtime_error("Matching submission exists; query requestId "+previous.value("requestId","")+" instead of resending");
    }
}
inline void Register(httplib::Server& server,std::function<bool(const httplib::Request&,httplib::Response&)> authorized,const fs::path& directory) {
    struct Store { std::mutex mutex; std::map<std::string,std::shared_ptr<State>> states; };
    auto store=std::make_shared<Store>();
    auto reply=[](httplib::Response& res,const json& data,int status=200) { res.status=status;res.set_content(data.dump(),"application/json"); };
    server.Post("/SnsNativeText/prepare",[store,authorized,directory,reply](const httplib::Request& req,httplib::Response& res) {
        if(!authorized(req,res))return;
        try {
            if(req.body.size()>12000) throw std::runtime_error("Request body too large");
            auto input=json::parse(req.body);auto data=payload(input);std::string id=input.value("requestId","");
            if(!valid_id(id)) throw std::runtime_error("Expected a lowercase UUID hex requestId");
            const auto hash=sha256(data.dump());auto state=std::make_shared<State>();
            state->id=id;state->hash=hash;state->account=data["account"];state->text=data["text"];state->audience=data["audience"];
            const auto file=directory/(id+".json");
            {
                std::lock_guard lock(store->mutex);
                if(auto found=store->states.find(id);found!=store->states.end()) {
                    std::lock_guard stateLock(found->second->mutex);
                    if(found->second->hash!=hash) throw std::runtime_error("requestId payload conflict");
                    reply(res,snapshot(*found->second),202);return;
                }
                if(fs::exists(file)) { auto previous=read_journal(file);previous["status"]="journal_only_check_required";previous["recovered"]=true;reply(res,previous,409);return; }
                for(auto it=store->states.begin();it!=store->states.end();) {
                    auto current=it->second;std::lock_guard stateLock(current->mutex);
                    if(now()-current->created>1800 && current->status!="preparing" && current->status!="submit_reserved")
                        it=store->states.erase(it); // Keep durable tombstones; never make an old request executable again.
                    else ++it;
                }
                if(store->states.size()>=64) throw std::runtime_error("SNS preparation capacity reached; inspect existing requests");
                reject_recent_duplicate(directory,id,hash);
                write_durable(file,journal(*state),true);store->states.emplace(id,state);
            }
            try {
                auto module=GetModuleHandleW(L"Weixin.dll");std::weak_ptr<State> weak=state;
                auto job=sns_candidate::QueueOnWechatContext(module,[weak,module,file]() {
                    auto s=weak.lock();if(!s)return;
                    try {
                        auto draft=sns_candidate::PrepareTextOnWechatThread(module,s->account,s->text,s->audience=="only_me"?sns_candidate::Audience::OnlyMe:sns_candidate::Audience::Public);
                        std::lock_guard lock(s->mutex);s->preview=draft->preview();s->draft=std::move(draft);s->status="prepared";
                        write_durable(file,journal(*s),false);
                    } catch(const std::exception& e) { std::lock_guard lock(s->mutex);s->status="prepare_failed";s->error=e.what(); }
                      catch(...) { std::lock_guard lock(s->mutex);s->status="prepare_failed_unknown";s->error="Unclassified native prepare exception"; }
                });
                std::lock_guard lock(state->mutex);state->jobs.push_back(std::move(job));
            } catch(const std::exception& e) { std::lock_guard lock(state->mutex);if(state->status=="preparing") {state->status="prepare_queue_failed_unknown";state->error=e.what();} }
            std::lock_guard lock(state->mutex);reply(res,snapshot(*state),202);
        } catch(const std::exception& e) {reply(res,json{{"error",e.what()},{"publishAccepted",false}},400);}
    });
    server.Post("/SnsNativeText/submit",[store,authorized,directory,reply](const httplib::Request& req,httplib::Response& res) {
        if(!authorized(req,res))return;
        try {
            if(req.body.size()>14000) throw std::runtime_error("Request body too large");
            auto input=json::parse(req.body);auto data=payload(input);std::string id=input.value("requestId","");
            if(!valid_id(id))throw std::runtime_error("Invalid requestId");
            auto hash=sha256(data.dump());std::shared_ptr<State> state;const auto file=directory/(id+".json");
            {
                std::lock_guard lock(store->mutex);
                auto found=store->states.find(id);
                if(found==store->states.end()) {
                    if(fs::exists(file)) {auto previous=read_journal(file);previous["status"]="journal_only_check_required";previous["recovered"]=true;reply(res,previous,409);return;}
                    throw std::runtime_error("Prepare the request before submitting");
                }
                state=found->second;std::lock_guard stateLock(state->mutex);
                if(state->hash!=hash || input.value("payloadHash","")!=hash || input.value("clientId","")!=state->preview.client_id || state->preview.client_id.empty())
                    throw std::runtime_error("Prepared payload/hash/clientId mismatch");
                if(state->reserved) {reply(res,snapshot(*state),202);return;}
                if(state->status!="prepared" || !state->draft || !state->preview.native_object_ready)
                    throw std::runtime_error("Native request or inner object is not ready");
                if(now()-state->created>600)throw std::runtime_error("Prepared request expired; inspect before preparing a new id");
                reject_recent_duplicate(directory,id,hash);
                // Reserve once in memory and on durable storage BEFORE queuing.
                state->reserved=true;state->status="submit_reserved";
                try {write_durable(file,journal(*state),false);}
                catch(...) {state->status="journal_failed_no_dispatch";throw;}
            }
            try {
                std::weak_ptr<State> weak=state;
                auto job=sns_candidate::QueueOnWechatContext(GetModuleHandleW(L"Weixin.dll"),[weak,file]() {
                    auto s=weak.lock();if(!s)return;
                    try {
                        sns_candidate::SubmitTextOnWechatThread(*s->draft);
                        std::lock_guard lock(s->mutex);s->nativeAttempted=s->draft->native_attempted();s->status="native_call_returned";
                        write_durable(file,journal(*s),false);
                    } catch(const std::exception& e) {
                        std::lock_guard lock(s->mutex);s->nativeAttempted=s->draft && s->draft->native_attempted();
                        s->status=s->nativeAttempted?"native_result_unknown":"failed_before_native";s->error=e.what();
                        try {write_durable(file,journal(*s),false);}catch(...) {}
                    } catch(...) {
                        std::lock_guard lock(s->mutex);s->nativeAttempted=s->draft && s->draft->native_attempted();s->status="native_result_unknown";s->error="Unclassified native submission exception; do not resend";
                        try {write_durable(file,journal(*s),false);}catch(...) {}
                    }
                });
                std::lock_guard lock(state->mutex);state->jobs.push_back(std::move(job));
            } catch(const std::exception& e) {
                std::lock_guard lock(state->mutex);
                if(state->status=="submit_reserved") {state->status="submit_queue_unknown";state->error=e.what();try{write_durable(file,journal(*state),false);}catch(...) {}}
            }
            std::lock_guard lock(state->mutex);reply(res,snapshot(*state),202);
        } catch(const std::exception& e) {reply(res,json{{"error",e.what()},{"publishAccepted",false}},409);}
    });
    server.Get(R"(/SnsNativeText/([a-f0-9]{32}))",[store,authorized,directory,reply](const httplib::Request& req,httplib::Response& res) {
        if(!authorized(req,res))return;
        try {
            std::string id=req.matches[1];std::shared_ptr<State> state;
            {std::lock_guard lock(store->mutex);auto it=store->states.find(id);if(it!=store->states.end())state=it->second;}
            if(state) {std::lock_guard lock(state->mutex);reply(res,snapshot(*state));return;}
            auto file=directory/(id+".json");
            if(fs::exists(file)) {auto previous=read_journal(file);previous["status"]="journal_only_check_required";previous["recovered"]=true;reply(res,previous);return;}
            reply(res,json{{"error","Unknown request"}},404);
        } catch(const std::exception& e) {reply(res,json{{"error",e.what()},{"publishAccepted",false}},500);}
    });
}
}
