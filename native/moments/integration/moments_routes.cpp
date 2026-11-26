#include "moments_routes.h"

#include "../src/native_sns_comments_http.h"
#include "../src/native_sns_emoji_material_http.h"
#include "../src/native_sns_image_publish_http.h"
#include "../src/native_sns_images_http.h"
#include "../src/native_sns_likes_http.h"
#include "../src/native_sns_probe_http.h"
#include "../src/native_sns_text_http.h"

#include <stdexcept>
#include <utility>

namespace moments_routes {

void Register(httplib::Server& server, Options options) {
    if (!options.authorized)
        throw std::invalid_argument("MOMENTS_AUTHORIZER_REQUIRED");
    if (options.journal_root.empty())
        throw std::invalid_argument("MOMENTS_JOURNAL_ROOT_REQUIRED");

    const auto root = std::filesystem::absolute(options.journal_root);
    const auto authorized = std::move(options.authorized);

    sns_probe_http::Register(server, authorized);
    sns_text_http::Register(server, authorized, root / "text");
    sns_comments_http::Register(server, authorized, root / "comments");
    sns_likes_http::Register(server, authorized, root / "likes");
    sns_images_http::Register(server, authorized, root / "image-upload");
    sns_emoji_material_http::Register(server, authorized);

    sns_image_publish_http::Backend publish;
    publish.accountVerified = options.account_verified;
    sns_image_publish_http::Register(server, authorized, root / "image-post",
        std::move(publish));
}

std::string CapabilitiesJson() {
    auto data = sns_comments_http::Capabilities();
    data["nativeMediaRevision"] = "open-source-moments-20261126";
    data["imageAudiences"] = nlohmann::json::array({"public"});
    data["imageUpload"] = sns_images_http::UploadReady();
    data["imageUploadRouteInstalled"] = true;
    data["emojiMaterialQueryInstalled"] = true;
    data["imagePublish"] =
        sns_candidate::images_candidate::ImagePostWriteEnabled();
    data["imageReceipt"] = sns_image_publish_http::ReceiptVerifierWired();
    data["imagePublishRouteInstalled"] = true;
    data["imageResultRouteInstalled"] = true;
    return data.dump();
}

}  // namespace moments_routes
