#include "update_check.h"
#include "../core/log.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <tuple>
#include <vector>

namespace fl {

struct ReportUpload::Shared {
    std::mutex m;
    std::string status;
    std::atomic<bool> busy{ false };
};

static std::string post_zip(const std::string &url, const std::string &version, const std::vector<unsigned char> &zip)
{
    std::wstring wurl(url.begin(), url.end());
    URL_COMPONENTS u = {};
    u.dwStructSize = sizeof u;
    wchar_t host[256] = {}, path[1024] = {};
    u.lpszHostName = host;
    u.dwHostNameLength = 255;
    u.lpszUrlPath = path;
    u.dwUrlPathLength = 1023;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return "failed: the upload address is not an https address";
    HINTERNET s = WinHttpOpen(L"FrontLink", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(L"FrontLink", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return "failed: no internet access";
    WinHttpSetTimeouts(s, 10000, 10000, 60000, 60000);
    std::string result = "failed: no answer from the report server";
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"POST", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    std::wstring headers = L"Content-Type: application/zip\r\nX-FrontLink-Version: " + std::wstring(version.begin(), version.end()) + L"\r\n";
    if (r && WinHttpSendRequest(r, headers.c_str(), (DWORD)-1L, (LPVOID)zip.data(), (DWORD)zip.size(), (DWORD)zip.size(), 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
        std::string body;
        char buf[512];
        DWORD got = 0;
        while (WinHttpReadData(r, buf, sizeof buf, &got) && got > 0 && body.size() < 4096) body.append(buf, got);
        std::string id;
        for (char ch : body) if (isalnum((unsigned char)ch) || ch == '-' || ch == '_') id += ch;
        if (id.size() > 40) id.resize(40);
        result = status >= 200 && status < 300 ? "sent" + (id.empty() ? std::string() : " (" + id + ")")
                                               : "failed: the report server answered " + std::to_string(status);
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return result;
}

void ReportUpload::start(const std::string &url, const std::string &version, std::vector<unsigned char> zip)
{
    if (!shared_) shared_ = std::make_shared<Shared>();
    if (shared_->busy) return;
    shared_->busy = true;
    {
        std::lock_guard<std::mutex> g(shared_->m);
        shared_->status.clear();
    }
    auto *job = new std::tuple<std::shared_ptr<Shared>, std::string, std::string, std::vector<unsigned char>>(shared_, url, version, std::move(zip));
    HANDLE t = CreateThread(nullptr, 0, [](LPVOID p) -> DWORD {
        auto *job = (std::tuple<std::shared_ptr<Shared>, std::string, std::string, std::vector<unsigned char>> *)p;
        std::string r = post_zip(std::get<1>(*job), std::get<2>(*job), std::get<3>(*job));
        FL_INFO("report: upload %s", r.c_str());
        {
            std::lock_guard<std::mutex> g(std::get<0>(*job)->m);
            std::get<0>(*job)->status = r;
        }
        std::get<0>(*job)->busy = false;
        delete job;
        return 0;
    }, job, 0, nullptr);
    if (t) CloseHandle(t);
    else {
        delete job;
        shared_->busy = false;
    }
}

std::string ReportUpload::status() const
{
    if (!shared_) return "";
    std::lock_guard<std::mutex> g(shared_->m);
    return shared_->status;
}

bool ReportUpload::busy() const { return shared_ && shared_->busy; }

static std::vector<int> version_numbers(std::string v)
{
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V')) v.erase(0, 1);
    size_t dash = v.find('-');
    if (dash != std::string::npos) v.resize(dash);
    std::vector<int> out;
    const char *p = v.c_str();
    while (*p) {
        out.push_back(atoi(p));
        while (*p && *p != '.') p++;
        if (*p == '.') p++;
    }
    return out;
}

int compare_versions(const std::string &a, const std::string &b)
{
    std::vector<int> x = version_numbers(a), y = version_numbers(b);
    for (size_t i = 0; i < (std::max)(x.size(), y.size()); i++) {
        int p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

std::string release_tag(const std::string &json)
{
    size_t k = json.find("\"tag_name\"");
    if (k == std::string::npos) return "";
    size_t q1 = json.find('"', json.find(':', k) + 1);
    if (q1 == std::string::npos) return "";
    size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos || q2 - q1 > 40) return "";
    std::string tag = json.substr(q1 + 1, q2 - q1 - 1);
    for (char c : tag)
        if (!isalnum((unsigned char)c) && c != '.' && c != '-' && c != '_') return "";
    return tag;
}

bool cached_tag(const std::string &text, time_t now, std::string &tag, double max_age)
{
    char t[48] = {};
    long long when = 0;
    if (sscanf_s(text.c_str(), "%lld %47s", &when, t, (unsigned)sizeof t) < 1) return false;
    if (when <= 0 || difftime(now, (time_t)when) < 0 || difftime(now, (time_t)when) > max_age) return false;
    tag = t;
    return true;
}

std::string unsupported_title(const std::string &title, const std::string &notice, bool restore, const std::string &why)
{
    static const char kMark[] = " - FrontLink is off: ";
    std::string base = title.substr(0, title.find(kMark));
    if (restore) return base;
    return base + kMark + why + (notice.empty() ? "" : " (" + notice + ")");
}

struct UpdateCheck::Shared {
    std::mutex m;
    std::string tag;
};

static std::string fetch(const std::wstring &path)
{
    std::string body;
    HINTERNET s = WinHttpOpen(L"FrontLink", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(L"FrontLink", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return body;
    WinHttpSetTimeouts(s, 5000, 5000, 5000, 5000);
    HINTERNET c = WinHttpConnect(s, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            char buf[4096];
            DWORD got = 0;
            while (WinHttpReadData(r, buf, sizeof buf, &got) && got > 0 && body.size() < (256u << 10)) body.append(buf, got);
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return body;
}

void UpdateCheck::start(const std::string &root, const std::string &repo, const std::string &version)
{
    version_ = version;
    shared_ = std::make_shared<Shared>();
    if (repo.empty() || repo.find("OWNER") != std::string::npos || repo.find('/') == std::string::npos) return;
    std::string cache = root + "\\users\\frontlink_update.txt";
    {
        char text[128] = {};
        FILE *f = fopen(cache.c_str(), "rb");
        if (f) { fread(text, 1, sizeof text - 1, f); fclose(f); }
        std::string tag;
        if (cached_tag(text, time(nullptr), tag)) {
            shared_->tag = tag;
            return;
        }
    }
    // The thread holds a reference to this module, so the game unloading FrontLink while GitHub is slow to answer
    // cannot pull the code from under it; it lets go of it with FreeLibraryAndExitThread.
    struct Job { std::shared_ptr<Shared> sh; std::wstring path; std::string cache; HMODULE self; };
    Job *job = new Job{ shared_, L"/repos/" + std::wstring(repo.begin(), repo.end()) + L"/releases/latest", cache, nullptr };
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCSTR)&compare_versions, &job->self)) { delete job; return; }
    auto run = [](void *arg) -> DWORD {
        Job *j = (Job *)arg;
        std::string tag = release_tag(fetch(j->path));
        if (!tag.empty()) {                   // (empty: offline, no release yet, GitHub's limit - asked again next time)
            {
                std::lock_guard<std::mutex> lock(j->sh->m);
                j->sh->tag = tag;
            }
            FILE *f = fopen(j->cache.c_str(), "wb");
            if (f) { fprintf(f, "%lld %s\n", (long long)time(nullptr), tag.c_str()); fclose(f); }
        }
        HMODULE self = j->self;
        delete j;
        FreeLibraryAndExitThread(self, 0);
    };
    HANDLE h = CreateThread(nullptr, 0, run, job, 0, nullptr);
    if (h) CloseHandle(h);
    else { FreeLibrary(job->self); delete job; }
}

std::string UpdateCheck::notice() const
{
    if (!shared_) return "";
    std::string tag;
    {
        std::lock_guard<std::mutex> lock(shared_->m);
        tag = shared_->tag;
    }
    if (tag.empty() || compare_versions(tag, version_) <= 0) return "";
    std::string v = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
    return "FrontLink " + v + " is out (this is " + version_ + ") - run FrontLinkSetup.exe to update.";
}

}  // namespace fl
