// Stragglers: when the end of a frame may go on without its two late results (GOW3_LATE_RESULTS,
// Rasterizer::ReadBackEopResults), and when it waits for them again because a limit paces the game.
//
// Below the limit the early fence keeps the GPU fed: more even frames. At a limit it gains nothing. The game only
// reads the controller sooner and the finished picture waits longer for its turn: about 18 ms more delay at 15 and
// 20 FPS on a laptop with integrated graphics (27 Dec 2026). So the results are waited for while a limit is held,
// whoever holds it: our frame limit, VSync, or a limit of the driver or of the Steam Deck's own system.
#pragma once
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace Gow3LateResults {

enum class Mode { Off, Auto, Always };

/// GOW3_LATE_RESULTS: 1 = late, but not while a limit is held; always = also then (tests); else off.
inline Mode GetMode() {
    static const Mode mode = [] {
        const char* env = std::getenv("GOW3_LATE_RESULTS");
        const std::string_view value{env ? env : ""};
        return value == "1" ? Mode::Auto : value == "always" ? Mode::Always : Mode::Off;
    }();
    return mode;
}

/// Written by the present thread (HoldSwitch), read by the GPU command thread for each new readback. A readback
/// keeps what it was queued with (PendingReadback::gates_fences), so a change never touches one already waiting.
inline std::atomic<bool> wait_at_limit{false};

inline bool Active() {
    const Mode mode = GetMode();
    return mode == Mode::Always || (mode == Mode::Auto && !wait_at_limit.load(std::memory_order_relaxed));
}

/// Decides from each presented game frame whether to wait for the results. Slow to start waiting, quick to stop:
/// the limit may be held only because the results are late. That cannot be seen beforehand, so it is tried. If the
/// frames then miss their turn, the results are late again and the next try comes later each time, after a minute at
/// most: a game just below its limit would try all the time otherwise. After a loading screen it starts afresh.
class HoldSwitch {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto HoldFirst = std::chrono::seconds(2);   ///< held without a miss before waiting starts
    static constexpr auto Gap = std::chrono::milliseconds(500);  ///< a loading screen says nothing
    static constexpr auto GoodTry = std::chrono::seconds(20);    ///< a try this long was right
    static constexpr auto FirstPause = std::chrono::seconds(10); ///< before the next try, doubled up to MaxPause
    static constexpr auto MaxPause = std::chrono::seconds(60);
    static constexpr auto RealLoad = std::chrono::milliseconds(500);
    static constexpr int Window = 30, MaxMisses = 3;             ///< a single long frame is one or two misses

    /// Whether a frame was ready for its turn. `late`: how long after its turn it was taken. Turns lag behind by up to
    /// one `period` after a long frame (PresentThread's next_flip), so the frames after it can catch up. While waiting,
    /// only what is beyond that counts: that time is lost, and a game slower than the limit loses some with every
    /// frame. On a Steam Deck at 30 FPS one frame of 71 ms and uneven ones after it ended a try, with nothing lost.
    /// Before waiting starts it is stricter: a quarter of a frame, except for frames that catch up.
    bool Ready(Clock::duration late, Clock::duration period) {
        const bool ready = waiting ? late <= 2 * period : late <= period / 4 || late < last_late;
        last_late = late;
        return ready;
    }

    /// `held`: the frame was ready for its turn. Returns whether to wait for the results.
    bool Update(bool held, Clock::time_point now) {
        const bool gap = now - last > Gap;
        last = now;
        if (gap) {
            held_since = now;
            misses = 0;
            return waiting;
        }
        if (!waiting) {
            if (!held) {
                held_since = now;
            } else if (now - held_since >= HoldFirst && now >= next_try) {
                waiting = true;
                waiting_since = now;
                misses = 0;
            }
            return waiting;
        }
        misses = ((misses << 1) | (held ? 0u : 1u)) & ((1u << Window) - 1);
        if (std::popcount(misses) >= MaxMisses) {
            waiting = false;
            held_since = now;
            pause = pause == std::chrono::seconds(0) || now - waiting_since >= GoodTry
                        ? std::chrono::seconds(FirstPause)
                        : std::min<std::chrono::seconds>(pause * 2, MaxPause);
            next_try = now + pause;
        }
        return waiting;
    }

    /// While a loading screen is up (gow3_loading.h), with or without a frame: it says nothing about the limit. The
    /// scene after it is a new one, unless the mark was only there for a moment.
    bool Loading(Clock::time_point now) {
        if (now - loading_last > Gap) {
            loading_since = now;
        }
        loading_last = last = held_since = now;
        if (now - loading_since >= RealLoad) {
            next_try = now;
            pause = {};
        }
        return waiting = false;
    }

private:
    Clock::time_point last{}, held_since{}, waiting_since{}, next_try{}, loading_since{}, loading_last{};
    Clock::duration last_late{};
    std::chrono::seconds pause{0};
    std::uint32_t misses = 0;
    bool waiting = false;
};

} // namespace Gow3LateResults
// Stragglers Online changes on 2026-12-28. See CHANGES.md.
