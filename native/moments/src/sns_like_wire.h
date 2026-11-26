#pragma once
#include "sns_comment_request_wire.h"
namespace sns_like_wire {
struct Spec {std::string account,owner,requestId;uint64_t postId=0;};
inline std::string Request(const Spec& s){
    using namespace sns_comment_request_wire;
    if(!identifier(s.account)||!identifier(s.owner)||!s.postId||s.requestId.size()!=32||
       s.requestId.find_first_not_of("0123456789abcdef")!=std::string::npos)
        throw std::runtime_error("NATIVE_LIKE_BINDING_INVALID");
    using sns_wire::bytes;using sns_wire::integer;
    // Stock 2d3c396 -> 4e9fe60(type1) -> 4ea08c0, no parent or media.
    auto action=bytes(1,s.account)+bytes(2,s.owner)+bytes(4,s.owner)+
        integer(5,1)+integer(6,0)+integer(7,0)+bytes(8,"")+integer(23,0);
    return bytes(2,integer(1,s.postId)+bytes(3,action))+bytes(3,s.requestId);
}
}
