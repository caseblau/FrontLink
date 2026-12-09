// The overlay's input, and keeping what it takes from the game.
//
// Reading: each frame, the real GetAsyncKeyState (FrontLink's own import is never patched) and the cursor - press edges
// become keys, with ToAscii giving the typed characters. Taking: while the overlay has the keys (a menu open, the chat
// line open) or the mouse is on one of its panels, the game's window gets no such messages (the window procedure is
// subclassed) and the game modules' GetRawInputData / GetAsyncKeyState / GetKeyState / GetKeyboardState imports see
// nothing pressed. Enter belongs to the chat line in a connected battle, as in MiusPlayer.
// The window procedure also swallows the game's "lost focus" messages, so a battle does not pause on Alt+Tab (the
// other players' games go on; MiusPlayer did the same).
#pragma once
#include "ui.h"

namespace fl {

class HookManager;

// the game's main window: this process's visible top-level window without an owner (null: none yet)
void *find_game_window();

class OverlayInput {
public:
    struct Policy {
        bool block_all = false;       // keys and mouse
        bool block_clicks = false;    // mouse buttons (the wheel still reaches the game)
        bool enter_is_ours = false;   // Enter opens the chat line
        bool keep_running = false;    // swallow focus loss (only while in a multiplayer game)
    };
    bool install(HookManager &hooks);
    void uninstall();                 // the window procedure back (the imports go back with HookManager::remove_all)
    // fills mouse position (scaled to the back buffer w x h), button, keys pressed, typed characters, pasted text
    void poll(UiInput &out, float w, float h);
    void set_policy(const Policy &p);
    void *window() const;
};

}  // namespace fl
