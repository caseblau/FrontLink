#include "overlay_d3d.h"
#include "game_font.h"
#include "../core/log.h"
#include "../engine/gamedb.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

namespace fl {

namespace {

bool readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!p || !VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return (const u8 *)p + n <= (const u8 *)mbi.BaseAddress + mbi.RegionSize;
}

bool in_module(const void *p, HMODULE m)
{
    HMODULE h = nullptr;
    return m && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   (LPCSTR)p, &h) && h == m;
}

// a COM object whose first three methods are in `module` (d3d9.dll, dxgi.dll)
bool com_object_of(void *p, HMODULE module)
{
    if (!readable(p, 8)) return false;
    void **vt = *(void ***)p;
    return readable(vt, 24) && in_module(vt[0], module) && in_module(vt[1], module) && in_module(vt[2], module);
}

template <class T> void com_release(T *&p)
{
    if (p) p->Release();
    p = nullptr;
}

const GUID kIID_Device9 = { 0xd0223b96, 0xbf7a, 0x43fd, { 0x92, 0xbd, 0xa4, 0x3b, 0x0d, 0x82, 0xb9, 0xeb } };
const GUID kIID_Resource9 = { 0x05eec05d, 0x8f7d, 0x4362, { 0xb9, 0x99, 0xd1, 0xba, 0xf3, 0x57, 0xc7, 0x04 } };
const GUID kIID_SwapChain9 = { 0x794950f2, 0xadfc, 0x458a, { 0x90, 0x5e, 0x10, 0xa1, 0x0b, 0x0b, 0x50, 0x3b } };

const char kHlsl[] =
    "struct VI { float2 pos : POSITION; float2 uv : TEXCOORD0; float4 color : COLOR0; };\n"
    "struct PI { float4 pos : SV_Position; float2 uv : TEXCOORD0; float4 color : COLOR0; };\n"
    "Texture2D tex : register(t0); SamplerState smp : register(s0);\n"
    "PI vs(VI i) { PI o; o.pos = float4(i.pos, 0, 1); o.uv = i.uv; o.color = i.color; return o; }\n"
    "float4 ps(PI i) : SV_Target { return float4(i.color.rgb, i.color.a * tex.Sample(smp, i.uv).a); }\n";

typedef HRESULT(WINAPI *CompileFn)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO *, ID3DInclude *, LPCSTR, LPCSTR,
                                   UINT, UINT, ID3DBlob **, ID3DBlob **);

struct Vtx11 { float x, y, u, v; u32 rgba; };
struct Vtx9 { float x, y, z, rhw; u32 argb; float u, v; };
const DWORD kFvf9 = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

}  // namespace

struct Overlay::Impl {
    enum Api { None, D11, D9 } api = None;
    struct Quad { float x, y, w, h; u32 argb; void *tex; float u0 = 0, v0 = 0, u1 = 1, v1 = 1; };
    struct Text { void *tex = nullptr; int w = 0, h = 0; u64 used = 0; };
    std::vector<Quad> quads;
    std::unordered_map<std::string, Text> texts;
    u64 frame = 0;
    int failures = 0;
    bool broken = false, logged = false;
    float W = 0, H = 0;

    // the game's typewriter font: read once (state 1 read, -1 not there), a texture per device
    std::string root;
    GameFont typer;
    int font_state = 0;
    void *typer_tex = nullptr;

    // GDI
    HDC dc = nullptr;
    std::unordered_map<int, HFONT> fonts;

    // D3D11
    void *sc_raw = nullptr;
    size_t sc_offset = 0;
    IDXGISwapChain *sc = nullptr;
    ID3D11Device *dev = nullptr;
    ID3D11DeviceContext *ctx = nullptr;
    ID3D11Texture2D *bb = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps = nullptr;
    ID3D11InputLayout *layout = nullptr;
    ID3D11BlendState *blend = nullptr;
    ID3D11RasterizerState *raster = nullptr;
    ID3D11DepthStencilState *depth = nullptr;
    ID3D11SamplerState *sampler = nullptr;
    ID3D11Buffer *vb = nullptr;
    UINT vb_cap = 0;
    ID3D11ShaderResourceView *white = nullptr;
    bool pipeline_failed = false;

    // D3D9
    size_t d9_offset = 0;
    void *d9_anchor = nullptr;
    IDirect3DDevice9 *d9 = nullptr;

