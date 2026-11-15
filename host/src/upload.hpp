// Uploading Memfault chunks: what a Bluetooth gateway (the nRF Connect
// Device Manager app, or this program) does with the data it collects over
// the Memfault diagnostic service. Each chunk is one HTTPS POST to the URI
// the board reports, with the header it reports (its project key).
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "link.hpp"

namespace ist {

// ---- HTTPS ----

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;          // sent as application/octet-stream when not empty
    double timeout = 30.0;     // seconds
};

struct HttpResponse {
    int status = 0;     // 0: no answer (error says why)
    std::string body;   // raw bytes
    std::string error;
    bool ok() const { return status >= 200 && status < 300; }
};

using HttpFn = std::function<HttpResponse(const HttpRequest&)>;

// HTTPS through the platform (WinRT on Windows), or empty where there is none.
HttpFn platform_http();

// Percent-encoding for a query parameter.
std::string url_encode(const std::string& s);

// ---- Memfault chunks ----

struct UploadResult {
    bool ok = false;
    int status = 0;     // HTTP status, 0 when there was no answer
    std::string error;  // why it failed
};

// POST one chunk (without the MDS chunk-number byte).
using Uploader = std::function<UploadResult(const MdsInfo& mds, const std::string& chunk)>;

// Through platform_http(), or empty where there is none.
Uploader platform_uploader();
// Through the given HTTPS function.
Uploader http_uploader(HttpFn http);

// The header MDS gives, "Name:value", split; false if it has no ':'.
bool split_header(const std::string& auth, std::string& name, std::string& value);

}  // namespace ist
