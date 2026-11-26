#pragma once
#include "sns_wire.h"
#include <cstdint>
#include <string>
#include <string_view>

// Wire mapping derived from 4.1.10.27's stock comment task, not a live sender.
// 2d3dbb0 passes type=2 at 2d3df11; task vtable 8b5c3f8 slot8=4ea0810
// copies exact text to SnsAction field8. 4ea08c0 builds group/current/ref.
namespace sns_comment_request_wire {
enum class ContentKind { Text, Emoji };
struct EmojiSpec {std::string md5;uint32_t width=0,height=0;};
struct Spec {
    std::string ownWxid,postOwner,targetWxid,targetNickname,text,requestId;
    uint64_t postId=0,parentCommentId64=0;
    uint32_t parentCommentIdLegacy=0,parentType=0,parentSource=0,parentTime=0;
    bool topLevel=false;
    // Explicit opt-in. An empty text body never silently means an emoji.
    ContentKind contentKind=ContentKind::Text;
    std::vector<EmojiSpec> emojis;
};
inline bool md5(std::string_view value) {
    return value.size()==32&&value.find_first_not_of("0123456789abcdef")==std::string_view::npos;
}
inline std::string MakeEmojiInfoWire(const EmojiSpec& e) {
    if(!md5(e.md5)||!e.width||!e.height)throw std::runtime_error("Native emoji spec invalid");
    // 4ea2e90: metadata+10 -> field1, rich item+10/+14 -> field3/4.
    return sns_wire::bytes(1,e.md5)+sns_wire::integer(3,e.width)+sns_wire::integer(4,e.height);
}
inline bool identifier(std::string_view value) {
    if(value.empty()||value.size()>128)return false;
    for(unsigned char c:value)if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||
        (c>='0'&&c<='9')||c=='_'||c=='-'||c=='@'||c=='.'))return false;
    return true;
}
inline std::string int32(unsigned number,uint32_t bits) {
    // SnsAction.field9 uses WriteInt32 (14faca0), including sign extension.
    return sns_wire::integer(number,uint64_t(int64_t(int32_t(bits))));
}
inline std::string MakeCommentRequestWire(const Spec& s) {
    if(!identifier(s.ownWxid)||!identifier(s.postOwner)||!identifier(s.targetWxid)||
        !s.postId||(!s.topLevel&&!s.parentCommentId64&&!s.parentCommentIdLegacy))
        throw std::runtime_error("Native comment binding fields required");
    if(s.requestId.size()!=32||s.requestId.find_first_not_of("0123456789abcdef")!=std::string::npos)
        throw std::runtime_error("Native comment requestId invalid");
    if(s.contentKind==ContentKind::Text&&(!s.emojis.empty()||s.text.empty()))
        throw std::runtime_error("Native text reply requires text without emoji");
    if(s.contentKind==ContentKind::Emoji&&(!s.text.empty()||s.emojis.empty()||s.emojis.size()>8))
        throw std::runtime_error("Native emoji reply requires explicit emoji-only spec");
    if(s.contentKind!=ContentKind::Text&&s.contentKind!=ContentKind::Emoji)
        throw std::runtime_error("Native comment content kind invalid");
    if(s.text.size()>800||s.text.find('\0')!=std::string::npos||
        s.targetNickname.find('\0')!=std::string::npos||s.targetNickname.size()>512||(!s.topLevel&&s.parentType!=2))
        throw std::runtime_error("Native text reply target or text invalid");
    if(s.topLevel&&(s.ownWxid!=s.postOwner||s.targetWxid!=s.ownWxid||s.parentCommentId64||
        s.parentCommentIdLegacy||s.parentType||s.parentSource||s.parentTime||!s.targetNickname.empty()))
        throw std::runtime_error("Native own-post top-level comment binding invalid");
    using sns_wire::bytes;using sns_wire::integer;
    // current.field2/4 identify the POST AUTHOR, not the parent author. The
    // distinct reply recipient is ref.field1 plus both parent IDs below.
    // Stock task copies post kernel+190 into task+08 (4e9fff3..4ea0066).
    std::string current=bytes(1,s.ownWxid)+bytes(2,s.postOwner)+bytes(4,s.postOwner)+
        integer(5,2)+integer(6,0)+integer(7,s.parentTime)+bytes(8,s.text);
    if(!s.topLevel)current+=int32(9,s.parentCommentIdLegacy)+integer(12,s.parentCommentId64);
    // Request SnsAction.field17 is repeated SnsEmojiInfo. This is distinct
    // from response SnsCommentInfo.field15, despite carrying the same type.
    for(const auto& emoji:s.emojis)current+=bytes(17,MakeEmojiInfoWire(emoji));
    // Stock emoji task 4ea3479..4ea3492 explicitly writes vector size to
    // action+6c; serializer 4dd3901..4dd390c emits it as uint32 field18.
    if(s.contentKind==ContentKind::Emoji)current+=integer(18,s.emojis.size());
    // 4ea101b..4ea1042 calls 3eba610: nonempty emoji vector => 1,
    // image vector => 2, plain text => 0. Serializer 4dd393e..4dd394c
    // maps action+8c to field23. Emoji-only content must not claim text.
    current+=integer(23,s.contentKind==ContentKind::Emoji?1:0);
    // Stock parent mapping (4ea1092..4ea13db): parent kernel+00/+08 ->
    // current.field9/12; parent+10/+30 -> ref.field1/3; parent+74/+70 ->
    // ref.field5/6; parent+78 -> current.field7.
    std::string ref=bytes(1,s.targetWxid)+bytes(3,s.targetNickname)+
        integer(5,s.parentType)+integer(6,s.parentSource);
    // Stock 4ea1082..108c skips all parent IDs and Group.field4 when task+90
    // has no parent. A root comment is not a reply to a fabricated ID zero.
    std::string group=integer(1,s.postId)+bytes(3,current);
    if(!s.topLevel)group+=bytes(4,ref);
    // Request.field1 BaseRequest is injected by the native Cgi framework.
    // Request.field2 is SnsActionGroup; field3 is the client request ID.
    return bytes(2,group)+bytes(3,s.requestId);
}
}
