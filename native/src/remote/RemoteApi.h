#pragma once
// Phone remote control HTTP router: embedded web/fonts/icons/tokens routes, DNS-rebinding host guard,
// dynamic /theme.css generation, throttled /api/pair, bearer authentication, /api/events SSE, and async API calls.
#include "remote/RemoteAuth.h"
#include "remote/RemoteHttp.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace ot::remote {

using Reply = std::function<void(Response)>;

struct ApiCall {
    std::string name;        // "cmd", "search", "album", "playlist", "artist", "library", "cover", "audio"
    Device device;
    nlohmann::json body;
    std::string arg;
    std::string range;
};

struct Outcome {
    enum class Kind { Respond, Async, Stream };
    Kind kind = Kind::Respond;
    Response response;
    Device device;
};

class Router {
public:
    struct Config {
        std::function<std::string_view(std::wstring_view name)> asset;
        std::function<std::string()> strings;   // /api/i18n JSON
        std::function<std::string()> state;     // /api/state JSON
    };

    Router(DeviceStore& store, Config config, Throttle::Config throttle = {});

    std::function<void(ApiCall, Reply)> onCall;
    std::function<void(const Device&)> onPaired;
    std::function<void(const Device&)> onUnpaired;

    Outcome handle(const Request& req, const std::string& peer, int64_t nowMs, int64_t nowUnix, Reply reply);
    DeviceStore& store() { return _store; }

private:
    Outcome serveStatic(const Request& req);
    Response file(const Request& req, std::wstring_view resource, const char* type, bool longCache,
                  bool brandHtmlJs = false);
    Response cached(const Request& req, const std::string& key, std::string body, const char* type, bool longCache);
    const std::string& themeCss();

    DeviceStore& _store;
    Config _cfg;
    Throttle _throttle;
    std::string _themeCss;
    std::unordered_map<std::string, std::string> _etags;
};

std::string themeCss(std::string_view darkTokensJson, std::string_view lightTokensJson);
bool allowedHost(std::string_view host);

} // namespace ot::remote
