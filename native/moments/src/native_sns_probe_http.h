#pragma once
#include "native_sns_candidate.h"
#include "httplib.h"
#include "json.hpp"
#include <functional>
#include <map>
#include <mutex>
#include <atomic>

// Integration candidate: authenticated probe only. There is no send endpoint.
namespace sns_probe_http {
using json = nlohmann::json;
struct State {
    std::mutex mutex;
    ULONGLONG created = GetTickCount64();
    std::string status = "pending", error;
    sns_candidate::Preview preview;
    std::unique_ptr<sns_candidate::NativeJob> job;
};
inline void Register(httplib::Server& server,
    std::function<bool(const httplib::Request&,httplib::Response&)> authorized) {
    struct Store { std::mutex mutex; std::map<std::string,std::shared_ptr<State>> states; std::atomic<unsigned> next{0}; };
    auto store = std::make_shared<Store>();
    server.Post("/SnsNativeProbe", [store,authorized](const httplib::Request& req, httplib::Response& res) {
        if (!authorized(req,res)) return;
        try {
            if (req.body.size() > 12000) throw std::runtime_error("Probe body too large");
            auto input = json::parse(req.body);
            std::string expected = input.value("expectedAccount", "");
            std::string text = input.value("text", "");
            std::string audience = input.value("audience", "only_me");
            if (expected.empty() || expected.size() > 128 || text.empty() || text.size() > 2000)
                throw std::runtime_error("Expected account and 1..2000 UTF-8 text bytes");
            if (audience != "only_me" && audience != "public") throw std::runtime_error("Unsupported audience");
            auto state = std::make_shared<State>();
            const auto id = std::to_string(GetTickCount64()) + "-" + std::to_string(++store->next);
            {
                std::lock_guard lock(store->mutex);
                for (auto it=store->states.begin(); it!=store->states.end();) {
                    auto current = it->second;
                    std::lock_guard stateLock(current->mutex);
                    if (current->status != "pending" && GetTickCount64()-current->created > 300000)
                        it=store->states.erase(it);
                    else ++it;
                }
                if (store->states.size() >= 16) throw std::runtime_error("Probe capacity reached; inspect existing results");
                store->states.emplace(id,state);
            }
            try {
                std::weak_ptr<State> weak = state;
                auto module = GetModuleHandleW(L"Weixin.dll");
                auto job = sns_candidate::QueueOnWechatContext(module, [weak,module,expected,text,audience]() {
                    auto current = weak.lock(); if (!current) return;
                    try {
                        sns_candidate::Preview preview;
                        {
                            auto draft = sns_candidate::PrepareTextOnWechatThread(module,expected,text,
                                audience == "only_me" ? sns_candidate::Audience::OnlyMe : sns_candidate::Audience::Public);
                            preview = draft->preview();
                        } // Destroy native model before marking the probe ready.
                        std::lock_guard lock(current->mutex);
                        current->preview = std::move(preview); current->status = "prepared";
                    } catch (const std::exception& e) {
                        std::lock_guard lock(current->mutex); current->status="failed"; current->error=e.what();
                    } catch (...) {
                        std::lock_guard lock(current->mutex); current->status="failed_unknown"; current->error="Native probe raised an unclassified exception";
                    }
                });
                std::lock_guard lock(state->mutex); state->job = std::move(job);
            } catch (const std::exception& e) {
                std::lock_guard lock(state->mutex);
                if (state->status == "pending") { state->status="queue_failed_unknown"; state->error=e.what(); }
            }
            res.status=202;
            res.set_content(json{{"probeId",id},{"nativeSendInvoked",false},{"publishAccepted",false}}.dump(),"application/json");
        } catch (const std::exception& e) {
            res.status=400; res.set_content(json{{"error",e.what()},{"nativeSendInvoked",false},{"publishAccepted",false}}.dump(),"application/json");
        }
    });
    server.Get(R"(/SnsNativeProbe/(\d+-\d+))", [store,authorized](const httplib::Request& req, httplib::Response& res) {
        if (!authorized(req,res)) return;
        std::shared_ptr<State> state;
        {
            std::lock_guard lock(store->mutex);
            auto it=store->states.find(req.matches[1].str());
            if (it!=store->states.end()) state=it->second;
        }
        if (!state) { res.status=404; res.set_content("{\"error\":\"Unknown probe\"}","application/json"); return; }
        std::lock_guard lock(state->mutex);
        json result{{"status",state->status},{"error",state->error},{"nativeSendInvoked",false},{"publishAccepted",false}};
        if (state->status == "prepared") result["preview"]={{"account",state->preview.account},
            {"clientId",state->preview.client_id},{"contentStyle",state->preview.content_style},
            {"audience",state->preview.audience},{"origin",state->preview.origin},{"xml",state->preview.xml}};
        res.set_content(result.dump(),"application/json");
    });
}
}