    ~Impl()
    {
        release_all();
        for (auto &f : fonts) DeleteObject(f.second);
        if (dc) DeleteDC(dc);
    }

    // ------------------------------------------------------------ GDI text
    HFONT font(int px, bool bold)
    {
        int key = px * 2 + (bold ? 1 : 0);
        auto it = fonts.find(key);
        if (it != fonts.end()) return it->second;
        HFONT f = CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                              CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        fonts[key] = f;
        return f;
    }

    // text is UTF-8 (names, chat in any alphabet): drawn with the wide calls
    static std::wstring wide(const std::string &s)
    {
        std::wstring w;
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        if (n <= 0) {                                            // not UTF-8: the old way, byte by byte
            for (unsigned char c : s) w += (wchar_t)c;
            return w;
        }
        w.resize((size_t)n);
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
        return w;
    }

    SIZE measure(int px, bool bold, const std::string &s)
    {
        if (!dc) dc = CreateCompatibleDC(nullptr);
        SIZE sz = {};
        SelectObject(dc, font(px, bold));
        std::wstring w = wide(s);
        GetTextExtentPoint32W(dc, w.c_str(), (int)w.size(), &sz);
        return sz;
    }

    // white text, alpha from the glyphs' coverage
    bool rasterise(int px, bool bold, const std::string &s, int &w, int &h, std::vector<u32> &out)
    {
        SIZE sz = measure(px, bold, s);
        w = (std::min)((int)sz.cx + 4, 4096);
        h = (int)sz.cy + 2;
        if (w <= 4 || h <= 2) return false;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) return false;
        HGDIOBJ old = SelectObject(dc, bmp);
        memset(bits, 0, (size_t)w * h * 4);
        SelectObject(dc, font(px, bold));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        std::wstring ws = wide(s);
        TextOutW(dc, 2, 1, ws.c_str(), (int)ws.size());
        GdiFlush();
        out.resize((size_t)w * h);
        const u8 *p = (const u8 *)bits;
        for (size_t i = 0; i < out.size(); i++) {
            u32 a = (std::max)((std::max)(p[i * 4], p[i * 4 + 1]), p[i * 4 + 2]);
            out[i] = a << 24 | 0xffffff;
        }
        SelectObject(dc, old);
        DeleteObject(bmp);
        return true;
    }

    void *make_texture(int w, int h, const u32 *px)
    {
        if (api == D11) {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = w;
            td.Height = h;
            td.MipLevels = td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA sd = { px, (UINT)w * 4, 0 };
            ID3D11Texture2D *t = nullptr;
            ID3D11ShaderResourceView *srv = nullptr;
            if (FAILED(dev->CreateTexture2D(&td, &sd, &t))) return nullptr;
            dev->CreateShaderResourceView(t, nullptr, &srv);
            t->Release();
            return srv;
        }
        if (api == D9) {
            IDirect3DTexture9 *t = nullptr;
            if (FAILED(d9->CreateTexture(w, h, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, nullptr))) return nullptr;
            D3DLOCKED_RECT lr;
            if (SUCCEEDED(t->LockRect(0, &lr, nullptr, 0))) {
                for (int y = 0; y < h; y++) memcpy((u8 *)lr.pBits + y * lr.Pitch, px + y * w, (size_t)w * 4);
                t->UnlockRect(0);
            }
            return t;
        }
        return nullptr;
    }

    static void free_texture(Api a, void *t)
    {
        if (!t) return;
        if (a == D11) ((ID3D11ShaderResourceView *)t)->Release();
        else if (a == D9) ((IDirect3DTexture9 *)t)->Release();
    }

    void drop_texts()
    {
        for (auto &t : texts) free_texture(api, t.second.tex);
        texts.clear();
        free_texture(api, typer_tex);
        typer_tex = nullptr;
    }

    void *typer_texture()
    {
        if (font_state == 0) {
            std::string why = "the game's folder is not known";
            font_state = !root.empty() && load_game_font(root, typer, &why) ? 1 : -1;
            if (font_state > 0) FL_INFO("overlay: the game's typewriter font (%dx%d) for the menu entry", typer.w, typer.h);
            else FL_WARN("overlay: the game's typewriter font: %s - the menu entry is in the UI font", why.c_str());
        }
        if (font_state < 0) return nullptr;
        if (!typer_tex) typer_tex = make_texture(typer.w, typer.h, typer.pixels.data());
        return typer_tex;
    }

    Text *text_texture(int px, bool bold, const std::string &s)
    {
        std::string key = std::to_string(px) + (bold ? "b" : "n") + s;
        auto it = texts.find(key);
        if (it != texts.end()) { it->second.used = frame; return &it->second; }
        if (texts.size() >= 128) {              // the least recently drawn goes - never one this frame draws already
            auto oldest = texts.begin();
            for (auto i = texts.begin(); i != texts.end(); ++i) if (i->second.used < oldest->second.used) oldest = i;
            if (oldest->second.used == frame) return nullptr;      // (over 128 strings in one frame: the rest wait)
            free_texture(api, oldest->second.tex);
            texts.erase(oldest);
        }
        Text t;
        std::vector<u32> pixels;
        if (!rasterise(px, bold, s, t.w, t.h, pixels)) return nullptr;
        t.tex = make_texture(t.w, t.h, pixels.data());
        if (!t.tex) return nullptr;
        t.used = frame;
        return &(texts[key] = t);
    }

    // ------------------------------------------------------------ finding the device
    bool find_d3d11(void *render, const GameDb &db)
    {
        HMODULE dxgi = GetModuleHandleA("dxgi.dll");
        if (!dxgi || !render) return false;
        if (!sc_offset) {
            size_t off = db.has_field("render.swap_chain") ? db.field("render.swap_chain") : 0;
            if (off && readable((u8 *)render + off, 8) && com_object_of(*(void **)((u8 *)render + off), dxgi)) sc_offset = off;
            else
                for (size_t o = 0x60; o < 0x4400 && !sc_offset; o += 8) {
                    if (!readable((u8 *)render + o, 8)) break;
                    void *p = *(void **)((u8 *)render + o);
                    IDXGISwapChain *test = nullptr;
                    if (com_object_of(p, dxgi) && SUCCEEDED(((IUnknown *)p)->QueryInterface(__uuidof(IDXGISwapChain), (void **)&test))) {
                        test->Release();
                        sc_offset = o;
                        FL_INFO("overlay: the swap chain is at +0x%zx of the renderer", o);
                    }
                }
            if (!sc_offset) return false;
        }
        void *raw = readable((u8 *)render + sc_offset, 8) ? *(void **)((u8 *)render + sc_offset) : nullptr;
        if (raw != sc_raw || !sc) {
            release_all();
            if (!com_object_of(raw, dxgi)) return false;
            if (FAILED(((IUnknown *)raw)->QueryInterface(__uuidof(IDXGISwapChain), (void **)&sc))) return false;
            if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void **)&dev))) { com_release(sc); return false; }
            sc_raw = raw;
            api = D11;
            FL_INFO("overlay: drawing with D3D11");
        }
        return true;
    }

    bool find_d3d9(void *render)
    {
        HMODULE d3d9 = GetModuleHandleA("d3d9.dll");
        if (!d3d9 || !render) return false;
        if (d9 && d9_offset && readable((u8 *)render + d9_offset, 8) && *(void **)((u8 *)render + d9_offset) == d9_anchor) return true;
        release_all();
        for (size_t o = 0x60; o < 0x2000; o += 8) {
            if (!readable((u8 *)render + o, 8)) break;
            void *p = *(void **)((u8 *)render + o);
            if (!com_object_of(p, d3d9)) continue;
            IUnknown *u = (IUnknown *)p;
            IDirect3DDevice9 *dev9 = nullptr;
            if (FAILED(u->QueryInterface(kIID_Device9, (void **)&dev9))) {
                IDirect3DResource9 *r = nullptr;
                IDirect3DSwapChain9 *c = nullptr;
                if (SUCCEEDED(u->QueryInterface(kIID_Resource9, (void **)&r))) { r->GetDevice(&dev9); r->Release(); }
                else if (SUCCEEDED(u->QueryInterface(kIID_SwapChain9, (void **)&c))) { c->GetDevice(&dev9); c->Release(); }
            }
            if (dev9) {
                d9 = dev9;
                d9_offset = o;
                d9_anchor = p;
                api = D9;
                FL_INFO("overlay: drawing with D3D9 (found through +0x%zx of the renderer)", o);
                return true;
            }
        }
        return false;
    }

    // ------------------------------------------------------------ D3D11
    bool pipeline11()
    {
        if (vs) return true;
        if (pipeline_failed) return false;
        pipeline_failed = true;
        HMODULE dll = LoadLibraryExA("d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) dll = LoadLibraryA("d3dcompiler_47.dll");
        CompileFn compile = dll ? (CompileFn)GetProcAddress(dll, "D3DCompile") : nullptr;
        if (!compile) { FL_WARN("overlay: no d3dcompiler_47.dll - nothing drawn"); return false; }
        ID3DBlob *vsb = nullptr, *psb = nullptr, *err = nullptr;
        if (FAILED(compile(kHlsl, sizeof kHlsl - 1, "frontlink_ui", nullptr, nullptr, "vs", "vs_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsb, &err)) ||
            FAILED(compile(kHlsl, sizeof kHlsl - 1, "frontlink_ui", nullptr, nullptr, "ps", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psb, &err))) {
            FL_WARN("overlay: shader: %s", err ? (const char *)err->GetBufferPointer() : "?");
            com_release(err); com_release(vsb); com_release(psb);
            return false;
        }
        D3D11_INPUT_ELEMENT_DESC el[3] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
            { "COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        };
        bool ok = SUCCEEDED(dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs)) &&
                  SUCCEEDED(dev->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps)) &&
                  SUCCEEDED(dev->CreateInputLayout(el, 3, vsb->GetBufferPointer(), vsb->GetBufferSize(), &layout));
        com_release(vsb); com_release(psb); com_release(err);
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        D3D11_DEPTH_STENCIL_DESC dd = {};
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = ok && SUCCEEDED(dev->CreateBlendState(&bd, &blend)) && SUCCEEDED(dev->CreateRasterizerState(&rd, &raster)) &&
             SUCCEEDED(dev->CreateDepthStencilState(&dd, &depth)) && SUCCEEDED(dev->CreateSamplerState(&sd, &sampler));
        u32 px = 0xffffffff;
        white = ok ? (ID3D11ShaderResourceView *)make_texture(1, 1, &px) : nullptr;
        if (!ok || !white) { FL_WARN("overlay: D3D11 objects could not be made"); release_pipeline(); return false; }
        pipeline_failed = false;
        return true;
    }

    void release_pipeline()
    {
        com_release(vs); com_release(ps); com_release(layout); com_release(blend); com_release(raster); com_release(depth); com_release(sampler);
        com_release(vb); com_release(white);
        vb_cap = 0;
    }

    bool begin11(float &w, float &h)
    {
        dev->GetImmediateContext(&ctx);
        if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&bb))) { com_release(ctx); return false; }
        D3D11_TEXTURE2D_DESC td;
        bb->GetDesc(&td);
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        switch (td.Format) {         // a typeless back buffer is drawn to as its plain format
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM; break;
        case DXGI_FORMAT_B8G8R8X8_TYPELESS: rd.Format = DXGI_FORMAT_B8G8R8X8_UNORM; break;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; break;
        default: rd.Format = td.Format;
        }
        rd.ViewDimension = td.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
        if (FAILED(dev->CreateRenderTargetView(bb, &rd, &rtv))) { com_release(bb); com_release(ctx); return false; }
        w = (float)td.Width;
        h = (float)td.Height;
        return true;
    }

    void end11()
    {
        if (!quads.empty() && pipeline11()) draw11();
        com_release(rtv);
        com_release(bb);          // no back-buffer reference survives the frame: the engine's ResizeBuffers would fail
        com_release(ctx);
    }

    void draw11()
    {
        UINT need = (UINT)quads.size() * 6;
        if (need > vb_cap) {
            com_release(vb);
            vb_cap = (std::max)(need, vb_cap * 2);
            vb_cap = (std::max)(vb_cap, 6u * 256);
            D3D11_BUFFER_DESC bd = {};
            bd.ByteWidth = vb_cap * sizeof(Vtx11);
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (FAILED(dev->CreateBuffer(&bd, nullptr, &vb))) { vb_cap = 0; return; }
        }
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        Vtx11 *v = (Vtx11 *)m.pData;
        for (auto &q : quads) {
            float x0 = q.x * 2 / W - 1, x1 = (q.x + q.w) * 2 / W - 1, y0 = 1 - q.y * 2 / H, y1 = 1 - (q.y + q.h) * 2 / H;
            u32 c = (q.argb & 0xff00ff00) | ((q.argb >> 16) & 0xff) | ((q.argb & 0xff) << 16);
            Vtx11 a = { x0, y0, q.u0, q.v0, c }, b = { x1, y0, q.u1, q.v0, c }, cc = { x0, y1, q.u0, q.v1, c }, d = { x1, y1, q.u1, q.v1, c };
            *v++ = a; *v++ = b; *v++ = cc; *v++ = b; *v++ = d; *v++ = cc;
        }
        ctx->Unmap(vb, 0);

        // what the engine had bound
        ID3D11RenderTargetView *o_rtv[8] = {};
        ID3D11DepthStencilView *o_dsv = nullptr;
        D3D11_VIEWPORT o_vp[16];
        UINT o_nvp = 16;
        ID3D11RasterizerState *o_rs = nullptr;
        ID3D11BlendState *o_bs = nullptr;
        FLOAT o_factor[4];
        UINT o_mask = 0, o_ref = 0, o_stride = 0, o_off = 0;
        ID3D11DepthStencilState *o_ds = nullptr;
        ID3D11InputLayout *o_il = nullptr;
        D3D11_PRIMITIVE_TOPOLOGY o_topo;
        ID3D11Buffer *o_vb = nullptr;
        ID3D11VertexShader *o_vs = nullptr;
        ID3D11PixelShader *o_ps = nullptr;
        ID3D11GeometryShader *o_gs = nullptr;
        ID3D11HullShader *o_hs = nullptr;
        ID3D11DomainShader *o_dms = nullptr;
        ID3D11ClassInstance *vs_ci[256], *ps_ci[256], *gs_ci[256], *hs_ci[256], *ds_ci[256];
        UINT n_vs = 256, n_ps = 256, n_gs = 256, n_hs = 256, n_ds = 256;
        ID3D11ShaderResourceView *o_srv = nullptr;
        ID3D11SamplerState *o_smp = nullptr;
        ctx->OMGetRenderTargets(8, o_rtv, &o_dsv);
        ctx->RSGetViewports(&o_nvp, o_vp);
        ctx->RSGetState(&o_rs);
        ctx->OMGetBlendState(&o_bs, o_factor, &o_mask);
        ctx->OMGetDepthStencilState(&o_ds, &o_ref);
        ctx->IAGetInputLayout(&o_il);
        ctx->IAGetPrimitiveTopology(&o_topo);
        ctx->IAGetVertexBuffers(0, 1, &o_vb, &o_stride, &o_off);
        ctx->VSGetShader(&o_vs, vs_ci, &n_vs);
        ctx->PSGetShader(&o_ps, ps_ci, &n_ps);
        ctx->GSGetShader(&o_gs, gs_ci, &n_gs);
        ctx->HSGetShader(&o_hs, hs_ci, &n_hs);
        ctx->DSGetShader(&o_dms, ds_ci, &n_ds);
        ctx->PSGetShaderResources(0, 1, &o_srv);
        ctx->PSGetSamplers(0, 1, &o_smp);

        D3D11_VIEWPORT vp = { 0, 0, W, H, 0, 1 };
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(raster);
        const FLOAT zero[4] = {};
        ctx->OMSetBlendState(blend, zero, 0xffffffff);
        ctx->OMSetDepthStencilState(depth, 0);
        ctx->IASetInputLayout(layout);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        UINT stride = sizeof(Vtx11), off = 0;
        ctx->IASetVertexBuffers(0, 1, &vb, &stride, &off);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->GSSetShader(nullptr, nullptr, 0);
        ctx->HSSetShader(nullptr, nullptr, 0);
        ctx->DSSetShader(nullptr, nullptr, 0);
        ctx->PSSetSamplers(0, 1, &sampler);
        for (size_t i = 0; i < quads.size();) {
            size_t j = i;
            while (j < quads.size() && quads[j].tex == quads[i].tex) j++;
            ID3D11ShaderResourceView *srv = quads[i].tex ? (ID3D11ShaderResourceView *)quads[i].tex : white;
            ctx->PSSetShaderResources(0, 1, &srv);
            ctx->Draw((UINT)(j - i) * 6, (UINT)i * 6);
            i = j;
        }

        // put it all back: the targets first (binding the back buffer unbinds it from any shader slot)
        ctx->OMSetRenderTargets(8, o_rtv, o_dsv);
        ctx->RSSetViewports(o_nvp, o_vp);
        ctx->RSSetState(o_rs);
        ctx->OMSetBlendState(o_bs, o_factor, o_mask);
        ctx->OMSetDepthStencilState(o_ds, o_ref);
        ctx->IASetInputLayout(o_il);
        ctx->IASetPrimitiveTopology(o_topo);
        ctx->IASetVertexBuffers(0, 1, &o_vb, &o_stride, &o_off);
        ctx->VSSetShader(o_vs, vs_ci, n_vs);
        ctx->PSSetShader(o_ps, ps_ci, n_ps);
        ctx->GSSetShader(o_gs, gs_ci, n_gs);
        ctx->HSSetShader(o_hs, hs_ci, n_hs);
        ctx->DSSetShader(o_dms, ds_ci, n_ds);
        ctx->PSSetShaderResources(0, 1, &o_srv);
        ctx->PSSetSamplers(0, 1, &o_smp);
        for (auto *p : o_rtv) if (p) p->Release();
        com_release(o_dsv); com_release(o_rs); com_release(o_bs); com_release(o_ds); com_release(o_il); com_release(o_vb);
        com_release(o_vs); com_release(o_ps); com_release(o_gs); com_release(o_hs); com_release(o_dms); com_release(o_srv); com_release(o_smp);
        for (UINT i = 0; i < n_vs; i++) com_release(vs_ci[i]);
        for (UINT i = 0; i < n_ps; i++) com_release(ps_ci[i]);
        for (UINT i = 0; i < n_gs; i++) com_release(gs_ci[i]);
        for (UINT i = 0; i < n_hs; i++) com_release(hs_ci[i]);
        for (UINT i = 0; i < n_ds; i++) com_release(ds_ci[i]);
    }

    // ------------------------------------------------------------ D3D9
    bool begin9(float &w, float &h)
    {
        D3DVIEWPORT9 vp;
        if (FAILED(d9->GetViewport(&vp))) return false;
        w = (float)vp.Width;
        h = (float)vp.Height;
        return true;
    }

    void end9()
    {
        if (quads.empty()) return;
        IDirect3DStateBlock9 *saved = nullptr;
        if (FAILED(d9->CreateStateBlock(D3DSBT_ALL, &saved))) return;
        bool began = SUCCEEDED(d9->BeginScene());          // fails harmlessly inside the engine's own scene
        d9->SetVertexShader(nullptr);
        d9->SetPixelShader(nullptr);
        d9->SetFVF(kFvf9);
        d9->SetRenderState(D3DRS_ZENABLE, FALSE);
        d9->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        d9->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        d9->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        d9->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        d9->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        d9->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        d9->SetRenderState(D3DRS_LIGHTING, FALSE);
        d9->SetRenderState(D3DRS_FOGENABLE, FALSE);
        d9->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        d9->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        d9->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        d9->SetRenderState(D3DRS_COLORWRITEENABLE, 0xf);
        d9->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d9->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d9->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d9->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d9->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        d9->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        d9->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d9->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        std::vector<Vtx9> v;
        for (size_t i = 0; i < quads.size();) {
            size_t j = i;
            while (j < quads.size() && quads[j].tex == quads[i].tex) j++;
            void *tex = quads[i].tex;
            d9->SetTexture(0, (IDirect3DTexture9 *)tex);
            d9->SetTextureStageState(0, D3DTSS_ALPHAOP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG1);
            d9->SetTextureStageState(0, D3DTSS_ALPHAARG1, tex ? D3DTA_TEXTURE : D3DTA_DIFFUSE);
            d9->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            v.clear();
            for (size_t k = i; k < j; k++) {
                const Quad &q = quads[k];
                float x0 = q.x - 0.5f, y0 = q.y - 0.5f, x1 = x0 + q.w, y1 = y0 + q.h;
                Vtx9 a = { x0, y0, 0, 1, q.argb, q.u0, q.v0 }, b = { x1, y0, 0, 1, q.argb, q.u1, q.v0 }, c = { x0, y1, 0, 1, q.argb, q.u0, q.v1 },
                     d = { x1, y1, 0, 1, q.argb, q.u1, q.v1 };
                v.push_back(a); v.push_back(b); v.push_back(c); v.push_back(b); v.push_back(d); v.push_back(c);
            }
            d9->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(v.size() / 3), v.data(), sizeof(Vtx9));
            i = j;
        }
        if (began) d9->EndScene();
        saved->Apply();
        saved->Release();
    }

    // ------------------------------------------------------------
    void release_all()
    {
        drop_texts();
        release_pipeline();
        pipeline_failed = false;
        com_release(rtv); com_release(bb); com_release(ctx); com_release(dev); com_release(sc);
        sc_raw = nullptr;
        com_release(d9);
        d9_anchor = nullptr;
        api = None;
    }
};

