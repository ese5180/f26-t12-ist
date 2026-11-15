// HTTPS: WinRT (Windows 10 or later). Other platforms have none (they have
// no Bluetooth gateway either).
#include "upload.hpp"

#include <cctype>
#include <format>

#include "util.hpp"

namespace ist {

bool split_header(const std::string& auth, std::string& name, std::string& value) {
    auto c = auth.find(':');
    if (c == std::string::npos || c == 0) return false;
    name = trim(auth.substr(0, c));
    value = trim(auth.substr(c + 1));
    return !name.empty();
}

std::string url_encode(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
            out.push_back(static_cast<char>(c));
        else
            out += std::format("%{:02X}", c);
    }
    return out;
}

Uploader http_uploader(HttpFn http) {
    return [http](const MdsInfo& mds, const std::string& chunk) {
        UploadResult r;
        std::string name, value;
        if (!split_header(mds.auth, name, value)) {
            r.error = "the board reported no usable authorization header";
            return r;
        }
        HttpRequest req;
        req.method = "POST";
        req.url = mds.uri;
        req.headers = {{name, value}};
        req.body = chunk;
        auto resp = http(req);
        r.status = resp.status;
        r.ok = resp.ok();
        if (!r.ok) {
            if (!resp.error.empty()) {
                r.error = resp.error;
            } else {
                std::string body = trim(resp.body);
                if (body.size() > 200) body = body.substr(0, 200) + "...";
                r.error = std::format("HTTP {} {}", resp.status, body);
            }
        }
        return r;
    };
}

Uploader platform_uploader() {
    auto http = platform_http();
    return http ? http_uploader(http) : Uploader{};
}

}  // namespace ist

#if defined(_WIN32) && defined(IST_HAVE_WINRT)

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include <winrt/Windows.Web.Http.h>

#include <chrono>

namespace ist {

namespace {

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Storage::Streams;
using namespace winrt::Windows::Web::Http;

HttpResponse send(const HttpRequest& in) {
    HttpResponse r;
    try {
        init_apartment(apartment_type::multi_threaded);
    } catch (const hresult_error&) {
        // Already initialised on this thread: fine.
    }
    try {
        HttpClient client;
        HttpRequestMessage req(in.method == "POST" ? HttpMethod::Post() : HttpMethod::Get(), Uri(to_hstring(in.url)));
        for (auto& [k, v] : in.headers) req.Headers().TryAppendWithoutValidation(to_hstring(k), to_hstring(v));
        if (!in.body.empty()) {
            DataWriter w;
            w.WriteBytes(array_view<const uint8_t>(reinterpret_cast<const uint8_t*>(in.body.data()),
                                                   static_cast<uint32_t>(in.body.size())));
            HttpBufferContent content(w.DetachBuffer());
            content.Headers().ContentType(Headers::HttpMediaTypeHeaderValue(L"application/octet-stream"));
            req.Content(content);
        }
        auto op = client.SendRequestAsync(req);
        auto limit = std::chrono::milliseconds(static_cast<long long>(in.timeout * 1000));
        if (op.wait_for(limit) != AsyncStatus::Completed) {
            op.Cancel();
            r.error = std::format("no answer from {} within {:.0f} s", in.url, in.timeout);
            return r;
        }
        auto resp = op.GetResults();
        r.status = static_cast<int>(resp.StatusCode());
        auto read = resp.Content().ReadAsBufferAsync();
        if (read.wait_for(limit) != AsyncStatus::Completed) {
            read.Cancel();
            r.error = std::format("the answer from {} did not finish within {:.0f} s", in.url, in.timeout);
            r.status = 0;
            return r;
        }
        auto buf = read.GetResults();
        r.body.resize(buf.Length());
        if (!r.body.empty()) {
            auto rd = DataReader::FromBuffer(buf);
            rd.ReadBytes(array_view<uint8_t>(reinterpret_cast<uint8_t*>(r.body.data()),
                                             static_cast<uint32_t>(r.body.size())));
        }
    } catch (const hresult_error& e) {
        r.status = 0;
        r.error = std::format("{} (0x{:08x})", to_string(e.message()), static_cast<uint32_t>(e.code().value));
    }
    return r;
}

}  // namespace

HttpFn platform_http() { return send; }

}  // namespace ist

#else

namespace ist {
HttpFn platform_http() { return {}; }
}  // namespace ist

#endif
