#pragma once
// Phone remote control HTTP/1.1 layer: bounded request parsing, security response framing, SSE formatting,
// percent decoding, query string lookup, and bearer extraction. Pure functions, no sockets.
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ot::remote {

struct Header {
    std::string name;
    std::string value;
};

struct Request {
    std::string method;
    std::string target;
    std::string path;
    std::string query;
    int versionMinor = 1;
    std::vector<Header> headers;
    std::string body;

    const std::string* header(std::string_view lowerName) const;
    std::string headerValue(std::string_view lowerName) const;
    bool keepAlive() const;
    std::string param(std::string_view name) const;
};

struct Limits {
    std::size_t maxHeaderBytes = 8 * 1024;
    std::size_t maxHeaders = 48;
    std::size_t maxTargetBytes = 2048;
    std::size_t maxBodyBytes = 16 * 1024;
};

enum class ParseStatus { Incomplete, Done, Error };

struct ParseResult {
    ParseStatus status = ParseStatus::Incomplete;
    std::size_t consumed = 0;
    int error = 0;
};

ParseResult parseRequest(std::string_view data, Request& out, const Limits& limits = {});

struct Response {
    int status = 200;
    std::string contentType;
    std::string body;
    std::vector<Header> headers;

    static Response json(int status, std::string body);
    static Response text(int status, std::string_view text);
    static Response error(int status);
};

const char* reasonPhrase(int status);
std::string serialize(const Response& r, bool keepAlive, bool headOnly = false);

std::string sseHead();
std::string sseEvent(std::string_view event, std::string_view data);
std::string sseComment(std::string_view text);

bool percentDecode(std::string_view s, bool plusIsSpace, std::string& out);
std::string queryParam(std::string_view query, std::string_view name);
std::string bearerToken(std::string_view authorization);

} // namespace ot::remote