Overlay::Overlay() : p_(new Impl()) {}
Overlay::~Overlay() {}

bool Overlay::begin(void *render, const GameDb &db, float &w, float &h)
{
    Impl &p = *p_;
    p.frame++;
    p.quads.clear();
    bool ok = render && (p.find_d3d11(render, db) || p.find_d3d9(render));
    if (ok) ok = p.api == Impl::D11 ? p.begin11(w, h) : p.begin9(w, h);
    if (!ok) {
        if (++p.failures == 600 && !p.logged) {
            p.logged = p.broken = true;
            FL_WARN("overlay: no D3D11 swap chain or D3D9 device found in the renderer - the overlay is not drawn");
        }
        return false;
    }
    p.failures = 0;
    p.W = w;
    p.H = h;
    return true;
}

void Overlay::end()
{
    Impl &p = *p_;
    if (p.api == Impl::D11) p.end11();
    else if (p.api == Impl::D9) p.end9();
    p.quads.clear();
}

void Overlay::release() { p_->release_all(); }
const char *Overlay::api() const { return p_->api == Impl::D11 ? "D3D11" : p_->api == Impl::D9 ? "D3D9" : "none"; }
bool Overlay::broken() const { return p_->broken; }

void Overlay::rect(float x, float y, float w, float h, u32 argb)
{
    if (w > 0 && h > 0 && (argb >> 24)) p_->quads.push_back({ x, y, w, h, argb, nullptr });
}

