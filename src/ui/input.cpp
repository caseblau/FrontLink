#include "input.h"
#include "../core/utf8.h"
#include "../core/log.h"
#include "../hook/hooks.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>

namespace fl {

namespace {

volatile bool g_block_all, g_block_clicks, g_enter_ours, g_keep_running;
bool g_told_active;
// key presses as the window got them: one shorter than a frame is never seen down by the look at each frame
volatile bool g_raw_held[256], g_raw_new[256];
HWND g_window;
WNDPROC g_old_proc;

UINT(WINAPI *g_raw)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
SHORT(WINAPI *g_async)(int);
SHORT(WINAPI *g_keystate)(int);
BOOL(WINAPI *g_keyboard)(PBYTE);

bool is_mouse_button(int vk) { return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2; }
bool hidden_key(int vk)
{
    if (g_block_all) return true;
    if (g_enter_ours && vk == VK_RETURN) return true;
    return g_block_clicks && is_mouse_button(vk);
}

UINT WINAPI raw_hook(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT header)
{
    UINT r = g_raw(h, cmd, data, size, header);
    if (cmd != RID_INPUT || !data || r == (UINT)-1 || r < sizeof(RAWINPUTHEADER)) return r;
    RAWINPUT *in = (RAWINPUT *)data;
    if (in->header.dwType == RIM_TYPEKEYBOARD) {
        // presses only: a release always reaches the game, so a key held when the overlay took the input is not stuck
        bool release = (in->data.keyboard.Flags & RI_KEY_BREAK) != 0;
        if (const USHORT vk = in->data.keyboard.VKey; vk > 0 && vk < 255) {
            if (!release && !g_raw_held[vk]) g_raw_new[vk] = true;
            g_raw_held[vk] = !release;
        }
        if (!release && (g_block_all || (g_enter_ours && in->data.keyboard.VKey == VK_RETURN))) {
            in->data.keyboard.VKey = 0xff;            // no key, released
            in->data.keyboard.MakeCode = 0;
            in->data.keyboard.Flags = RI_KEY_BREAK;
            in->data.keyboard.Message = WM_KEYUP;
        }
    } else if (in->header.dwType == RIM_TYPEMOUSE) {
        RAWMOUSE &m = in->data.mouse;
        const USHORT ups = RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_UP | RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
        if (g_block_all) {
            m.usButtonFlags &= ups;                         // button releases still reach the game
            m.usButtonData = 0;
            m.lLastX = m.lLastY = 0;
        } else if (g_block_clicks) {
            m.usButtonFlags &= RI_MOUSE_WHEEL | 0x0800 | ups;      // (0x0800: RI_MOUSE_HWHEEL)
        }
    }
    return r;
}

SHORT WINAPI async_hook(int vk) { return hidden_key(vk) ? 0 : g_async(vk); }
SHORT WINAPI keystate_hook(int vk) { return hidden_key(vk) ? 0 : g_keystate(vk); }
BOOL WINAPI keyboard_hook(PBYTE keys)
{
    BOOL r = g_keyboard(keys);
    if (!r || !keys) return r;
    if (g_block_all) memset(keys, 0, 256);
    else {
        if (g_enter_ours) keys[VK_RETURN] = 0;
        if (g_block_clicks) for (int vk : { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 }) keys[vk] = 0;
    }
    return r;
}

LRESULT CALLBACK window_proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    if (g_keep_running) {
        if ((msg == WM_ACTIVATEAPP && !wp) || (msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) || msg == WM_KILLFOCUS) return 0;
    }
    bool key = msg >= WM_KEYFIRST && msg <= WM_KEYLAST, mouse = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
    // releases always reach the game (a key or button held when the overlay took the input must not stay held)
    bool release = msg == WM_KEYUP || msg == WM_SYSKEYUP || msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP || msg == WM_XBUTTONUP;
    if (!release) {
        if (g_block_all && (key || mouse)) return 0;
        if (g_enter_ours && key && wp == VK_RETURN) return 0;
        if (g_block_clicks && msg >= WM_LBUTTONDOWN && msg <= WM_MOUSELAST && msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL) return 0;
    }
    return CallWindowProcA(g_old_proc, w, msg, wp, lp);
}

BOOL CALLBACK find_window(HWND w, LPARAM out)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) {
        *(HWND *)out = w;
        return FALSE;
    }
    return TRUE;
}

