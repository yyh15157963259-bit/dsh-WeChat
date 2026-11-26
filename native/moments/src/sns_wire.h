#pragma once
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Bounded protobuf wire parser. This does not infer field semantics: the caller
// must use the version-verified schema, and require exact scalar cardinality.
namespace sns_wire {
struct Field { unsigned number=0,type=0;uint64_t integer=0;std::string bytes; };
inline uint64_t varint(std::string_view data,size_t& at) {
    uint64_t value=0;
    for(unsigned shift=0;shift<70;shift+=7) {
        if(at==data.size())throw std::runtime_error("Truncated protobuf varint");
        const auto byte=static_cast<unsigned char>(data[at++]);
        if(shift==63 && (byte&0xfe))throw std::runtime_error("Protobuf uint64 overflow");
        value|=uint64_t(byte&0x7f)<<shift;
        if(!(byte&0x80))return value;
    }
    throw std::runtime_error("Oversized protobuf varint");
}
inline std::vector<Field> parse(std::string_view data) {
    if(data.size()>8*1024*1024)throw std::runtime_error("Oversized protobuf response");
    std::vector<Field> fields;size_t at=0;
    while(at<data.size()) {
        if(fields.size()>=50000)throw std::runtime_error("Protobuf field limit exceeded");
        const auto tag=varint(data,at);
        if(!(tag>>3) || (tag>>3)>0x1fffffff)throw std::runtime_error("Invalid protobuf field number");
        Field field;field.number=unsigned(tag>>3);field.type=unsigned(tag&7);
        if(field.type==0)field.integer=varint(data,at);
        else if(field.type==1 || field.type==5) {
            const size_t count=field.type==1?8:4;
            if(count>data.size()-at)throw std::runtime_error("Truncated protobuf fixed integer");
            for(size_t i=0;i<count;i++)field.integer|=uint64_t(static_cast<unsigned char>(data[at++]))<<(8*i);
        } else if(field.type==2) {
            const auto count=varint(data,at);
            if(count>data.size()-at)throw std::runtime_error("Truncated protobuf bytes");
            field.bytes=std::string(data.substr(at,size_t(count)));at+=size_t(count);
        } else throw std::runtime_error("Unsupported protobuf wire type");
        fields.push_back(std::move(field));
    }
    return fields;
}
inline const Field* one(const std::vector<Field>& fields,unsigned number,unsigned type,bool required=true) {
    const Field* result=nullptr;
    for(const auto& field:fields)if(field.number==number) {
        if(result || field.type!=type)throw std::runtime_error("Ambiguous protobuf scalar");
        result=&field;
    }
    if(!result && required)throw std::runtime_error("Required protobuf field missing");
    return result;
}
inline void put_varint(std::string& out,uint64_t value) {
    while(value>127){out+=char((value&127)|128);value>>=7;}out+=char(value);
}
inline std::string integer(unsigned number,uint64_t value) {
    if(!number || number>0x1fffffff)throw std::runtime_error("Invalid protobuf field number");
    std::string out;put_varint(out,uint64_t(number)<<3);put_varint(out,value);return out;
}
inline std::string bytes(unsigned number,std::string_view value) {
    if(!number || number>0x1fffffff)throw std::runtime_error("Invalid protobuf field number");
    std::string out;put_varint(out,(uint64_t(number)<<3)|2);put_varint(out,value.size());out+=value;return out;
}
}