void Overlay::text(float x, float y, float px, bool bold, u32 argb, const std::string &s)
{
    if (s.empty() || p_->api == Impl::None) return;
    Impl::Text *t = p_->text_texture((int)(px + 0.5f), bold, s);
    if (t) p_->quads.push_back({ x - 2, y - 1, (float)t->w, (float)t->h, argb, t->tex });
}

float Overlay::text_width(float px, bool bold, const std::string &s)
{
    return s.empty() ? 0 : (float)p_->measure((int)(px + 0.5f), bold, s).cx + 4;
}

void Overlay::set_game_root(const std::string &root) { p_->root = root; }

// each letter in the middle of an even step, as a typewriter
void Overlay::typed(float x, float y, float px, u32 argb, const std::string &s)
{
    Impl &p = *p_;
    if (s.empty() || p.api == Impl::None) return;
    bool lossy = false;
    std::string cp = to_font_codepage(s, &lossy);
    void *tex = lossy ? nullptr : p.typer_texture();
    if (!tex || !p.typer.covers(cp)) { IDraw::typed(x, y, px, argb, s); return; }
    float k = px * GameFont::kInk / GameFont::kRowH, adv = px * GameFont::kAdvance, top = y - px * (GameFont::kInk - 1) / 2;
    for (size_t i = 0; i < cp.size(); i++) {
        int sx, sy, sw;
        if (!p.typer.glyph((u8)cp[i], sx, sy, sw)) continue;
        Impl::Quad q = { x + i * adv + (adv - sw * k) / 2, top, sw * k, GameFont::kRowH * k, argb, tex };
        q.u0 = (float)sx / p.typer.w;
        q.v0 = (float)sy / p.typer.h;
        q.u1 = (float)(sx + sw) / p.typer.w;
        q.v1 = (float)(sy + GameFont::kRowH) / p.typer.h;
        p.quads.push_back(q);
    }
}

float Overlay::typed_width(float px, const std::string &s)
{
    bool lossy = false;
    std::string cp = to_font_codepage(s, &lossy);
    if (lossy || !p_->typer_texture() || !p_->typer.covers(cp)) return IDraw::typed_width(px, s);
    return cp.size() * px * GameFont::kAdvance;
}

}  // namespace fl
