// Drawing the overlay in the game: D3D11 (the 2026 builds' default renderer) or D3D9 (the 2024 builds, and 2026 with
// render_api 0). FrontLink's i_network object is in the engine's render list just under the cursor (the launcher's
// progpack), so this runs inside the engine's frame - no Present hook, no dummy device.
//
// The device: D3D11 from the swap chain the renderer object holds (field render.swap_chain, checked to be a DXGI
// object, else searched for once); D3D9 from the first pointer in the renderer object that is a D3D9 object.
// Text: GDI draws each string once into a texture (cached). The typewriter letters of the game's main menu are its
// own font texture (ui/game_font.h), drawn a glyph to a quad. Every state the overlay sets is saved first and put back
// after - the engine's renderer remembers what it bound and would not set it again.
#pragma once
#include "ui.h"
#include <memory>

namespace fl {

class GameDb;

class Overlay : public IDraw {
public:
    Overlay();
    ~Overlay() override;
    // render: the engine's renderer object; false when there is nothing to draw with (yet)
    bool begin(void *render, const GameDb &db, float &w, float &h);
    void end();
    void release();                  // every D3D object of the overlay (idle, or before the module goes)
    const char *api() const;         // "D3D11", "D3D9" or "none"
    bool broken() const;             // no device found for a long time: the log says why

    void rect(float x, float y, float w, float h, u32 argb) override;
    void text(float x, float y, float px, bool bold, u32 argb, const std::string &s) override;
    float text_width(float px, bool bold, const std::string &s) override;
    void typed(float x, float y, float px, u32 argb, const std::string &s) override;
    float typed_width(float px, const std::string &s) override;
    // the game's folder: its typewriter font is read from there (once, at the first typed text)
    void set_game_root(const std::string &root);

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}  // namespace fl
