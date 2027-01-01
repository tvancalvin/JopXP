// JopXP - platform HTTP client interface used by the core sync engine.
#pragma once
#include <string>

struct HttpResponse {
    enum ErrorKind { NoError, Resolve, Connect, Timeout, Login, Tls, Other };
    int status = 0;
    std::string body;
    ErrorKind errorKind = NoError;
    std::wstring error;
};

struct HttpRequest {
    std::wstring method;
    std::wstring path;
    std::wstring host;
    int port = 80;
    bool secure = false;
    bool allowSelfSigned = false;
    std::wstring headers;
    const std::string* body = nullptr;
    const std::wstring* serverUser = nullptr;
    const std::wstring* serverPass = nullptr;
};

// Sends one HTTP request. Returns true when a response was received. On a
// transport failure returns false and fills out.errorKind and out.error.
bool httpRequest(const HttpRequest& req, HttpResponse& out);
