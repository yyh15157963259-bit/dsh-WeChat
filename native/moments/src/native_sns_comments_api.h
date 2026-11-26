#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <string>
#include <cstdint>
#include <functional>
#include <vector>
namespace sns_comment_request_wire {struct Spec;}
namespace sns_like_wire {struct Spec;}
namespace sns_candidate::comments_candidate {
struct RawResponse {
    std::string account,post_id,protobuf;
    int transport_type=0,transport_code=0;
};
void CheckBinary(HMODULE);
RawResponse ReadCommentsResponseOnWechatThread(HMODULE,const std::string&,uint64_t);
RawResponse SendCommentResponseOnWechatThread(HMODULE,const sns_comment_request_wire::Spec&);
RawResponse SendLikeResponseOnWechatThread(HMODULE,const sns_like_wire::Spec&);
struct SyncObservation {std::string account;std::vector<std::string> action_groups;uint64_t sequence=0;};
using SyncSink=std::function<void(const SyncObservation&)>;
void InstallSyncObserver(HMODULE,SyncSink);
bool SyncObserverReady();
uint64_t SyncCallbacksObserved();
}
