// ui_preview: draws the overlay's screens (the same Ui code as in the game) into PNG files with GDI+, the game's
// typewriter font read from its folder (read only) - to look at a layout without starting the game.
//   build.bat makes it: build\ui_preview.exe <game folder> <out folder>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>
#include <algorithm>
namespace Gdiplus {      // its headers want min and max, which NOMINMAX (the build's) takes away
using std::max;
using std::min;
}
#include <gdiplus.h>
#include "../src/ui/ui.h"
#include "../src/ui/game_font.h"
#include <cstdio>
#include <memory>
#include <string>

using namespace fl;
using namespace Gdiplus;

static std::wstring wide(const std::string &s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

struct GdiDraw : IDraw {
    Graphics &g;
    GameFont *font;
    explicit GdiDraw(Graphics &gr, GameFont *f) : g(gr), font(f) {}
    void rect(float x, float y, float w, float h, u32 argb) override
    {
        SolidBrush b{ Color(argb) };
        g.FillRectangle(&b, x, y, w, h);
    }
    // the overlay's GDI text is pixel size -px, Segoe UI, drawn at (x+2, y+1)
    void text(float x, float y, float px, bool bold, u32 argb, const std::string &s) override
    {
        Font f(L"Segoe UI", px, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        SolidBrush b{ Color(argb) };
        StringFormat sf(StringFormat::GenericTypographic());
        g.DrawString(wide(s).c_str(), -1, &f, PointF(x + 2, y + 1), &sf, &b);
    }
    float text_width(float px, bool bold, const std::string &s) override
    {
        Font f(L"Segoe UI", px, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
        RectF r;
        StringFormat sf(StringFormat::GenericTypographic());
        g.MeasureString(wide(s).c_str(), -1, &f, PointF(0, 0), &sf, &r);
        return r.Width + 4;
    }
    void typed(float x, float y, float px, u32 argb, const std::string &s) override
    {
        std::string cp = to_font_codepage(s);
        if (!font || !font->covers(cp)) { IDraw::typed(x, y, px, argb, s); return; }
        float k = px * GameFont::kInk / GameFont::kRowH, adv = px * GameFont::kAdvance, top = y - px * (GameFont::kInk - 1) / 2;
        for (size_t i = 0; i < cp.size(); i++) {
            int sx, sy, sw;
            if (!font->glyph((unsigned char)cp[i], sx, sy, sw)) continue;
            Bitmap glyph(sw, GameFont::kRowH, PixelFormat32bppARGB);
            for (int yy = 0; yy < GameFont::kRowH; yy++)
                for (int xx = 0; xx < sw; xx++) {
                    u32 a = (font->pixels[(size_t)(sy + yy) * font->w + sx + xx] >> 24) * (argb >> 24) / 255;
                    glyph.SetPixel(xx, yy, Color((BYTE)a, (BYTE)(argb >> 16), (BYTE)(argb >> 8), (BYTE)argb));
                }
            g.DrawImage(&glyph, RectF(x + i * adv + (adv - sw * k) / 2, top, sw * k, GameFont::kRowH * k), 0, 0, (REAL)sw, (REAL)GameFont::kRowH, UnitPixel);
        }
    }
    float typed_width(float px, const std::string &s) override
    {
        std::string cp = to_font_codepage(s);
        if (!font || !font->covers(cp)) return IDraw::typed_width(px, s);
        return cp.size() * px * GameFont::kAdvance;
    }
};

struct NoActions : IUiActions {
    void host(LobbyMode, u16, const std::string &) override {}
    void join(const std::string &, const std::string &) override {}
    void leave() override {}
    void set_ready(bool) override {}
    void set_versus(bool) override {}
    void set_mode(LobbyMode) override {}
    void say(const std::string &) override {}
    void toggle_truce() override {}
    void panel_docked(bool) override {}
};

static int png_clsid(CLSID *id)
{
    UINT n = 0, size = 0;
    GetImageEncodersSize(&n, &size);
    std::unique_ptr<char[]> buf(new char[size]);
    ImageCodecInfo *info = (ImageCodecInfo *)buf.get();
    GetImageEncoders(n, size, info);
    for (UINT i = 0; i < n; i++)
        if (!wcscmp(info[i].MimeType, L"image/png")) { *id = info[i].Clsid; return 1; }
    return 0;
}

// a background like the game's: the menu's grey-green map (entry) or the settings pages' dark dunes
static void background(Graphics &g, int W, int H, bool menu)
{
    SolidBrush b(menu ? Color(255, 196, 192, 180) : Color(255, 62, 62, 60));
    g.FillRectangle(&b, 0, 0, W, H);
    if (menu) {                                  // the menu's card
        SolidBrush card(Color(255, 205, 202, 193));
        g.FillRectangle(&card, (REAL)(W / 2 - H * 0.27f), (REAL)(H * 0.07f), (REAL)(H * 0.54f), (REAL)(H * 0.84f));
    }
}

static void shoot(const char *path, int W, int H, GameFont *font, bool menu, Ui &ui, const UiView &v, UiInput in)
{
    Bitmap bmp(W, H, PixelFormat32bppARGB);
    Graphics g(&bmp);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
    background(g, W, H, menu);
    GdiDraw d(g, font);
    NoActions act;
    ui.frame(in, 100, v, act);
    ui.render(d, (float)W, (float)H, v, 100.2);
    if (menu) {                                  // the game's own entries under ours, for the spacing
        // as measured on the game's menu at 1600 lines: PLAYER PROFILE's middle 361, then gaps of 102 between groups, 76 within
        const char *items[] = { "PLAYER PROFILE", "TUTORIAL", "MISSIONS", "CAMPAIGN", "SKIRMISH", "BATTLE EDITOR" };
        const float gaps[] = { 0, 102, 76, 76, 102, 76 };
        float u = H / 1600.0f, px = 64 * u, y = 361 * u;
        for (int i = 0; i < 6; i++) {
            y += gaps[i] * u;
            d.typed(W / 2 - d.typed_width(px, items[i]) / 2, y - px * 0.44f, px, 0xff2b2926, items[i]);
        }
    }
    CLSID png;
    png_clsid(&png);
    std::wstring w = wide(path);
    bmp.Save(w.c_str(), &png, nullptr);
    printf("%s\n", path);
}

int main(int argc, char **argv)
{
    if (argc < 3) { printf("ui_preview <game folder> <out folder>\n"); return 1; }
    GdiplusStartupInput si;
    ULONG_PTR tok;
    GdiplusStartup(&tok, &si, nullptr);
    {
        GameFont font;
        std::string why;
        if (!load_game_font(argv[1], font, &why)) printf("no game font: %s\n", why.c_str());
        std::string out = argv[2];
        const int W = 2000, H = 1250;
        UiInput in;
        in.mx = -1;
        // 1. the main menu entry, under the mouse
        {
            Ui ui;
            UiView v;
            v.on_main_menu = true;
            UiInput m;
            m.mx = W / 2.0f - 120;
            m.my = H * (257.0f / 1600);

            shoot((out + "\\1_menu_entry.png").c_str(), W, H, &font, true, ui, v, m);
        }
        // 2. MULTIPLAYER, HOST GAME open
        {
            Ui ui;
            UiView v;
            ui.open(v);
            ui.set_field(Ui::Password, "abc");
            UiInput m;
            m.mx = 900; m.my = 320;     // on the game type
            shoot((out + "\\2_host_game.png").c_str(), W, H, &font, false, ui, v, m);
        }
        // 3. MULTIPLAYER, JOIN GAME open, two Steam friends hosting
        {
            Ui ui;
            UiView v;
            v.steam = true;
            v.steam_hosts = { { 1, "Boris", "operation" }, { 2, "Wolf", "skirmish" } };
            v.last_address = "85.12.40.7:1943";
            HostInfo lan;
            lan.protocol = kProtocolVersion;
            lan.players = 2;
            lan.max_players = 8;
            lan.password = true;
            lan.name = "Sergei";
            lan.version = "0.4.0";
            HostInfo full = lan;
            full.name = "Petro";
            full.mode = 2;
            full.versus = true;
            full.players = 4;
            full.max_players = 4;
            full.password = false;
            v.games = { describe_game("192.168.1.20:1943", &lan, 2, true, 0), describe_game("85.12.40.7:1943", &full, 48, false, 0),
                        describe_game("31.7.200.4:1943", nullptr, -1, false, 0) };
            ui.open(v);
            NoActions act;
            Bitmap scratch(W, H, PixelFormat32bppARGB);
            Graphics sg(&scratch);
            GdiDraw tmp(sg, nullptr);
            UiInput c;                    // a click on the JOIN GAME bar: under the title, HOST GAME's bar and its 4 rows
            c.mx = 600;
            c.my = (175 + 70 + 49 + 4 * 49 + 24) * H / 1250.0f;
            c.down = true;
            ui.frame(c, 100, v, act);
            ui.render(tmp, (float)W, (float)H, v, 100);
            c.down = false;
            ui.frame(c, 100.02, v, act);
            ui.render(tmp, (float)W, (float)H, v, 100.02);
            ui.frame(in, 100.04, v, act);
            ui.set_field(Ui::Address, "85.12.40.7:1943");
            shoot((out + "\\3_join_game.png").c_str(), W, H, &font, false, ui, v, in);
        }
        // 4. the lobby, hosting
        {
            Ui ui;
            UiView v;
            v.role = UiView::Host;
            v.connected = true;
            v.mode = LobbyMode::Operation;
            v.versus = true;
            v.place = "Operation: Mius-Front, July 1943 (Germans against Soviets)";
            v.where = "Players join you at 85.12.40.7:1943, or as your Steam friends";
            v.status = "anna is ready";
            v.players = { { "konid", "host, Germans", true, true, false, -1, 0, "0.4.0" }, { "anna", "Soviets", false, true, true, 62, 1, "0.4.0" },
                          { "wolf", "Germans", false, true, false, 140, 2, "" } };
            v.invite = "85.12.40.7:1943";
            v.can_invite = true;
            v.chat = { { "anna", "ready when you are", 99 }, { "wolf", "one minute, loading", 99.5 } };
            v.can_choose = true;
            ui.open(v);
            shoot((out + "\\4_lobby.png").c_str(), W, H, &font, false, ui, v, in);
        }
        // 5. the host on the game's Skirmish screen, opened by CHOOSE THE BATTLE: the banner over it
        {
            Ui ui;
            UiView v;
            v.role = UiView::Host;
            v.connected = true;
            v.players = { { "konid", "host", true, true, false, -1, 0, "0.5.0" }, { "anna", "", false, true, false, 62, 1, "0.5.0" } };
            v.setup_banner = "Setting up a skirmish for the lobby";
            shoot((out + "\\5_setup_banner.png").c_str(), W, H, &font, false, ui, v, in);
        }
        // 6. a player's lobby meanwhile
        {
            Ui ui;
            UiView v;
            v.role = UiView::Client;
            v.connected = true;
            v.place = "Host is setting up a skirmish: Germans against Soviets, size 3 of 4, 06:00";
            v.players = { { "konid", "host", false, true, false, 62, 0, "0.5.0" }, { "anna", "Soviets, you", true, true, false, -1, 1, "0.5.0" } };
            v.my_side = "Soviets";
            v.side_note = "everyone plays it: together";
            ui.open(v);
            shoot((out + "\\6_player_lobby.png").c_str(), W, H, &font, false, ui, v, in);
        }        // 7. the host's skirmish lobby: his options for the game's Skirmish screen
        {
            Ui ui;
            UiView v;
            v.role = UiView::Host;
            v.connected = true;
            v.mode = LobbyMode::Skirmish;
            v.versus = false;
            v.place = "Skirmish";
            v.where = "Players join you at 85.12.40.7:1943, or as your Steam friends";
            v.players = { { "konid", "host", true, true, false, -1, 0, "0.5.3" }, { "anna", "Soviets", false, true, true, 62, 1, "0.5.3" } };
            v.can_choose = true;
            v.sk_side = "Germans";
            v.sk_size = "3 of 4";
            v.sk_hour = "As on the screen";
            v.side_note = "anna wants the Soviets: the host's battle is turned round for her";
            ui.open(v);
            shoot((out + "\\7_host_skirmish.png").c_str(), W, H, &font, false, ui, v, in);
        }
    }
    GdiplusShutdown(tok);
    return 0;
}
