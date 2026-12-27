// SPDX-License-Identifier: GPL-2.0-or-later
#include <array>
#include <cassert>
#include <cstdio>
#include "gpu/shadps4/video_core/renderer_vulkan/finished_picture.h"

using Vulkan::FinishedPicture;
using Draw = FinishedPicture::Draw;
using End = FinishedPicture::End;

constexpr uint32_t FINISH = 0x440ca07c, GLASS = 0x5faa2f03, COPY = 0x3e891345, HUD = 0x1234;
constexpr uint64_t PICTURE = 10, HALF = 11, DISPLAY = 12, MOVIE = 13;

/// One frame as the upscaler runs it.
struct Frame {
    FinishedPicture& state;
    bool hud = false;
    int upscaled = 0;
    Frame(FinishedPicture& s) : state(s) { state.NextFrame(); }
    Draw draw(uint32_t shader, bool full, uint64_t uid, bool render_size = true) {
        const Draw what = state.OnDraw(shader, full, uid, render_size, hud);
        if (what == Draw::StartsHud) hud = true, ++upscaled;
        return what;
    }
    End end(uint64_t source, bool looks_like = true) {
        const std::array sources{FinishedPicture::Source{99, false}, FinishedPicture::Source{source, looks_like}};
        std::size_t which = 0;
        const End what = state.OnEnd(sources, hud, which);
        assert(what == End::Stretch || which == 1);
        return what;
    }
};

int main() {
    FinishedPicture s;
    s.shaders = {FINISH, GLASS};
    { // menu: picture, HUD
        Frame f{s};
        assert(f.draw(HUD, false, PICTURE) == Draw::Other); // before the picture is finished
        f.draw(FINISH, true, PICTURE);
        assert(f.draw(HUD, false, HALF, false) == Draw::Other);
        assert(f.draw(HUD, false, PICTURE) == Draw::StartsHud);
        assert(f.draw(HUD, false, PICTURE) == Draw::Other);
        assert(f.end(PICTURE) == End::Hud && f.upscaled == 1);
    }
    { // match: glass over the picture first
        Frame f{s};
        f.draw(FINISH, true, PICTURE);
        assert(f.draw(GLASS, true, PICTURE) == Draw::Other);
        assert(f.draw(HUD, false, PICTURE) == Draw::StartsHud);
        assert(f.end(PICTURE) == End::Hud);
    }
    { // nothing over it
        Frame f{s};
        f.draw(FINISH, true, PICTURE);
        assert(f.end(PICTURE) == End::NoHud);
    }
    { // an unknown full-screen effect joins the picture ...
        Frame f{s};
        f.draw(FINISH, true, PICTURE);
        assert(f.draw(COPY, true, PICTURE) == Draw::Joins);
        assert(f.draw(HUD, false, PICTURE) == Draw::StartsHud);
        assert(f.end(PICTURE) == End::Hud);
    }
    for (const bool after_hud : {false, true}) {
        // ... and later draws into another image. It must not become "the picture": the HUD was
        // gone for the rest of the session.
        Frame f{s};
        f.draw(FINISH, true, PICTURE);
        if (!after_hud) assert(f.draw(COPY, true, HALF, false) == Draw::Other);
        assert(f.draw(HUD, false, PICTURE) == Draw::StartsHud);
        if (after_hud) assert(f.draw(COPY, true, HALF, false) == Draw::Other);
        assert(f.draw(HUD, false, PICTURE) == Draw::Other);
        assert(f.end(PICTURE) == End::Hud && f.upscaled == 1);
    }
    for (const bool after_hud : {false, true}) { // the same with a listed shader
        Frame f{s};
        f.draw(FINISH, true, PICTURE);
        if (!after_hud) f.draw(GLASS, true, HALF, false);
        assert(f.draw(HUD, false, PICTURE) == Draw::StartsHud);
        if (after_hud) f.draw(GLASS, true, HALF);
        assert(f.end(PICTURE) == End::Hud);
    }
    { // a movie, also right after a frame with a picture
        Frame f{s};
        assert(f.end(MOVIE, false) == End::Stretch);
        Frame g{s};
        g.draw(FINISH, true, PICTURE);
        assert(g.end(MOVIE, false) == End::Stretch);
    }
    { // a picture that no listed draw finished, also in the image of an earlier frame
        Frame f{s};
        f.draw(COPY, true, PICTURE);
        f.draw(HUD, false, PICTURE);
        assert(f.end(PICTURE) == End::Unlisted);
        assert(Frame{s}.end(DISPLAY) == End::Unlisted);
    }
    { // a listed draw went into another large image: the picture the last pass reads is upscaled
        Frame f{s};
        f.draw(GLASS, true, DISPLAY);
        assert(f.end(PICTURE) == End::Unlisted);
    }
    { // a frame that stopped half way leaves nothing behind
        Frame f{s};
        f.draw(FINISH, true, PICTURE);
        Frame g{s};
        assert(g.draw(HUD, false, PICTURE) == Draw::Other);
    }
    std::puts("Finished picture: PASS (menu, match, no HUD, unknown effects, movies, unlisted, broken frame)");
}
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
