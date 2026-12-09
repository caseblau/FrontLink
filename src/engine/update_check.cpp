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
#include <vector>

namespace fl {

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

std::string unsupported_title(const std::string &title, const std::string &notice, bool restore)
{
    static const char kMark[] = " - FrontLink is off: ";
    std::string base = title.substr(0, title.find(kMark));
    if (restore) return base;
    return base + kMark + "this game build is not supported yet" + (notice.empty() ? "" : " (" + notice + ")");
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
