#pragma once
#include "sns_comment_snapshot.h"
namespace sns_like_snapshot {
using json=nlohmann::json;
inline json Decode(const std::string& raw,const std::string& account,const std::string& post){
    using sns_comment_snapshot::text;using sns_comment_snapshot::number;
    const auto envelope=sns_wire::parse(raw);
    if(number(sns_wire::parse(text(envelope,1,true)),1,true)!=0)
        throw std::runtime_error("NATIVE_LIKE_SERVER_RESPONSE_ERROR");
    const auto object=sns_wire::parse(text(envelope,2,true));
    const auto owner=text(object,2,true);
    if(std::to_string(number(object,1,true))!=post||owner.empty()||account.empty())
        throw std::runtime_error("NATIVE_LIKE_POST_ACCOUNT_INVALID");
    // Serializer4db3542 field7 is a count. Own flag is field6 (+2c),
    // converted by3e31f3c to+c2, named like_flag by3e3d5d0.
    const auto flag=number(object,6,true);
    if(flag>UINT32_MAX)throw std::runtime_error("NATIVE_LIKE_FLAG_INVALID");
    bool ownInList=false;size_t rows=0;
    for(const auto& f:object)if(f.number==9){
        if(f.type!=2||++rows>4096)throw std::runtime_error("NATIVE_LIKE_LIST_INVALID");
        const auto like=sns_wire::parse(f.bytes);
        if(text(like,1,true)==account)ownInList=true;
    }
    if(!flag&&ownInList)throw std::runtime_error("NATIVE_LIKE_FLAG_LIST_CONFLICT");
    return {{"account",account},{"postId",post},{"postOwner",owner},{"liked",flag!=0},
        {"nativeOwnLikeFlag",flag},{"ownInReturnedList",ownInList},{"returnedLikeRows",rows},
        {"source","native_network"},{"likedStateVerified",true},{"likeListComplete",false}};
}
}
