#include "pack.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace fl {

namespace {

// compressapi.h's functions, looked up: an older Windows has none of them
struct Cabinet {
    typedef BOOL(WINAPI *Create)(DWORD, void *, void **);
    typedef BOOL(WINAPI *Run)(void *, const void *, SIZE_T, void *, SIZE_T, SIZE_T *);
    typedef BOOL(WINAPI *Close)(void *);
    Create create = nullptr, create_un = nullptr;
    Run run = nullptr, run_un = nullptr;
    Close close = nullptr, close_un = nullptr;
    bool ok = false;

    Cabinet()
    {
        HMODULE m = LoadLibraryExA("cabinet.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return;
        *(void **)&create = (void *)GetProcAddress(m, "CreateCompressor");
        *(void **)&run = (void *)GetProcAddress(m, "Compress");
        *(void **)&close = (void *)GetProcAddress(m, "CloseCompressor");
        *(void **)&create_un = (void *)GetProcAddress(m, "CreateDecompressor");
        *(void **)&run_un = (void *)GetProcAddress(m, "Decompress");
        *(void **)&close_un = (void *)GetProcAddress(m, "CloseDecompressor");
        ok = create && run && close && create_un && run_un && close_un;
    }
};

const Cabinet &cabinet()
{
    static const Cabinet c;
    return c;
}

const DWORD kMszip = 2;          // COMPRESS_ALGORITHM_MSZIP

}  // namespace

bool pack_available() { return cabinet().ok; }

bool pack_bytes(const std::vector<u8> &data, std::vector<u8> &packed)
{
    packed.clear();
    const Cabinet &c = cabinet();
    void *h = nullptr;
    if (!c.ok || data.empty() || !c.create(kMszip, nullptr, &h)) return false;
    packed.resize(data.size() - data.size() / 10);      // (no room for more: then it is not worth it)
    SIZE_T n = 0;
    bool ok = !packed.empty() && c.run(h, data.data(), data.size(), packed.data(), packed.size(), &n) && n && n <= packed.size();
    c.close(h);
    packed.resize(ok ? (size_t)n : 0);
    return ok;
}

bool unpack_bytes(const std::vector<u8> &packed, size_t size, std::vector<u8> &data)
{
    data.clear();
    const Cabinet &c = cabinet();
    void *h = nullptr;
    if (!c.ok || packed.empty() || !size || !c.create_un(kMszip, nullptr, &h)) return false;
    data.resize(size);
    SIZE_T n = 0;
    bool ok = c.run_un(h, packed.data(), packed.size(), data.data(), data.size(), &n) && n == size;
    c.close_un(h);
    if (!ok) data.clear();
    return ok;
}

}  // namespace fl
