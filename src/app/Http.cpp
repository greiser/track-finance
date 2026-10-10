#include "Http.h"

#include <windows.h>
#include <winhttp.h>

#include <string>
#include <vector>

namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string errorText(DWORD e) {
    switch (e) {
        case ERROR_WINHTTP_CANNOT_CONNECT: return "connection refused";
        case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "server name not found";
        case ERROR_WINHTTP_TIMEOUT: return "timed out";
        case ERROR_WINHTTP_CONNECTION_ERROR: return "connection reset";
        case ERROR_WINHTTP_SECURE_FAILURE: return "secure connection failed";
        case ERROR_WINHTTP_OPERATION_CANCELLED: return "cancelled";
        case ERROR_WINHTTP_INVALID_URL:
        case ERROR_WINHTTP_UNRECOGNIZED_SCHEME: return "invalid address";
        default: break;
    }
    wchar_t* buf = nullptr;
    HMODULE mod = GetModuleHandleW(L"winhttp.dll");
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_IGNORE_INSERTS,
                             mod, e, 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::string s = n && buf ? narrow(std::wstring(buf, n)) : "error " + std::to_string(e);
    if (buf) LocalFree(buf);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == '.' || s.back() == ' ')) s.pop_back();
    return s;
}

tf::HttpResult netFailure(DWORD e) {
    tf::HttpResult r;
    switch (e) {
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        case ERROR_WINHTTP_CONNECTION_ERROR:
            r.net = tf::HttpResult::Net::CannotConnect;
            break;
        case ERROR_WINHTTP_TIMEOUT: r.net = tf::HttpResult::Net::Timeout; break;
        case ERROR_WINHTTP_OPERATION_CANCELLED:
        case ERROR_INVALID_HANDLE: r.net = tf::HttpResult::Net::Cancelled; break;
        default: r.net = tf::HttpResult::Net::Failed; break;
    }
    r.netMessage = errorText(e);
    return r;
}

const wchar_t* kAgent = L"Mozilla/5.0 (Windows NT 10.0; Win64; x64) TrackFinance/1.0";

}  // namespace

HttpClient::HttpClient() {
    session_ = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session_)  // before Windows 8.1
        session_ = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session_) {
        WinHttpSetTimeouts(session_, 10000, 10000, 10000, 20000);
        DWORD decomp = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(session_, WINHTTP_OPTION_DECOMPRESSION, &decomp, sizeof decomp);
    }
}

HttpClient::~HttpClient() {
    std::lock_guard<std::mutex> g(mu_);
    if (session_) WinHttpCloseHandle(session_);
    session_ = nullptr;
}

void HttpClient::Abort() {
    std::lock_guard<std::mutex> g(mu_);
    aborted_ = true;
    if (request_) WinHttpCloseHandle(request_);
    request_ = nullptr;
}

tf::HttpResult HttpClient::Get(const std::string& url) {
    tf::HttpResult r;
    HINTERNET session;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (aborted_) {
            r.net = tf::HttpResult::Net::Cancelled;
            r.netMessage = "cancelled";
            return r;
        }
        session = session_;
    }
    if (!session) return netFailure(GetLastError());
    std::wstring wurl = widen(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof uc;
    std::vector<wchar_t> host(256), path(4096), extra(4096);
    uc.lpszHostName = host.data();
    uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path.data();
    uc.dwUrlPathLength = 4095;
    uc.lpszExtraInfo = extra.data();
    uc.dwExtraInfoLength = 4095;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) return netFailure(GetLastError());
    std::wstring object = std::wstring(path.data()) + extra.data();
    HINTERNET conn = WinHttpConnect(session, host.data(), uc.nPort, 0);
    if (!conn) return netFailure(GetLastError());
    DWORD flags = uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(conn, L"GET", object.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) {
        DWORD e = GetLastError();
        WinHttpCloseHandle(conn);
        return netFailure(e);
    }
    {
        std::lock_guard<std::mutex> g(mu_);
        if (aborted_) {
            WinHttpCloseHandle(req);
            WinHttpCloseHandle(conn);
            r.net = tf::HttpResult::Net::Cancelled;
            r.netMessage = "cancelled";
            return r;
        }
        request_ = req;
    }
    auto finish = [&](tf::HttpResult res) {
        {
            std::lock_guard<std::mutex> g(mu_);
            if (request_ == req) {
                WinHttpCloseHandle(req);
                request_ = nullptr;
            } else {
                res = tf::HttpResult();
                res.net = tf::HttpResult::Net::Cancelled;  // Abort() closed it
                res.netMessage = "cancelled";
            }
        }
        WinHttpCloseHandle(conn);
        return res;
    };
    const wchar_t* headers = L"Accept: application/json, text/plain, */*\r\nAccept-Language: en-US,en;q=0.9\r\n";
    if (!WinHttpSendRequest(req, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(req, nullptr))
        return finish(netFailure(GetLastError()));
    DWORD status = 0, size = sizeof status;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                        WINHTTP_NO_HEADER_INDEX);
    r.status = static_cast<int>(status);
    {
        wchar_t ra[64] = {};
        DWORD rs = sizeof ra;
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_RETRY_AFTER, WINHTTP_HEADER_NAME_BY_INDEX, ra, &rs, WINHTTP_NO_HEADER_INDEX))
            r.retryAfter = narrow(ra);
    }
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(req, &avail)) return finish(netFailure(GetLastError()));
        if (avail == 0) break;
        std::vector<char> buf(avail);
        DWORD got = 0;
        if (!WinHttpReadData(req, buf.data(), avail, &got)) return finish(netFailure(GetLastError()));
        r.body.append(buf.data(), got);
        if (r.body.size() > 16 * 1024 * 1024) break;  // nothing sane is this big
    }
    return finish(r);
}