bool imports(HMODULE module, const char *dll, const char *fn)
{
    u8 *base = (u8 *)module;
    auto *dos = (IMAGE_DOS_HEADER *)base;
    auto *nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    auto &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); dir.VirtualAddress && imp->Name; imp++) {
        if (_stricmp((const char *)(base + imp->Name), dll)) continue;
        auto *names = (IMAGE_THUNK_DATA *)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        for (; names->u1.AddressOfData; names++)
            if (!IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && !strcmp((const char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name, fn))
                return true;
    }
    return false;
}

bool g_was[256];
int g_recheck = 0;

}  // namespace

void *find_game_window()
{
    HWND found = nullptr;
    EnumWindows(find_window, (LPARAM)&found);
    return found;
}

bool OverlayInput::install(HookManager &hooks)
{
    static const char *const kModules[] = { "adv_game.codelib", "adv_interf.codelib", "adv_opgame.codelib", "adv_qbattle.codelib",
                                            "base_main.codelib", "base_shell.codelib", "basic_game.codelib", "basic_input.codelib",
                                            "base_encycl.codelib" };
    struct Fn { const char *name; void *hook; void **orig; };
    const Fn fns[] = { { "GetRawInputData", (void *)raw_hook, (void **)&g_raw },
                       { "GetAsyncKeyState", (void *)async_hook, (void **)&g_async },
                       { "GetKeyState", (void *)keystate_hook, (void **)&g_keystate },
                       { "GetKeyboardState", (void *)keyboard_hook, (void **)&g_keyboard } };
    // the originals are user32's own: set now, so a hook never calls through a null pointer
    HMODULE user32 = GetModuleHandleA("user32.dll");
    for (auto &f : fns) *f.orig = (void *)GetProcAddress(user32, f.name);
    int patched = 0;
    for (const char *m : kModules) {
        HMODULE mod = GetModuleHandleA(m);
        if (!mod) continue;
        Feature f((std::string("overlay input: ") + m).c_str(), hooks);
        int n = 0;
        void *replaced[4] = {};       // what the import held (user32's own, set above)
        for (auto &fn : fns)
            if (imports(mod, "user32.dll", fn.name)) {
                f.import(fn.name, mod, "user32.dll", fn.name, fn.hook, &replaced[n]);
                n++;
            }
        if (n && f.commit()) patched += n;
    }
    return patched > 0;
}

void OverlayInput::uninstall()
{
    if (g_window && g_old_proc && (WNDPROC)GetWindowLongPtrA(g_window, GWLP_WNDPROC) == window_proc)
        SetWindowLongPtrA(g_window, GWLP_WNDPROC, (LONG_PTR)g_old_proc);
    g_window = nullptr;
    g_old_proc = nullptr;
    g_block_all = g_block_clicks = g_enter_ours = g_keep_running = false;
}

void *OverlayInput::window() const { return g_window; }

void OverlayInput::set_policy(const Policy &p)
{
    g_block_all = p.block_all;
    g_block_clicks = p.block_clicks;
    g_enter_ours = p.enter_is_ours;
    g_keep_running = p.keep_running;
    if (!p.keep_running) g_told_active = false;
    else if (g_window && g_old_proc && !g_told_active) {
        g_told_active = true;
        if (GetForegroundWindow() != g_window) {            // already behind another window: the game is told it is in front
            CallWindowProcA(g_old_proc, g_window, WM_ACTIVATEAPP, TRUE, 0);
            CallWindowProcA(g_old_proc, g_window, WM_ACTIVATE, WA_ACTIVE, 0);
            CallWindowProcA(g_old_proc, g_window, WM_SETFOCUS, 0, 0);
        }
    }
}

