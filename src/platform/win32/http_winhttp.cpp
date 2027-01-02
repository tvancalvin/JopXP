// JopXP - WinHTTP implementation of the platform HTTP client.
#include "core/net.h"
#include <windows.h>
#include <winhttp.h>
#include <vector>

namespace {

struct Handle {
    HINTERNET value = nullptr;
    ~Handle() { if (value) WinHttpCloseHandle(value); }
};

std::wstring winErr(unsigned long code) {
    wchar_t* buf = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, (DWORD)code, 0, (LPWSTR)&buf, 0, nullptr);
    std::wstring msg;
    if (n && buf) { msg.assign(buf, n); while (!msg.empty() && (msg.back() == L'\r' || msg.back() == L'\n' || msg.back() == L' ')) msg.pop_back(); }
    if (buf) LocalFree(buf);
    if (msg.empty()) msg = L"network error";
    return msg + L" (Windows error " + std::to_wstring(code) + L")";
}

HttpResponse::ErrorKind classifyError(unsigned long code) {
    switch (code) {
        case ERROR_WINHTTP_NAME_NOT_RESOLVED: return HttpResponse::Resolve;
        case ERROR_WINHTTP_CANNOT_CONNECT: return HttpResponse::Connect;
        case ERROR_WINHTTP_TIMEOUT: return HttpResponse::Timeout;
        case ERROR_WINHTTP_LOGIN_FAILURE: return HttpResponse::Login;
        case ERROR_WINHTTP_SECURE_FAILURE: return HttpResponse::Tls;
        default: return HttpResponse::Other;
    }
}

} // namespace

bool httpRequest(const HttpRequest& req, HttpResponse& out) {
    out = HttpResponse();
    auto fail = [&out](unsigned long code) {
        out.errorKind = classifyError(code);
        out.error = winErr(code);
        return false;
    };

    Handle session;
    session.value = WinHttpOpen(L"JopXP/0.3.4-beta", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.value) return fail(GetLastError());
    WinHttpSetTimeouts(session.value, 15000, 15000, 20000, 30000);

    Handle connect;
    connect.value = WinHttpConnect(session.value, req.host.c_str(), (INTERNET_PORT)req.port, 0);
    if (!connect.value) return fail(GetLastError());

    Handle request;
    request.value = WinHttpOpenRequest(connect.value, req.method.c_str(), req.path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, req.secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.value) return fail(GetLastError());

    if (req.secure && req.allowSelfSigned) {
        DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                      SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
        WinHttpSetOption(request.value, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
    }
    if (req.serverUser && !req.serverUser->empty()) {
        WinHttpSetCredentials(request.value, WINHTTP_AUTH_TARGET_SERVER, WINHTTP_AUTH_SCHEME_BASIC,
                              req.serverUser->c_str(), req.serverPass ? req.serverPass->c_str() : L"", nullptr);
    }

    DWORD bodyLen = req.body ? (DWORD)req.body->size() : 0;
    LPVOID bodyPtr = (req.body && !req.body->empty()) ? (LPVOID)req.body->data() : nullptr;
    BOOL ok = WinHttpSendRequest(request.value, req.headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : req.headers.c_str(),
                                 req.headers.empty() ? 0 : (DWORD)-1L, bodyPtr, bodyLen, bodyLen, 0);
    if (ok) ok = WinHttpReceiveResponse(request.value, nullptr);

    DWORD status = 0;
    if (ok) {
        DWORD statusSize = sizeof(status);
        ok = WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    }
    const size_t kMaxResponse = 512u * 1024u * 1024u;
    std::string data;
    std::vector<char> chunk; // Reused between reads to avoid per-chunk allocations.
    while (ok) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.value, &avail)) { ok = FALSE; break; }
        if (avail == 0) break;
        // Read at most one byte past the cap so an oversized response is detected
        // before allocating the full reported chunk.
        size_t room = kMaxResponse + 1 - data.size();
        if ((size_t)avail > room) avail = (DWORD)room;
        if (avail == 0) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); ok = FALSE; break; }
        chunk.resize(avail);
        DWORD got = 0;
        if (!WinHttpReadData(request.value, chunk.data(), avail, &got)) { ok = FALSE; break; }
        if (got == 0) break;
        data.append(chunk.data(), got);
        if (data.size() > kMaxResponse) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); ok = FALSE; break; }
    }
    if (!ok) return fail(GetLastError());
    out.status = (int)status;
    out.body.swap(data);
    return true;
}
