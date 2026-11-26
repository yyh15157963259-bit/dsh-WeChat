#include "native_sns_likes_http.h"
#include <cassert>
#include <iostream>
#include <thread>
using namespace sns_wire;using json=nlohmann::json;
const std::string own="wxid_fixture";

// Link-time sentinels: every native operation must be replaced by a fixture.
namespace sns_candidate {
NativeJob::~NativeJob(){}
std::unique_ptr<NativeJob> QueueOnWechatContext(HMODULE,std::function<void()>){throw std::logic_error("LIVE_QUEUE_FORBIDDEN");}
namespace comments_candidate {
void CheckBinary(HMODULE){throw std::logic_error("LIVE_BINARY_CHECK_FORBIDDEN");}
RawResponse ReadCommentsResponseOnWechatThread(HMODULE,const std::string&,uint64_t){throw std::logic_error("LIVE_READ_FORBIDDEN");}
RawResponse SendCommentResponseOnWechatThread(HMODULE,const sns_comment_request_wire::Spec&){throw std::logic_error("LIVE_COMMENT_FORBIDDEN");}
RawResponse SendLikeResponseOnWechatThread(HMODULE,const sns_like_wire::Spec&){throw std::logic_error("LIVE_LIKE_FORBIDDEN");}
void InstallSyncObserver(HMODULE,SyncSink){}
bool SyncObserverReady(){return false;}
uint64_t SyncCallbacksObserved(){return 0;}
}
}

std::string response(bool liked,uint64_t post=100){return bytes(1,integer(1,0))+bytes(2,integer(1,post)+bytes(2,own)+integer(6,liked)+integer(7,123)+integer(8,0));}
int main(){
 SetEnvironmentVariableW(L"BIGFISH_NATIVE_WECHAT_ACCOUNT",L"wxid_fixture");
 sns_like_wire::Spec s{own,own,std::string(32,'a'),100};auto wire=parse(sns_like_wire::Request(s));auto group=parse(one(wire,2,2)->bytes);auto action=parse(one(group,3,2)->bytes);
 assert(one(action,5,0)->integer==1&&one(action,8,2)->bytes.empty()&&one(group,4,2,false)==nullptr);
 assert(!sns_like_snapshot::Decode(response(false),own,"100").at("liked").get<bool>());
 assert(sns_like_snapshot::Decode(response(true),own,"100").at("liked")==true);
 bool rejected=false;try{sns_like_snapshot::Decode(response(true),own,"200");}catch(...){rejected=true;}assert(rejected);
 rejected=false;try{sns_like_snapshot::Decode(bytes(1,integer(1,0))+bytes(2,integer(1,100)+bytes(2,own)),own,"100");}catch(...){rejected=true;}assert(rejected);
 auto dir=std::filesystem::temp_directory_path()/("sns-like-fixture-"+std::to_string(GetCurrentProcessId()));assert(!std::filesystem::exists(dir));
 bool liked=false,uncertain=false;int sends=0;
 sns_likes_http::Backend backend;backend.queue=[](std::function<void()> f){f();return std::unique_ptr<sns_candidate::NativeJob>{};};
 backend.read=[&](HMODULE,const std::string& account,uint64_t post){assert(account==own);return sns_candidate::comments_candidate::RawResponse{own,std::to_string(post),response(liked,post)};};
 backend.sendLike=[&](HMODULE,const sns_like_wire::Spec& v){++sends;assert(v.account==own&&v.postId==100);if(uncertain)throw std::runtime_error("FIXTURE_UNCERTAIN");liked=true;return sns_candidate::comments_candidate::RawResponse{own,"100",response(true)};};
 httplib::Server server;sns_likes_http::Register(server,[](auto&,auto&){return true;},dir,backend);int port=server.bind_to_any_port("127.0.0.1");assert(port>0);std::thread worker([&]{server.listen_after_bind();});httplib::Client client("127.0.0.1",port);
 auto call=[&](std::string route,std::string id,uint64_t post=100){auto r=client.Post("/WeChatAgent/Sns/likes/"+route,json{{"requestId",id},{"postId",std::to_string(post)},{"expectedAccount",own}}.dump(),"application/json");assert(r);return json::parse(r->body);};
 assert(call("status",std::string(32,'0')).at("snapshot").at("liked")==false&&sends==0);
 auto a=call("create",s.requestId);assert(a.at("confirmed")==true&&a.at("nativeAttempted")==true&&sends==1);
 assert(call("create",s.requestId)==a&&sends==1);assert(call("result",s.requestId)==a&&sends==1);
 assert(call("create",s.requestId,200).at("error")=="LIKE_REQUEST_ID_CONFLICT"&&sends==1);
 auto b=call("create",std::string(32,'b'));assert(b.at("phase")=="already_liked"&&b.at("nativeAttempted")==false&&sends==1);
 liked=false;uncertain=true;auto c=call("create",std::string(32,'c'));assert(c.at("phase")=="uncertain"&&c.at("nativeAttempted")==true&&sends==2);
 assert(call("create",std::string(32,'c'))==c&&sends==2);assert(call("result",std::string(32,'c'))==c&&sends==2);
 server.stop();worker.join();
 assert(std::filesystem::weakly_canonical(dir.parent_path())==std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()));std::filesystem::remove_all(dir);
 std::cout<<"PASS likes: type1 wire, own flag field6, wrong/missing binding, read-only status, one dispatch, duplicate/conflict, already-liked no-op, uncertain no retry; native calls=0\n";
}