void OverlayInput::poll(UiInput &out, float w, float h)
{
    out = UiInput();
    // The game may make a new window (a change of display mode): about once a second, a window that is gone or hidden
    // while another is shown gives way to the new one. The old one, if it is still there, gets its procedure back.
    if (g_window && ++g_recheck >= 60) {
        g_recheck = 0;
        if (!IsWindow(g_window) || !IsWindowVisible(g_window)) {
            HWND found = (HWND)find_game_window();
            // (an old window someone else has subclassed over us keeps us: its messages still need g_old_proc)
            bool ours = IsWindow(g_window) && (WNDPROC)GetWindowLongPtrA(g_window, GWLP_WNDPROC) == window_proc;
            if (!IsWindow(g_window) || (found && found != g_window && ours)) {
                if (ours) SetWindowLongPtrA(g_window, GWLP_WNDPROC, (LONG_PTR)g_old_proc);
                FL_INFO("overlay: the game's window changed");
                g_window = nullptr;
                g_told_active = false;
                g_old_proc = nullptr;
                memset(g_was, 0, sizeof g_was);
            }
        }
    }
    if (!g_window) {
        HWND found = (HWND)find_game_window();
        if (found) {
            g_old_proc = (WNDPROC)GetWindowLongPtrA(found, GWLP_WNDPROC);     // (before the swap: messages may come at once)
            g_window = found;
            SetWindowLongPtrA(found, GWLP_WNDPROC, (LONG_PTR)window_proc);
            FL_INFO("overlay: the game's window found");
        }
    }
    out.focused = g_window && GetForegroundWindow() == g_window;
    if (!g_window) return;
    POINT p;
    RECT rc;
    if (GetCursorPos(&p) && ScreenToClient(g_window, &p) && GetClientRect(g_window, &rc) && rc.right > 0 && rc.bottom > 0) {
        out.mx = p.x * w / rc.right;
        out.my = p.y * h / rc.bottom;
    }
    if (!out.focused) {
        memset(g_was, 0, sizeof g_was);
        for (int vk = 0; vk < 256; vk++) g_raw_held[vk] = g_raw_new[vk] = false;
        return;
    }
    out.down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    BYTE state[256] = {};
    for (int vk = 1; vk < 256; vk++) {
        bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
        if (down) state[vk] = 0x80;
        bool pressed = !g_was[vk] && (down || g_raw_new[vk]);
        g_raw_new[vk] = false;
        g_was[vk] = down;
        if (!pressed || is_mouse_button(vk)) continue;
        out.keys.push_back(vk);
    }
    if (GetKeyState(VK_CAPITAL) & 1) state[VK_CAPITAL] = 1;
    bool ctrl = state[VK_CONTROL] || state[VK_LCONTROL] || state[VK_RCONTROL];
    bool alt = state[VK_MENU] || state[VK_LMENU] || state[VK_RMENU];
    for (int vk : out.keys) {
        if (ctrl && vk == 'V') {
            if (OpenClipboard(g_window)) {
                if (HANDLE hd = GetClipboardData(CF_UNICODETEXT)) {
                    if (const wchar_t *t = (const wchar_t *)GlobalLock(hd)) {
                        out.pasted = utf8_from_wide(t, wcsnlen(t, 256));
                        GlobalUnlock(hd);
                    }
                } else if (HANDLE ha = GetClipboardData(CF_TEXT)) {
                    if (const char *t = (const char *)GlobalLock(ha)) {
                        out.pasted.assign(t, strnlen(t, 256));
                        GlobalUnlock(ha);
                    }
                }
                CloseClipboard();
            }
            continue;
        }
        if (ctrl || alt) continue;
        // the key's character on the player's own keyboard layout, any alphabet (flag 4: the keyboard's dead-key state is
        // left alone, so the game's own typing is not changed by this)
        wchar_t ch[4] = {};
        int n = ToUnicodeEx(vk, MapVirtualKeyA(vk, MAPVK_VK_TO_VSC), state, ch, 4, 4, GetKeyboardLayout(0));
        if (n > 0) out.typed += utf8_from_wide(ch, (size_t)n);
    }
}

}  // namespace fl
