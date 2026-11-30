#include "http.hpp"
#include "version.hpp"

#include <memory>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#elif !defined(NESPOLE_NO_LIBCURL)
#include <curl/curl.h>
#endif

namespace nespole::gui {
namespace {
#ifdef _WIN32
struct InternetCloser {
    void operator()(HINTERNET handle) const { WinHttpCloseHandle(handle); }
};
using Internet = std::unique_ptr<void, InternetCloser>;
#elif !defined(NESPOLE_NO_LIBCURL)
struct Buffer {
    std::string& body;
    std::size_t limit;
};

std::size_t append(char* data, std::size_t size, std::size_t count, void* output) {
    auto& buffer = *static_cast<Buffer*>(output);
    if (size && count > (buffer.limit-buffer.body.size())/size) return 0;
    try {
        buffer.body.append(data,size*count);
        return size*count;
    } catch (...) { return 0; }
}
#endif
}

HttpResponse https_get(const std::string& host, const std::string& path, std::size_t limit) {
    HttpResponse response;
#ifdef _WIN32
    const Internet session(WinHttpOpen(L"Nespole/" NESPOLE_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session || !WinHttpSetTimeouts(session.get(),5000,5000,6000,6000)) return {};
    const std::wstring server(host.begin(),host.end()), target(path.begin(),path.end());
    const Internet connection(WinHttpConnect(session.get(),server.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0));
    if (!connection) return {};
    const Internet request(WinHttpOpenRequest(connection.get(),L"GET",target.c_str(),
        nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE));
    if (!request || !WinHttpSendRequest(request.get(),WINHTTP_NO_ADDITIONAL_HEADERS,0,
        WINHTTP_NO_REQUEST_DATA,0,0,0) || !WinHttpReceiveResponse(request.get(),nullptr)) return {};
    DWORD status{}, size = sizeof status;
    if (!WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX)) return {};
    response.status = status;
    if (status != 200) return response;
    char buffer[4096];
    DWORD read{};
    do {
        if (!WinHttpReadData(request.get(),buffer,sizeof buffer,&read) || read > limit-response.body.size()) return {};
        response.body.append(buffer,read);
    } while (read);
#elif !defined(NESPOLE_NO_LIBCURL)
    static const auto initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (initialized != CURLE_OK) return {};
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> request(curl_easy_init(),&curl_easy_cleanup);
    if (!request) return {};
    const auto url = "https://"+host+path;
    Buffer buffer{response.body,limit};
    curl_easy_setopt(request.get(),CURLOPT_URL,url.c_str());
    curl_easy_setopt(request.get(),CURLOPT_USERAGENT,"Nespole/" NESPOLE_VERSION);
    curl_easy_setopt(request.get(),CURLOPT_FOLLOWLOCATION,1L);
    curl_easy_setopt(request.get(),CURLOPT_MAXREDIRS,5L);
    curl_easy_setopt(request.get(),CURLOPT_TIMEOUT_MS,6000L);
    curl_easy_setopt(request.get(),CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(request.get(),CURLOPT_WRITEFUNCTION,&append);
    curl_easy_setopt(request.get(),CURLOPT_WRITEDATA,&buffer);
    long status{};
    if (curl_easy_perform(request.get()) != CURLE_OK ||
        curl_easy_getinfo(request.get(),CURLINFO_RESPONSE_CODE,&status) != CURLE_OK) return {};
    response.status = static_cast<unsigned>(status);
#else
    (void)host; (void)path; (void)limit;
#endif
    return response;
}
}
