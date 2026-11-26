#include "sns_image_post_response.h"
#include "sns_image_post_journal.h"
#include <bcrypt.h>
#include <cassert>
#include <iostream>
#include <fstream>
#pragma comment(lib,"bcrypt.lib")
using json=nlohmann::json;using sns_wire::bytes;using sns_wire::integer;
int checks=0;
void check(bool value){if(!value)throw std::runtime_error("CHECK_FAILED");++checks;}
template<class F>void rejects(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}check(failed);}
std::string hash(const std::string& value){
 BCRYPT_ALG_HANDLE handle=nullptr;unsigned char out[32];
 if(BCryptOpenAlgorithmProvider(&handle,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)throw std::runtime_error("HASH_FAILED");
 const auto status=BCryptHash(handle,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(value.data())),static_cast<ULONG>(value.size()),out,32);BCryptCloseAlgorithmProvider(handle,0);
 if(status<0)throw std::runtime_error("HASH_FAILED");std::string result;const char* hex="0123456789abcdef";
 for(auto c:out){result+=hex[c>>4];result+=hex[c&15];}return result;
}
std::string replace(std::string s,const std::string& from,const std::string& to){const auto at=s.find(from);if(at==s.npos)throw std::runtime_error("FIXTURE_NOT_FOUND");return s.replace(at,from.size(),to);}
const std::string owner="wxid_mock",request(32,'9'),client="native-publish-client",text="你好<&>\nCiallo";
json upload(unsigned index){
 const json b={{"requestId",std::string(32,index?'b':'a')},{"account",owner},{"originalSha256",std::string(64,index?'d':'c')},
  {"originalBytes",12345+index},{"clientId","native-upload-"+std::to_string(index)},{"imageIndex",index},{"imageCount",2},{"width",300},{"height",257}};
 const json payload={{"binding",b},{"mediaType",2},{"finished",true},{"nativeOutcome","success"},{"nativeError",0},{"nativeResultString",std::string(32,index?'e':'f')},
  {"buffer",{{"url","https://cdn.example.test/image"+std::to_string(index)},{"type",1}}},
  {"thumbs",json::array({{{"url","https://cdn.example.test/thumb"+std::to_string(index)},{"type",1}}})}};
 return sns_image_upload_evidence::Verify(b,payload,hash);
}
std::string media(unsigned i){return "<media><id>native-upload-"+std::to_string(i)+"</id><type>2</type><url type=\"1\">https://cdn.example.test/image"+std::to_string(i)+"</url><thumb type=\"1\">https://cdn.example.test/thumb"+std::to_string(i)+"</thumb><size width=\"300.0\" height=\"257\"/></media>";}
std::string xml(){return "<TimelineObject><id>0</id><contentDesc><![CDATA["+text+"]]></contentDesc><private>0</private><ContentObject><contentStyle>1</contentStyle><mediaList>"+media(0)+media(1)+"</mediaList></ContentObject></TimelineObject>";}
std::string wire(const std::string& x,const std::string& c=client,unsigned audience=0){return bytes(2,integer(1,x.size())+bytes(2,x))+integer(3,0)+integer(5,audience)+integer(6,0)+bytes(7,c)+integer(9,0)+integer(13,0);}
std::string response(const std::string& x,const std::string& account=owner,uint64_t id=15054750627903779425ULL){return bytes(1,integer(1,0))+bytes(2,integer(1,id)+bytes(2,account)+bytes(5,integer(1,x.size())+bytes(2,x)));}
int main(){
 try{
 std::vector<json> uploads={upload(0),upload(1)},originals={uploads[0]["payload"]["binding"],uploads[1]["payload"]["binding"]};
 const auto x=xml(),w=wire(x);
 const auto seal=sns_image_post_binding::Create(request,owner,client,text,"public",x,w,uploads,originals,hash);
 const std::string metadata("native\0fixture",14);
 const auto stockWire=w+integer(16,0)+bytes(28,integer(1,metadata.size())+bytes(2,metadata))+integer(38,0);
 const auto stockSeal=sns_image_post_binding::Create(request,owner,client,text,"public",x,stockWire,uploads,originals,hash);
 check(stockSeal["payload"]["requestWireSha256"]==hash(stockWire));
 check(stockSeal["bindingSha256"]!=seal["bindingSha256"]);
 for(const auto& invalid:std::vector<std::string>{
  w+integer(16,1),w+integer(38,1),stockWire+integer(16,0),
  w+integer(28,0),w+bytes(28,integer(1,1)+bytes(2,metadata)),
  w+bytes(28,integer(1,0)+bytes(2,"")),
  w+bytes(28,integer(1,metadata.size())+bytes(2,metadata)+integer(3,0)),
  stockWire+bytes(28,integer(1,metadata.size())+bytes(2,metadata))})
  rejects([&]{sns_image_post_binding::Create(request,owner,client,text,"public",x,invalid,uploads,originals,hash);});
 auto server=replace(x,"<id>0</id>","<id>15054750627903779425</id>");
 auto verify=[&](const std::string& s){return sns_image_post_response::Verify(response(s),seal,request,owner,client,hash);};
 const auto receipt=verify(server);
 check(sns_image_post_response::Verify(response(server),stockSeal,request,owner,client,hash)["confirmed"]==true);
 check(receipt["confirmed"]==true&&receipt["serverId"]=="15054750627903779425"&&receipt["requestId"]==request&&receipt["text"]==text);
 check(receipt["media"].size()==2&&receipt["media"][0]["uploadRef"]==uploads[0]["uploadRef"]);
 check(verify(replace(server,"<![CDATA["+text+"]]>","你好&lt;&amp;&gt;\nCiallo"))["confirmed"]==true); // XML value equality, not regex text.
 for(const auto& bad:std::vector<std::string>{
  replace(server,text,"changed"),replace(server,"<private>0</private>","<private>1</private>"),
  replace(server,media(0)+media(1),media(1)+media(0)),replace(server,"image0","wrong"),replace(server,"thumb0","wrong"),
  replace(server,"width=\"300.0\"","width=\"301\""),replace(server,"type=\"1\"","type=\"2\""),
  replace(server,"<contentStyle>1","<contentStyle>2"),replace(server,"<type>2","<type>6"),
  replace(server,"<contentDesc>","<contentDesc/><contentDesc>"),replace(server,"<private>0</private>",""),
  replace(server,"<id>15054750627903779425</id>","<id>1</id>"),
  replace(server,media(1),""),replace(server,"<TimelineObject>","<TimelineObject xmlns=\"urn:fake\">"),
  "<!DOCTYPE TimelineObject [<!ENTITY injected SYSTEM 'file:///C:/private'>]>"+server,
  replace(server,"<url type=\"1\">","<url type=\"1\" type=\"1\">"),
  replace(server,"</url>","<hidden/></url>"),replace(server,"height=\"257\"","height=\"nan\"")})rejects([&]{verify(bad);});
 rejects([&]{sns_image_post_response::Verify(response(server),seal,std::string(32,'8'),owner,client,hash);});
 rejects([&]{sns_image_post_response::Verify(response(server),seal,request,"wxid_wrong",client,hash);});
 rejects([&]{sns_image_post_response::Verify(response(server),seal,request,owner,"wrong-client",hash);});
 rejects([&]{sns_image_post_response::Verify(response(server,"wxid_wrong"),seal,request,owner,client,hash);});
 auto changed=seal;changed["payload"]["text"]="tampered";rejects([&]{sns_image_post_response::Verify(response(server),changed,request,owner,client,hash);});
 for(const auto& badWire:std::vector<std::string>{wire(x,"wrong-client"),wire(x,client,1),w+bytes(7,client),w+integer(99,1)})rejects([&]{sns_image_post_binding::Create(request,owner,client,text,"public",x,badWire,uploads,originals,hash);});
 auto foreign=uploads;foreign[0]["payload"]["binding"]["originalSha256"]=std::string(64,'e');
 foreign[0]=sns_image_upload_evidence::Verify(foreign[0]["payload"]["binding"],foreign[0]["payload"],hash);
 rejects([&]{sns_image_post_binding::Create(request,owner,client,text,"public",x,w,foreign,originals,hash);});
 foreign=uploads;foreign[0]["payload"]["finished"]=false;rejects([&]{sns_image_post_binding::Create(request,owner,client,text,"public",x,w,foreign,originals,hash);});
 rejects([&]{sns_image_post_binding::Create(request,owner,client,text,"public",x,w,uploads,{},hash);});
 rejects([&]{sns_image_post_binding::Create(request,owner,client,"different","public",x,w,uploads,originals,hash);});
 auto onlyMe=replace(x,"<private>0</private>","<private>1</private>");const auto privateSeal=sns_image_post_binding::Create(request,owner,client,text,"only_me",onlyMe,wire(onlyMe,client,1),uploads,originals,hash);
 check(sns_image_post_response::Verify(response(replace(onlyMe,"<id>0</id>","<id>15054750627903779425</id>")),privateSeal,request,owner,client,hash)["audience"]=="only_me");
 // Durable stages are synthetic and confined to a fresh local fixture folder.
 const auto& sealed=seal;
 const auto directory=std::filesystem::temp_directory_path()/("sns-publish-journal-fixture-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
 check(!std::filesystem::exists(directory));
 check(sns_image_post_journal::ReadOriginal(directory,request,owner,hash)["confirmed"]==false&&!std::filesystem::exists(directory));
 sns_image_post_journal::Reserve(directory,sealed,hash);
 rejects([&]{sns_image_post_journal::Reserve(directory,sealed,hash);});
 check(sns_image_post_journal::ReadOriginal(directory,request,owner,hash)["doNotResubmit"]==true);
 sns_image_post_journal::Dispatch(directory,sealed,hash);
 rejects([&]{sns_image_post_journal::Dispatch(directory,sealed,hash);});
 sns_image_post_journal::NativeReturn(directory,sealed,0,0);
 const auto serverWire=response(server);
 sns_image_post_journal::Response(directory,sealed,serverWire,hash);
 check(sns_image_post_journal::ReadOriginal(directory,request,owner,hash)["error"]=="SNS_IMAGE_POST_STRICT_RECEIPT_NOT_COMMITTED");
 const auto verified=sns_image_post_response::Verify(serverWire,sealed,request,owner,client,hash);
 sns_image_post_journal::create(sns_image_post_journal::file(directory,request,".receipt.json"),verified);
 check(sns_image_post_journal::ReadOriginal(directory,request,owner,hash)["confirmed"]==true);
 rejects([&]{sns_image_post_journal::ReadOriginal(directory,request,"wxid_foreign",hash);});
 auto tampered=verified;tampered["text"]="changed";
 std::ofstream(sns_image_post_journal::file(directory,request,".receipt.json"),std::ios::binary|std::ios::trunc)<<tampered.dump();
 rejects([&]{sns_image_post_journal::ReadOriginal(directory,request,owner,hash);});
 json report={{"passed",true},{"checks",checks},{"liveNativeCalls",0},{"uploads",0},{"posts",0},{"onlySyntheticWireAndXml",true}};
 const auto result_file=std::filesystem::temp_directory_path()/("sns-publish-journal-result-"+std::to_string(GetCurrentProcessId())+".json");
 std::ofstream(result_file)<<report.dump(2);std::cout<<report.dump()<<std::endl;
 }catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
}
