#pragma once
#include <filesystem>
#include <functional>
#include <string>

namespace httplib {
struct Request;
struct Response;
class Server;
}  // namespace httplib

namespace moments_routes {

using Authorizer =
    std::function<bool(const httplib::Request&, httplib::Response&)>;

struct Options {
    // State belongs outside the WeChat installation directory.
    std::filesystem::path journal_root;
    // Must reject missing/incorrect local bearer tokens.
    Authorizer authorized;
    // Re-read the live account binding for image publish/result requests.
    std::function<bool()> account_verified;
};

// Registers only Moments source-overlay routes. The caller remains responsible
// for the host Hook lifecycle, loopback binding, and authentication token.
void Register(httplib::Server& server, Options options);

// Returns the native capability object suitable for the host health endpoint.
// This reports compiled support, not successful real-world publishing.
std::string CapabilitiesJson();

}  // namespace moments_routes
