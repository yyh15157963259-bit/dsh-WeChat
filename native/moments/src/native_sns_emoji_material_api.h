#pragma once
#include "native_sns_comments_api.h"

namespace sns_candidate::comments_candidate {
// Call only inside the existing WeChat coroutine. The raw response is not a
// ready-to-send material reference and must not be logged (it may contain keys).
RawResponse ReadEmojiMaterialResponseOnWechatThread(HMODULE,
    const std::string& expectedAccount,const std::string& canonicalMd5);
}
