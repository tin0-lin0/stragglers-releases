// SPDX-License-Identifier: GPL-2.0-or-later
// When the frame limit is lifted while a Factions match loads (gpu/shim/gow3_loading.cpp).
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>
#include "gow3_loading.h"

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main() {
    constexpr int64_t s = 1'000'000'000;
    std::vector<unsigned char> image(0x15C4000);
    const unsigned char code[] = {0x48, 0x8D, 0x05, 0x75, 0x2E, 0x21, 0x01, 0x48,
                                  0x8D, 0x0D, 0xB2, 0xA7, 0x1B, 0x01, 0x89, 0x38};
    const auto state = [&](int32_t v) { std::memcpy(&image[0x15C2B3C], &v, 4); };
    int64_t now = 1000 * s;
    const auto active = [&] { return Gow3Loading::Active(now += s / 100); };

    state(0x1A);
    gow3gpu_loading_game_image(image.data()); // not the program we know
    CHECK(!active());
    std::memcpy(&image[0x3AFCC0], code, sizeof(code));
    gow3gpu_loading_game_image(image.data());

    for (int32_t v = 0; v < 0x40; ++v) { // only these states
        state(v);
        CHECK(active() == (v == 0x1A || v == 0x2F || v == 0x30 || v == 0x31));
    }
    // Matchmaking: this player has loaded and waits for the others.
    state(0x1A); CHECK(active());
    image[0x15C34F0] = 1; CHECK(!active());
    image[0x15C34F0] = 0; CHECK(active());
    // The game's own frames draw occlusion queries in a match's loading screen; they do not end it.
    Gow3Loading::NoteOcclusionQuery(); CHECK(active());
    state(0x1F); CHECK(!active()); // the match runs
    // Private match: a guest that has said so, a host that waits.
    state(0x31); CHECK(active());
    image[0x15C341D] = 1; CHECK(!active());
    image[0x15C341D] = 0; image[0x15C341E] = 1; CHECK(!active());
    image[0x15C341E] = 0;
    // A load that never ends gives the limit back, the next one is lifted again.
    state(0x30); CHECK(active());
    CHECK(Gow3Loading::Lifted());
    now += 301 * s; CHECK(!active()); CHECK(!Gow3Loading::Lifted()); CHECK(!active());
    state(0x1F); CHECK(!active());
    state(0x30); CHECK(active());
    state(0x1F); CHECK(!active());
    // The campaign: the line of a world switch begins, the first game frame ends.
    now = std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1);
    CHECK(!Gow3Loading::Lifted());
    gow3gpu_loading_screen_begin(); CHECK(active()); CHECK(Gow3Loading::Lifted());
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    CHECK(active()); Gow3Loading::NoteOcclusionQuery(); CHECK(!active()); CHECK(!Gow3Loading::Lifted());
    std::puts("loading: ok");
}
// Stragglers Online changes on 2026-12-28. See CHANGES.md.
