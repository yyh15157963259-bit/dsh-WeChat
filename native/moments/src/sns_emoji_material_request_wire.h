#pragma once
#include "sns_wire.h"

// This request asks the native server for one digest. A valid digest is only a
// request key: it does not prove the server knows it or grants a material URL.
namespace sns_emoji_material_request_wire {
inline std::string MakeRequestWire(const std::string& md5) {
    if(md5.size()!=32)throw std::runtime_error("One canonical MD5 digest required");
    for(const unsigned char c:md5)
        if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))
            throw std::runtime_error("One lowercase hexadecimal MD5 digest required");
    // Stock 64a2e20: both zero and one are explicitly present, followed by one
    // repeated-string field 3. No marker, arbitrary URL, or secondary digest.
    return sns_wire::integer(1,0)+sns_wire::integer(2,1)+sns_wire::bytes(3,md5);
}
}
