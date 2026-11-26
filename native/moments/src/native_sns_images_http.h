#pragma once
#include "native_sns_images_api.h"
#include "native_sns_text_http.h"
#include <condition_variable>
namespace sns_images_http {
using json=nlohmann::json;
struct State {
    std::mutex mutex;std::condition_variable changed;
    std::string id,hash,account,phase="preparing",error;
    bool reserved=false,finished=false,prepared=false;
    json evidence;
    json diagnostics;
    std::shared_ptr<sns_candidate::images_candidate::ImageUpload> upload;
    std::vector<std::unique_ptr<sns_candidate::NativeJob>> jobs;
};
struct Store {std::mutex mutex;std::map<std::string,std::shared_ptr<State>> states;};
inline std::shared_ptr<Store> SharedStore(){static auto value=std::make_shared<Store>();return value;}
inline bool UploadReady(){
    const auto store=SharedStore();std::lock_guard lock(store->mutex);
    for(const auto& entry:store->states){const auto& state=entry.second;std::lock_guard stateLock(state->mutex);
        // The callback holds state->mutex through durable result persistence.
        // Persistence failure clears evidence and changes phase before this
        // lock can be acquired. A registered route or completed prepare is
        // insufficient, and a test Backend's isolated store is not consulted.
        if(state->finished&&state->reserved&&state->phase=="uploaded"&&state->evidence.is_object()&&
           state->evidence.value("complete",false)&&state->evidence.value("source","")=="native_upload_snapshot")return true;
    }
    return false;
}
struct Backend {
    using Upload=std::shared_ptr<sns_candidate::images_candidate::ImageUpload>;
    std::function<std::unique_ptr<sns_candidate::NativeJob>(std::function<void()>)> queue=[](auto callback){return sns_candidate::QueueOnWechatContext(GetModuleHandleW(L"Weixin.dll"),std::move(callback));};
    std::function<Upload(const sns_candidate::images_candidate::ImageInput&)> prepare=[](const auto& input)->Upload{return sns_candidate::images_candidate::PrepareImageUploadOnWechatThread(GetModuleHandleW(L"Weixin.dll"),input);};
    std::function<sns_candidate::images_candidate::UploadSnapshot(const Upload&)> inspect=[](const auto& upload){if(!upload)throw std::runtime_error("SNS_IMAGE_NATIVE_MODEL_MISSING");return sns_candidate::images_candidate::InspectImageUploadOnWechatThread(*upload);};
    std::function<sns_candidate::images_candidate::UploadSnapshot(const Upload&)> run=[](const auto& upload){if(!upload)throw std::runtime_error("SNS_IMAGE_NATIVE_MODEL_MISSING");return sns_candidate::images_candidate::RunImageUploadOnWechatThread(*upload);};
    std::function<void(const std::filesystem::path&,const json&,bool)> persist=sns_text_http::write_durable;
    std::shared_ptr<Store> store=SharedStore();
    std::chrono::milliseconds responseWait{12000};
    // Appended for mock aggregate compatibility. Accesses copied fields only.
    std::function<std::string(const Upload&)> diagnostics=[](const auto& upload){return upload?upload->diagnostics_json():std::string{};};
};
inline json Snapshot(const State& s){
    if(!s.evidence.is_null())return s.evidence;
    json out={{"complete",false},{"publicationConfirmed",false},{"requestId",s.id},{"account",s.account},
        {"payloadHash",s.hash},{"phase",s.phase},{"dispatchReserved",s.reserved},{"error",s.error},{"doNotResubmit",s.reserved}};
    if(s.diagnostics.is_object())out["diagnostics"]=s.diagnostics;
    return out;
}
inline void Register(httplib::Server& server,
        std::function<bool(const httplib::Request&,httplib::Response&)> authorized,
        const std::filesystem::path& directory,Backend backend={}){
    auto store=backend.store;if(!store)throw std::runtime_error("SNS_IMAGE_STORE_REQUIRED");
    const auto reply=[](httplib::Response& res,int status,const json& body){res.status=status;res.set_content(body.dump(),"application/json");};
    const auto read=[store,directory,authorized,reply](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        try{
            if(req.body.size()>1024)throw std::runtime_error("SNS_IMAGE_RESULT_TOO_LARGE");
            const auto input=json::parse(req.body);const auto id=input.at("requestId").get<std::string>();
            if(!sns_text_http::valid_id(id)||input.value("expectedAccount","")!=sns_text_http::RobotAccount())
                throw std::runtime_error("SNS_IMAGE_ORIGINAL_REQUEST_REQUIRED");
            std::shared_ptr<State> s;{std::lock_guard lock(store->mutex);auto it=store->states.find(id);if(it!=store->states.end())s=it->second;}
            if(s){std::lock_guard lock(s->mutex);reply(res,s->finished?200:202,Snapshot(*s));return;}
            const auto file=directory/(id+".json");if(!std::filesystem::exists(file)){reply(res,404,{{"error","SNS_IMAGE_REQUEST_NOT_FOUND"}});return;}
            auto saved=sns_text_http::read_journal(file);
            if(saved.value("account","")!=sns_text_http::RobotAccount())throw std::runtime_error("SNS_IMAGE_ACCOUNT_MISMATCH");
            if(saved.contains("evidence")){reply(res,200,saved["evidence"]);return;}
            saved["doNotResubmit"]=true;saved["recovered"]=true;reply(res,202,saved);
        }catch(const std::exception& e){reply(res,409,{{"complete",false},{"error",e.what()}});}
    };
    server.Post("/WeChatAgent/Sns/images/upload-result",read);
    for(bool submit:{false,true})server.Post(submit?"/WeChatAgent/Sns/images/upload":"/WeChatAgent/Sns/images/prepare",
        [store,directory,authorized,reply,submit,backend](const httplib::Request& req,httplib::Response& res){
        if(!authorized(req,res))return;
        try{
            if(req.body.size()>12000)throw std::runtime_error("SNS_IMAGE_REQUEST_TOO_LARGE");
            const auto input=json::parse(req.body);sns_candidate::images_candidate::ImageInput native;
            native.request_id=input.at("requestId").get<std::string>();native.account=input.at("expectedAccount").get<std::string>();
            if(!sns_text_http::valid_id(native.request_id)||native.account!=sns_text_http::RobotAccount())
                throw std::runtime_error("SNS_IMAGE_REQUEST_BINDING_INVALID");
            native.original={input.at("path").get<std::string>(),input.at("sha256").get<std::string>(),input.at("bytes").get<uint64_t>()};
            native.image_index=input.value("imageIndex",0u);native.image_count=input.value("imageCount",1u);
            if(native.original.path.empty()||native.original.path.size()>4094||native.original.path.find('\0')!=std::string::npos||
               native.original.sha256.size()!=64||native.original.sha256.find_first_not_of("0123456789abcdef")!=std::string::npos||
               !native.original.bytes||native.original.bytes>20*1024*1024||!native.image_count||native.image_count>9||native.image_index>=native.image_count)
                throw std::runtime_error("SNS_IMAGE_INPUT_INVALID");
            // Current native path accepts prepared static files. For the
            // bounded small-original path the original is also its thumbnail;
            // larger assets need native preprocessing before admission.
            native.data=native.thumbnail=native.original;
            const json payload={{"account",native.account},{"path",native.original.path},{"sha256",native.original.sha256},
                {"bytes",native.original.bytes},{"imageIndex",native.image_index},{"imageCount",native.image_count}};
            const auto hash=sns_text_http::sha256(payload.dump());const auto file=directory/(native.request_id+".json");
            std::shared_ptr<State> state;bool create=false;
            {std::lock_guard lock(store->mutex);auto it=store->states.find(native.request_id);
                if(it!=store->states.end())state=it->second;
                else {
                    if(std::filesystem::exists(file)){auto saved=sns_text_http::read_journal(file);if(saved.value("payloadHash","")!=hash)throw std::runtime_error("SNS_IMAGE_REQUEST_CONFLICT");
                        if(saved.contains("evidence")){reply(res,200,saved["evidence"]);return;}
                        saved["doNotResubmit"]=true;reply(res,409,saved);return;}
                    if(store->states.size()>=64)throw std::runtime_error("SNS_IMAGE_REQUEST_CAPACITY");
                    state=std::make_shared<State>();state->id=native.request_id;state->account=native.account;state->hash=hash;create=true;
                    // Durable creation before publishing the executable state.
                    backend.persist(file,Snapshot(*state),true);store->states.emplace(state->id,state);
                }
            }
            {std::lock_guard lock(state->mutex);
                if(state->hash!=hash)throw std::runtime_error("SNS_IMAGE_REQUEST_CONFLICT");
                if(state->reserved||(!create&&!submit)||(!create&&state->phase!="prepared")){reply(res,state->finished?200:202,Snapshot(*state));return;}
                if(submit){state->finished=false;state->reserved=true;state->phase="upload_reserved";
                    try{backend.persist(file,Snapshot(*state),false);}catch(...){state->finished=true;state->phase="reservation_failed_no_dispatch";throw;}}
            }
            try{
                auto job=backend.queue([state,file,native,submit,backend]{
                    const auto copyDiagnostics=[&]{
                        // Diagnostics cannot turn uncertainty into evidence,
                        // and failure to read them must preserve the tombstone.
                        try{const auto value=backend.diagnostics(state->upload);if(!value.empty()){
                            const auto parsed=json::parse(value);if(parsed.is_object()){
                                std::lock_guard lock(state->mutex);state->diagnostics=parsed;
                            }}}
                        catch(...){}
                    };
                    try{
                        if(!state->prepared){state->upload=backend.prepare(native);state->prepared=true;}
                        const auto prepared=backend.inspect(state->upload);
                        if(prepared.width>640||prepared.height>640||native.original.bytes>1024*1024)
                            throw std::runtime_error("SNS_IMAGE_NATIVE_PREPROCESSING_REQUIRED");
                        if(submit){const auto uploaded=backend.run(state->upload);
                            if(uploaded.evidence_json.empty())throw std::runtime_error("SNS_IMAGE_UPLOAD_EVIDENCE_MISSING");
                            std::lock_guard lock(state->mutex);state->evidence=json::parse(uploaded.evidence_json);state->phase="uploaded";
                        }else{copyDiagnostics();std::lock_guard lock(state->mutex);state->phase="prepared";}
                    }catch(const std::exception& e){copyDiagnostics();std::lock_guard lock(state->mutex);state->error=e.what();state->phase=submit?"upload_uncertain":"prepare_failed";}
                     catch(...){copyDiagnostics();std::lock_guard lock(state->mutex);state->error="SNS_IMAGE_NATIVE_EXCEPTION";state->phase="native_unknown";}
                    {std::lock_guard lock(state->mutex);state->finished=true;auto saved=Snapshot(*state);
                        if(!state->evidence.is_null())saved={{"requestId",state->id},{"account",state->account},{"payloadHash",state->hash},{"dispatchReserved",state->reserved},{"evidence",state->evidence}};
                        try{backend.persist(file,saved,false);}catch(...){state->error="SNS_IMAGE_RESULT_PERSISTENCE_FAILED";state->evidence=nullptr;state->phase="upload_uncertain";}}
                    state->changed.notify_all();
                });
                std::lock_guard lock(state->mutex);state->jobs.push_back(std::move(job));
            }catch(const std::exception& e){std::lock_guard lock(state->mutex);state->finished=true;state->error=e.what();state->phase="queue_unknown";}
            std::unique_lock lock(state->mutex);state->changed.wait_for(lock,backend.responseWait,[&]{return state->finished;});
            reply(res,state->finished?200:202,Snapshot(*state));
        }catch(const std::exception& e){reply(res,409,{{"complete",false},{"error",e.what()},{"doNotResubmit",submit}});}
    });
}
}
