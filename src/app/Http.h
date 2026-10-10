// Blocking HTTP GET over WinHTTP, for worker threads (online price quotes).
//
// Why not wxWebRequest: it lives in wxWidgets' net library (wxbase331u_net_vc_x64_custom.dll),
// which the app does not ship; WinHTTP is the backend wxWebRequest itself uses on Windows and is
// part of the OS (winhttp.dll), so the app still ships as the exe plus the DLLs in build\.
//
// One HttpClient per update run: requests can be aborted from another thread (Abort()), which
// makes a pending call return Net::Cancelled at once. Timeouts: 10 s to resolve / connect /
// send, 20 s to receive. Redirects are followed; gzip / deflate answers are decompressed.
#pragma once
#include <mutex>
#include <string>

#include "Quotes.h"

class HttpClient {
public:
    HttpClient();
    ~HttpClient();
    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;
    tf::HttpResult Get(const std::string& url);
    // Thread-safe: closes the session, so the pending request and every later one fail fast.
    void Abort();

private:
    std::mutex mu_;
    void* session_ = nullptr;   // HINTERNET
    void* request_ = nullptr;   // the request in flight (HINTERNET), for Abort
    bool aborted_ = false;
};
