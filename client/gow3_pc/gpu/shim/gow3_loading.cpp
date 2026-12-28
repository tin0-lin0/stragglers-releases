// SPDX-License-Identifier: GPL-2.0-or-later
// gow3 26 Nov 2026: the frame limit lifted during the game's loading screens (gow3_loading.h).

#include "gow3_loading.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace Gow3Loading {
namespace {

std::atomic<int64_t> started_ns{0};        ///< the loading screen's start, 0: none
std::atomic<int64_t> last_occlusion_ns{0}; ///< the last game frame with an occlusion query
std::atomic<uint32_t> frames{0};

/// Queries recorded this long after the start can still belong to the frame before the load
/// (the draw pipe records a frame late).
constexpr int64_t Grace = 500'000'000;
/// A load that never shows a game frame again (an unknown screen) ends anyway.
constexpr int64_t Longest = 300'000'000'000;

// Stragglers: Factions matches (gow3_loading.h). Offsets in the program of update 1.11.
constexpr uint64_t SetState = 0x3AFCC0;     ///< the game's function that sets its network state
constexpr unsigned char SetStateCode[] = {0x48, 0x8D, 0x05, 0x75, 0x2E, 0x21, 0x01, 0x48,
                                          0x8D, 0x0D, 0xB2, 0xA7, 0x1B, 0x01, 0x89, 0x38};
constexpr uint64_t State = 0x15C2B3C;       ///< NET_SM_...
constexpr uint64_t SearchLoaded = 0x15C34F0; ///< matchmaking: this player has loaded and said so
constexpr uint64_t PrivateSaid = 0x15C341D;  ///< private match: a guest has loaded and said so
constexpr uint64_t PrivateWaits = 0x15C341E; ///< private match: the host has loaded and waits for the others
constexpr uint64_t NetStarts = 0x15DEE39;    ///< the game connects to the servers of Factions
constexpr uint64_t NetUp = 0x15DEE3A;        ///< it has: the menu of Factions and matches
constexpr uint64_t World = 0x1643D70;        ///< the worlds loaded: 2 Factions, 1 campaign, 0 neither
constexpr uint64_t NextWorld = 0x1643D98;    ///< the worlds wanted
std::atomic<const unsigned char*> game{nullptr};
std::atomic<int64_t> match_started_ns{0};
std::atomic<uint32_t> match_frames{0};
std::atomic<bool> match_over{false}; ///< this load took longer than Longest
bool factions_open = false;          ///< the present thread's own: the connection was up in this world
bool match_leaves = false;           ///< the present thread's own: the load now is the way out of Factions, not a match

template <typename T>
T Read(const unsigned char* image, uint64_t offset) {
    return *reinterpret_cast<const volatile T*>(image + offset);
}

/// Whether this player's game loads the level of a match now. Not while it waits for other players.
bool LoadsMatch() {
    const unsigned char* image = game.load(std::memory_order_acquire);
    if (!image) {
        return false;
    }
    switch (Read<int32_t>(image, State)) {
    case 0x1A: // NET_SM_LOAD_LEVEL
        return !Read<uint8_t>(image, SearchLoaded);
    case 0x2F: // NET_SM_CUSTOM_GAME_PRE_LOAD_SCREEN
    case 0x30: // NET_SM_CUSTOM_GAME_LOAD_SCREEN
        return true;
    case 0x31: // NET_SM_CUSTOM_GAME_LOAD_SCREEN_2
        return !Read<uint8_t>(image, PrivateSaid) && !Read<uint8_t>(image, PrivateWaits);
    default:
        return false;
    }
}

/// Whether the player has left Factions and the screen stays black. The game first finishes what it began to load at the
/// entry, a little with every frame. Counted from the entry these are about 2,100 frames (36 s at 60 FPS). Whoever leaves
/// as soon as the menu is there still has about 870 of them to wait for: 14.5 s at 60 FPS. Then the world changes.
bool LeavesFactions() {
    const unsigned char* image = game.load(std::memory_order_acquire);
    if (!image || Read<int32_t>(image, World) != 2 || Read<int32_t>(image, NextWorld) != 2 ||
        Read<uint8_t>(image, NetStarts)) {
        factions_open = false;
        return false;
    }
    if (Read<uint8_t>(image, NetUp)) {
        factions_open = true;
        return false;
    }
    return factions_open;
}

const char* What(bool leaves) {
    return leaves ? "Leaving Factions" : "Match loading";
}

int64_t Now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void End(int64_t since, int64_t now, const char* why) {
    if (started_ns.compare_exchange_strong(since, 0)) {
        std::printf("Loading screen: %.1f s, %u frames with the frame limit lifted; ended by %s\n",
                    (now - since) / 1e9, frames.exchange(0), why);
        std::fflush(stdout);
    }
}

} // namespace

