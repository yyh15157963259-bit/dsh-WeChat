#pragma once
#include <Windows.h>
#include <objidl.h>
#include <xmllite.h>
#include <shlwapi.h>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <stdexcept>
#include <charconv>
#include <cmath>
#include "json.hpp"
#pragma comment(lib,"xmllite.lib")
#pragma comment(lib,"shlwapi.lib")
// Strict, bounded XML interpretation using the Windows XML parser. No DTD,
// resolver, namespace aliases or duplicate selected elements are admitted.
// Paths are from pinned 4.1.10.27 serializer3ec68c0 and media writer3e40200.
namespace sns_image_post_xml {
using json=nlohmann::json;
inline void require(bool value,const char* error){if(!value)throw std::runtime_error(error);}
inline void hr(HRESULT value){require(SUCCEEDED(value),"SNS_IMAGE_XML_PARSE_FAILED");}
template<class T>struct Ref{T* p=nullptr;~Ref(){if(p)p->Release();}};
inline std::string utf8(const wchar_t* value,UINT count){
 if(!count)return {};require(value&&count<=2*1024*1024,"SNS_IMAGE_XML_VALUE_INVALID");
 const auto size=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,count,nullptr,0,nullptr,nullptr);
 require(size>0,"SNS_IMAGE_XML_UTF8_INVALID");std::string out(size,'\0');
 require(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value,count,out.data(),size,nullptr,nullptr)==size,"SNS_IMAGE_XML_UTF8_INVALID");return out;
}
inline std::string name(IXmlReader* reader){
 const wchar_t* value=nullptr;UINT count=0;hr(reader->GetNamespaceUri(&value,&count));require(!count,"SNS_IMAGE_XML_NAMESPACE_UNSUPPORTED");
 hr(reader->GetPrefix(&value,&count));require(!count,"SNS_IMAGE_XML_NAMESPACE_UNSUPPORTED");
 hr(reader->GetLocalName(&value,&count));return utf8(value,count);
}
inline std::string value(IXmlReader* reader){const wchar_t* text=nullptr;UINT count=0;hr(reader->GetValue(&text,&count));return utf8(text,count);}
struct Node{std::string tag,text;std::map<std::string,std::string> attrs;std::vector<Node> children;};
inline bool whitespace(const std::string& s){return s.find_first_not_of(" \t\r\n")==std::string::npos;}
inline Node Parse(const std::string& xml){
 require(!xml.empty()&&xml.size()<=2*1024*1024&&xml.find('\0')==std::string::npos,"SNS_IMAGE_XML_SIZE_INVALID");
 Ref<IStream> stream;stream.p=SHCreateMemStream(reinterpret_cast<const BYTE*>(xml.data()),static_cast<UINT>(xml.size()));
 require(stream.p,"SNS_IMAGE_XML_STREAM_FAILED");Ref<IXmlReader> reader;
 hr(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(&reader.p),nullptr));
 hr(reader.p->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit));
 hr(reader.p->SetProperty(XmlReaderProperty_MaxElementDepth,48));
 hr(reader.p->SetInput(stream.p));
 std::unique_ptr<Node> root;std::vector<Node*> stack;size_t count=0;XmlNodeType type;HRESULT next;
 while((next=reader.p->Read(&type))==S_OK){
  if(type==XmlNodeType_Element){
   require(++count<=8192,"SNS_IMAGE_XML_NODE_LIMIT");Node* node;
   if(stack.empty()){require(!root,"SNS_IMAGE_XML_MULTIPLE_ROOTS");root=std::make_unique<Node>();node=root.get();}
   else{stack.back()->children.emplace_back();node=&stack.back()->children.back();}
   node->tag=name(reader.p);
   auto attribute=reader.p->MoveToFirstAttribute();
   while(attribute==S_OK){const auto key=name(reader.p);require(node->attrs.emplace(key,value(reader.p)).second,"SNS_IMAGE_XML_DUPLICATE_ATTRIBUTE");attribute=reader.p->MoveToNextAttribute();}
   hr(attribute);hr(reader.p->MoveToElement());if(!reader.p->IsEmptyElement())stack.push_back(node);
  }else if(type==XmlNodeType_EndElement){require(!stack.empty(),"SNS_IMAGE_XML_BAD_END");stack.pop_back();}
  else if(type==XmlNodeType_Text||type==XmlNodeType_CDATA||type==XmlNodeType_Whitespace){
   auto text=value(reader.p);if(stack.empty())require(whitespace(text),"SNS_IMAGE_XML_OUTSIDE_TEXT");else stack.back()->text+=text;
  }else require(type==XmlNodeType_XmlDeclaration||type==XmlNodeType_Comment,"SNS_IMAGE_XML_NODE_UNSUPPORTED");
 }
 hr(next);require(root&&stack.empty(),"SNS_IMAGE_XML_INCOMPLETE");return std::move(*root);
}
inline const Node& one(const Node& node,const std::string& tag){
 const Node* found=nullptr;for(const auto& child:node.children)if(child.tag==tag){require(!found,"SNS_IMAGE_XML_AMBIGUOUS_ELEMENT");found=&child;}
 require(found,"SNS_IMAGE_XML_REQUIRED_ELEMENT_MISSING");return *found;
}
inline std::string leaf(const Node& node){require(node.children.empty(),"SNS_IMAGE_XML_LEAF_REQUIRED");return node.text;}
inline unsigned decimal(const std::string& value){
 require(!value.empty()&&value.size()<=10&&value.find_first_not_of("0123456789")==std::string::npos,"SNS_IMAGE_XML_INTEGER_INVALID");
 uint64_t n=0;for(char c:value)n=n*10+c-'0';require(n<=UINT32_MAX,"SNS_IMAGE_XML_INTEGER_INVALID");return static_cast<unsigned>(n);
}
inline json location(const Node& node){
 const auto type=node.attrs.find("type");require(type!=node.attrs.end(),"SNS_IMAGE_XML_LOCATION_TYPE_MISSING");
 const auto t=decimal(type->second);require(t==1,"SNS_IMAGE_XML_LOCATION_TYPE_INVALID");
 return {{"url",leaf(node)},{"type",t}};
}
inline uint64_t dimension(const Node& node,const std::string& key){
 const auto i=node.attrs.find(key);require(i!=node.attrs.end(),"SNS_IMAGE_XML_DIMENSION_MISSING");
 double number=0;const auto& value=i->second;const auto parsed=std::from_chars(value.data(),value.data()+value.size(),number);
 require(parsed.ec==std::errc{}&&parsed.ptr==value.data()+value.size()&&std::isfinite(number)&&number>=1&&number<=32768&&std::floor(number)==number,"SNS_IMAGE_XML_DIMENSION_INVALID");
 return static_cast<uint64_t>(number);
}
inline json Inspect(const std::string& xml){
 const auto root=Parse(xml);require(root.tag=="TimelineObject"&&whitespace(root.text),"SNS_IMAGE_XML_TIMELINE_REQUIRED");
 const auto text=leaf(one(root,"contentDesc"));const auto privateFlag=decimal(leaf(one(root,"private")));
 require(privateFlag<=1,"SNS_IMAGE_XML_AUDIENCE_INVALID");
 const auto& content=one(root,"ContentObject");require(whitespace(content.text),"SNS_IMAGE_XML_CONTENT_TEXT_INVALID");
 require(decimal(leaf(one(content,"contentStyle")))==1,"SNS_IMAGE_XML_IMAGE_STYLE_REQUIRED");
 const auto& list=one(content,"mediaList");require(whitespace(list.text)&&!list.children.empty()&&list.children.size()<=9,"SNS_IMAGE_XML_MEDIA_COUNT_INVALID");
 json media=json::array();
 for(const auto& item:list.children){
  require(item.tag=="media"&&whitespace(item.text),"SNS_IMAGE_XML_MEDIA_ELEMENT_INVALID");
  require(decimal(leaf(one(item,"type")))==2,"SNS_IMAGE_XML_IMAGE_MEDIA_REQUIRED");
  json thumbs=json::array();for(const auto& child:item.children)if(child.tag=="thumb")thumbs.push_back(location(child));
  require(!thumbs.empty()&&thumbs.size()<=4,"SNS_IMAGE_XML_THUMB_COUNT_INVALID");
  const auto& size=one(item,"size");require(size.children.empty()&&whitespace(size.text),"SNS_IMAGE_XML_SIZE_ELEMENT_INVALID");
  require(size.attrs.count("width")&&size.attrs.count("height"),"SNS_IMAGE_XML_DIMENSIONS_MISSING");
  media.push_back({{"buffer",location(one(item,"url"))},{"thumbs",thumbs},
   {"width",dimension(size,"width")},{"height",dimension(size,"height")}});
 }
 // id is checked when present in a server response. A request XML may have
 // an empty/zero id before the server assigns the uint64 SnsObject identity.
 const Node* objectId=nullptr;for(const auto& child:root.children)if(child.tag=="id"){require(!objectId,"SNS_IMAGE_XML_AMBIGUOUS_ID");objectId=&child;}
 return {{"text",text},{"private",privateFlag},{"media",media},{"serverId",objectId?json(leaf(*objectId)):json(nullptr)}};
}
}
