#include "sns_image_upload_evidence.h"
#include <windows.h>
#include <bcrypt.h>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <cassert>
#pragma comment(lib,"bcrypt.lib")
using namespace sns_image_upload_evidence;
std::string sha256(const std::string& input){
    BCRYPT_ALG_HANDLE alg=nullptr;BCRYPT_HASH_HANDLE hash=nullptr;DWORD bytes=0,size=0;
    require(BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,nullptr,0)==0,"HASH_OPEN");
    require(BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&size),sizeof(size),&bytes,0)==0,"HASH_SIZE");
    std::vector<unsigned char> object(size);unsigned char output[32];
    require(BCryptCreateHash(alg,&hash,object.data(),size,nullptr,0,0)==0,"HASH_CREATE");
    require(BCryptHashData(hash,reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),ULONG(input.size()),0)==0,"HASH_DATA");
    require(BCryptFinishHash(hash,output,32,0)==0,"HASH_FINISH");BCryptDestroyHash(hash);BCryptCloseAlgorithmProvider(alg,0);
    std::string result;for(auto c:output){result+="0123456789abcdef"[c>>4];result+="0123456789abcdef"[c&15];}return result;
}
json checks=json::array();
template<class F>void rejected(const char* name,F action){bool caught=false;try{action();}catch(const std::exception&){caught=true;}require(caught,name);checks.push_back(name);}
int main(){
    assert(sha256("abc")=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    json binding={{"requestId",std::string(32,'a')},{"account","wxid_fixture"},{"originalSha256",std::string(64,'b')},{"originalBytes",12345},
        {"clientId","native-client-001"},{"imageIndex",0},{"imageCount",2},{"width",800},{"height",600}};
    json snapshot={{"binding",binding},{"mediaType",2},{"finished",true},{"nativeOutcome","success"},{"nativeError",0},
        {"buffer",{{"url","http://cdn.example.test/mmsns/fixture/0"},{"type",1}}},
        {"thumbs",json::array({{{"url","https://cdn.example.test/mmsns/fixture/150?x=1%20a"},{"type",1}}})},
        {"nativeResultString","opaque native string; semantics unspecified"}};
    const auto good=Verify(binding,snapshot,sha256);
    assert(good.at("complete")==true&&good.at("publicationConfirmed")==false);
    assert(good.at("uploadRef")=="sns-upload-v1:"+sha256(good.at("payload").dump()));
    assert(!good.contains("mediaId")&&!good.contains("serverId"));
    assert(Verify(binding,snapshot,sha256,&good)==good);checks.push_back("real SHA256 canonical full payload and idempotent prior");
    // Cross-language fixture: fabricated detached values, real BCrypt SHA256.
    // Publishing/uploading these URLs is neither implemented nor attempted.
    const auto fixture=std::filesystem::temp_directory_path()/
        ("sns-image-upload-evidence-"+std::to_string(GetCurrentProcessId())+".json");
    std::ofstream(fixture)<<good.dump(2);
    for(const auto key:{"requestId","account","originalSha256","originalBytes","clientId","imageIndex","imageCount","width","height"}){
        auto bad=snapshot;
        if(bad["binding"][key].is_number_integer())bad["binding"][key]=bad["binding"][key].get<int>()+1;
        else bad["binding"][key]=key==std::string("originalSha256")?std::string(64,'c'):key==std::string("requestId")?std::string(32,'c'):"changed";
        rejected((std::string("exact actual binding: ")+key).c_str(),[&]{Verify(binding,bad,sha256);});
    }
    auto bad=snapshot;bad["finished"]=false;rejected("unfinished",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad.erase("thumbs");rejected("missing thumbs",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["thumbs"]=json::array();rejected("empty thumbs",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["thumbs"][0].erase("type");rejected("missing thumb type",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["thumbs"][0]["url"]="file:///C:/mock.png";rejected("thumb file marker",[&]{Verify(binding,bad,sha256);});
    auto invalid=binding;invalid["originalBytes"]=1.5;rejected("fractional byte count",[&]{Verify(invalid,snapshot,sha256);});
    invalid=binding;invalid["originalBytes"]=-1;rejected("negative byte count",[&]{Verify(invalid,snapshot,sha256);});
    invalid=binding;invalid["originalBytes"]=33554433;rejected("original byte upper bound",[&]{Verify(invalid,snapshot,sha256);});
    invalid=binding;invalid["imageIndex"]=2;rejected("index equals image count",[&]{Verify(invalid,snapshot,sha256);});
    invalid=binding;invalid["imageCount"]=10;rejected("image count upper bound",[&]{Verify(invalid,snapshot,sha256);});
    invalid=binding;invalid["height"]=0;rejected("zero image dimension",[&]{Verify(invalid,snapshot,sha256);});
    bad=snapshot;bad["finished"]="true";rejected("finished string rejected",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["buffer"]["url"]="";rejected("finished without buffer URL",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["thumbs"]=json::array();rejected("missing thumbnail",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["thumbs"][0].erase("type");rejected("missing thumbnail type",[&]{Verify(binding,bad,sha256);});
    for(const auto invalid:{"file:///C:/fake.png","marker:pending","https://user:password@cdn.test/image","https://cdn.test","https://cdn.test/with space","https://cdn.test/image#fragment","https://127.0.0.1/image","https://cdn..test/image","https://cdn.test/image%GG","https://cdn.test/image%","https://cdn.test/image\\x"}){
        bad=snapshot;bad["buffer"]["url"]=invalid;rejected(invalid,[&]{Verify(binding,bad,sha256);});
    }
    for(const auto field:{"buffer","thumbs"}){bad=snapshot;if(field==std::string("buffer"))bad[field]["type"]=2;else bad[field][0]["type"]=2;rejected("only proven URL type 1",[&]{Verify(binding,bad,sha256);});}
    bad=snapshot;bad["nativeOutcome"]="unknown";rejected("unknown native outcome",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["nativeError"]=8;rejected("native error",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["nativeError"]=-1;rejected("negative native error",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["mediaType"]=6;rejected("non-image native media",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["thumbs"].push_back(bad["thumbs"][0]);rejected("duplicate thumbnail",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;for(int i=1;i<5;++i)bad["thumbs"].push_back({{"url","https://cdn.test/thumb"+std::to_string(i)},{"type",1}});rejected("thumbnail count bound",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["nativeResultString"]=std::string(4097,'x');rejected("opaque result length bound",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad.erase("nativeResultString");rejected("missing native result",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["nativeResultString"]="";rejected("empty native result",[&]{Verify(binding,bad,sha256);});
    bad=snapshot;bad["buffer"]["url"]=std::string("https://cdn.test/")+std::string(4096,'x');rejected("URL length bound",[&]{Verify(binding,bad,sha256);});
    auto changed=binding;changed["originalSha256"]=std::string(64,'c');bad=snapshot;bad["binding"]=changed;
    rejected("same request changed original conflicts with persisted evidence",[&]{Verify(changed,bad,sha256,&good);});
    bad=snapshot;bad["buffer"]["url"]="https://cdn.test/other";rejected("same request changed native URL conflicts",[&]{Verify(binding,bad,sha256,&good);});
    auto two=snapshot;two["thumbs"].push_back({{"url","https://cdn.test/thumb2"},{"type",1}});auto originalOrder=Verify(binding,two,sha256);std::swap(two["thumbs"][0],two["thumbs"][1]);
    rejected("thumbnail order conflict",[&]{Verify(binding,two,sha256,&originalOrder);});
    changed=binding;changed["imageIndex"]=1;bad=snapshot;bad["binding"]=changed;rejected("image reordering conflicts",[&]{Verify(changed,bad,sha256,&good);});
    auto corrupt=good;corrupt["payload"]["nativeResultString"]="tampered";rejected("persisted payload hash tampering",[&]{Verify(binding,snapshot,sha256,&corrupt);});
    rejected("missing SHA implementation",[&]{Verify(binding,snapshot,{});});
    rejected("invalid SHA output",[&]{Verify(binding,snapshot,[](const auto&){return "claimed";});});
    bad=snapshot;bad["serverId"]="123";rejected("claimed server publication receipt rejected",[&]{Verify(binding,bad,sha256);});
    json report={{"passed",true},{"networkCalls",0},{"livePointerReads",0},{"realUploads",0},{"realPosts",0},{"scope","detached copied-value evidence verifier only; no native upload execution or publication receipt"},{"checks",checks}};
    const auto result_file=std::filesystem::temp_directory_path()/
        ("sns-image-upload-evidence-result-"+std::to_string(GetCurrentProcessId())+".json");
    std::ofstream(result_file)<<report.dump(2);
    std::cout<<"PASS "<<checks.size()<<" detached upload evidence checks; real uploads/posts=0; fixture="
        <<fixture.string()<<"; result="<<result_file.string()<<"\n";
}