bool Enabled() {
    static const bool enabled = [] {
        const char* env = std::getenv("GOW3_LOADING_UNCAP");
        return !(env && env[0] == '0');
    }();
    return enabled;
}

uint32_t FrameLimit() {
    static const uint32_t limit = [] {
        const char* env = std::getenv("GOW3_LOADING_FPS");
        const long value = env && *env ? std::strtol(env, nullptr, 10) : 0;
        return value > 0 ? uint32_t(value) : 0u;
    }();
    return limit;
}

/// Called by the present thread only.
static bool MatchActive(int64_t now_ns) {
    int64_t since = match_started_ns.load(std::memory_order_relaxed);
    const bool leaves = LeavesFactions();
    const bool loads = leaves || LoadsMatch();
    if (!loads || leaves != match_leaves) { // over, or straight from one to the other: each has its own 300 s
        match_over.store(false, std::memory_order_relaxed);
        if (since) {
            match_started_ns.store(0, std::memory_order_relaxed);
            std::printf("%s: %.1f s, %u frames with the frame limit lifted\n", What(match_leaves),
                        (now_ns - since) / 1e9, match_frames.exchange(0));
            std::fflush(stdout);
            since = 0;
        }
        match_leaves = leaves;
        if (!loads) {
            return false;
        }
    }
    if (match_over.load(std::memory_order_relaxed)) {
        return false;
    }
    if (!since) {
        match_frames.store(0, std::memory_order_relaxed);
        match_started_ns.store(now_ns, std::memory_order_relaxed);
        return true;
    }
    if (now_ns - since > Longest) {
        match_over.store(true, std::memory_order_relaxed);
        match_started_ns.store(0, std::memory_order_relaxed);
        std::printf("%s: the frame limit is back after 300 s, the game still loads\n", What(match_leaves));
        std::fflush(stdout);
        return false;
    }
    return true;
}

bool Active(int64_t now_ns) {
    if (MatchActive(now_ns)) {
        return true;
    }
    const int64_t since = started_ns.load(std::memory_order_acquire);
    if (!since) {
        return false;
    }
    if (last_occlusion_ns.load(std::memory_order_relaxed) > since + Grace) {
        End(since, now_ns, "a game frame");
        return false;
    }
    if (now_ns - since > Longest) {
        End(since, now_ns, "the 300 s limit");
        return false;
    }
    return true;
}

bool Lifted() {
    return started_ns.load(std::memory_order_relaxed) || match_started_ns.load(std::memory_order_relaxed);
}

void NoteOcclusionQuery() {
    if (started_ns.load(std::memory_order_relaxed)) {
        last_occlusion_ns.store(Now(), std::memory_order_relaxed);
    }
}

void NoteFrame() {
    if (match_started_ns.load(std::memory_order_relaxed)) {
        match_frames.fetch_add(1, std::memory_order_relaxed);
    }
    if (started_ns.load(std::memory_order_relaxed)) {
        frames.fetch_add(1, std::memory_order_relaxed);
    }
}

} // namespace Gow3Loading

extern "C" void gow3gpu_loading_screen_begin(void) {
    using namespace Gow3Loading;
    if (!Enabled()) {
        return;
    }
    int64_t none = 0;
    const int64_t now = Now();
    if (started_ns.compare_exchange_strong(none, now)) {
        frames.store(0, std::memory_order_relaxed);
        std::printf("Loading screen: world switch, frame limit lifted to %s until the next game "
                    "frame (GOW3_LOADING_UNCAP=0: kept)\n",
                    FrameLimit() ? std::to_string(FrameLimit()).c_str() : "the vblank");
        std::fflush(stdout);
    }
}

extern "C" void gow3gpu_loading_game_image(const unsigned char* image) {
    using namespace Gow3Loading;
    if (!Enabled() || std::memcmp(image + SetState, SetStateCode, sizeof(SetStateCode)) != 0) {
        return;
    }
    game.store(image, std::memory_order_release);
}
// Stragglers Online changes on 2026-12-28. See CHANGES.md.
