// When the end of a frame waits for its late results (gow3_late_results.h).
#include <cassert>
#include <cstdio>
#include <string>
#include "gow3_late_results.h"

using Gow3LateResults::HoldSwitch;
using namespace std::chrono_literals;

struct Game {
    HoldSwitch hold;
    HoldSwitch::Clock::time_point now{1h};
    bool wait = false;
    int changes = 0, missed = 0;
    void Frame(bool held, std::chrono::microseconds time = 16667us) {
        now += time;
        const bool next = hold.Update(held, now);
        changes += next != wait;
        missed += !held;
        wait = next;
    }
    /// Plays for `time`. The limit is held with late results, and without them as `alone` says.
    void Play(std::chrono::seconds time, bool late, bool alone) {
        for (const auto end = now + time; now < end;) Frame(wait ? alone : late);
    }
};

int main() {
    { // Held either way: one change after two seconds, then never again.
        Game g;
        g.Play(1s, true, true);
        assert(!g.wait);
        g.Play(3600s, true, true);
        assert(g.wait && g.changes == 1);
    }
    { // Never held: the results stay late.
        Game g;
        g.Play(3600s, false, false);
        assert(!g.wait && g.changes == 0);
    }
    { // Held only because the results are late: a few short tries, rarer each time.
        Game g;
        g.Play(3600s, true, false);
        std::printf("held only by late results: %d changes, %d missed frames in an hour\n", g.changes, g.missed);
        assert(g.changes <= 126 && g.missed <= 3 * 63);
    }
    { // One long frame does not end the wait. Leaving the limit does, within three frames.
        Game g;
        g.Play(10s, true, true);
        assert(g.wait);
        for (int i = 0; i < 100; ++i) {
            g.Frame(false, 40ms);
            for (int k = 0; k < 40; ++k) g.Frame(true);
        }
        assert(g.wait && g.changes == 1);
        g.Frame(false), g.Frame(false);
        assert(g.wait);
        g.Frame(false);
        assert(!g.wait);
    }
    { // A loading screen is no miss, and what was held before it does not count afterwards.
        Game g;
        g.Play(10s, true, true);
        for (int i = 0; i < 10; ++i) g.Frame(false, 900ms);
        assert(g.wait && g.changes == 1);
        Game h;
        for (int i = 0; i < 119; ++i) h.Frame(true, 10ms);
        h.Frame(true, 5s);
        h.Play(1s, true, true);
        assert(!h.wait);
    }
    { // A long good try, a heavy fight of ten seconds, then calm again: back after two seconds.
        Game g;
        g.Play(90s, true, true);
        g.Play(10s, false, false);
        assert(!g.wait);
        g.Play(3s, true, true);
        assert(g.wait);
    }
    for (const auto period : {33333us, 16667us, 8333us}) { // Menus, a loading screen, a steady match.
        const auto play = [&](Game& g, std::chrono::seconds time, int miss) { // every `miss`th frame is late, 0: none
            int i = 0;
            for (const auto end = g.now + time; g.now < end; ++i) g.Frame(!miss || i % miss, period);
        };
        Game g;
        play(g, 10s, 0);
        assert(g.wait);
        const auto load = [&](Game& g, std::chrono::seconds time) { // a loading screen, its frames come as they like
            for (const auto end = g.now + time; g.now < end;) {
                g.now += 7ms;
                g.changes += g.wait;
                g.wait = g.hold.Loading(g.now);
            }
        };
        play(g, 2s, 2); // the menu stutters before the loading screen comes
        assert(!g.wait);
        load(g, 5s);
        assert(!g.wait);
        play(g, 3s, 0); // the match begins
        assert(g.wait);
        const int changes = g.changes;
        play(g, 600s, 0);
        assert(g.wait && g.changes == changes);

        Game h; // in the menus only late results hold the limit: a long pause, which only loading ends
        for (const auto end = h.now + 100s; h.now < end;) h.Frame(!h.wait, period);
        assert(!h.wait);
        play(h, 5s, 3);
        play(h, 3s, 0);
        assert(!h.wait);
        load(h, 2s);
        play(h, 3s, 0);
        assert(h.wait);

        Game m; // the mark of a loading screen for a moment only, again and again: the pause stays
        for (int k = 0; k < 14; ++k) {
            for (const auto end = m.now + 3s; m.now < end;) m.Frame(!m.wait, period);
            m.wait = m.hold.Loading(m.now += 10ms);
        }
        std::printf("loading marks of a moment: %d changes in 42 seconds\n", m.changes);
        std::fflush(stdout);
        assert(m.changes <= 8); // three tries, or four if a mark meets one; 28 changes if each mark dropped the pause

        Game f; // after failed tries: 10, 20, 40, then 60 seconds, never longer
        HoldSwitch::Clock::time_point stopped = f.now;
        std::string pauses;
        for (int tries = 0; tries < 6;) {
            const bool was = f.wait;
            f.Frame(!f.wait, period);
            if (f.wait && !was) pauses += std::to_string((f.now - stopped + 500ms) / 1s) + ' ';
            if (!f.wait && was) stopped = f.now, ++tries;
        }
        assert(pauses == "2 10 20 40 60 60 ");
    }
    // The present thread's turns (PresentThread): a frame made in `time` waits for its turn or is late for it.
    struct Turns {
        HoldSwitch hold;
        HoldSwitch::Clock::time_point now{1h}, next = now;
        bool wait = false;
        void Frame(std::chrono::microseconds period, std::chrono::microseconds time, std::chrono::microseconds wake = 300us) {
            const auto made = now + time;
            now = std::max(made, next + wake);
            wait = hold.Update(hold.Ready(now - next, period), now);
            next = std::max(next + period, now - period);
        }
    };
    { // Steam Deck, 30 FPS with room to spare: one frame of 71 ms while turning, then uneven ones, then steady again.
        Turns t;
        for (int i = 0; i < 300; ++i) t.Frame(33333us, 24ms);
        assert(t.wait);
        for (int k = 0; k < 20; ++k) {
            t.Frame(33333us, 71ms);
            for (int i = 0; i < 40; ++i) {
                assert(t.wait);
                t.Frame(33333us, i % 2 ? 24ms : 36ms);
            }
            for (int i = 0; i < 60; ++i) {
                assert(t.wait);
                t.Frame(33333us, 24ms);
            }
        }
        // Always a tenth too slow is something else: late again within a second.
        const auto slow = t.now;
        while (t.wait) t.Frame(33333us, 36700us);
        assert(t.now - slow < 1s);
    }
    for (const auto period : {16667us, 25000us, 8333us, 33333us}) {
        { // Fast enough, with a late timer (1.5 ms) as well. A long frame now and then does not end the wait, also
          // for a game that is only a tenth faster than the limit and catches up slowly.
            Turns t;
            for (int i = 0; i < 20000; ++i) {
                t.Frame(period, i % 600 == 599 ? 3 * period : period * 9 / 10, 1500us);
                assert(i < 1000 || t.wait);
            }
        }
        { // Slower than the limit by three hundredths, unevenly: never held.
            Turns t;
            for (int i = 0; i < 20000; ++i) {
                t.Frame(period, period * (i * 7919 % 21 + 93) / 100); // 93 to 113 %
                assert(i < 200 || !t.wait);
            }
        }
        { // Held, then a heavy fight: late again within half a second.
            Turns t;
            for (int i = 0; i < 1000; ++i) t.Frame(period, period / 2);
            assert(t.wait);
            const auto fight = t.now;
            while (t.wait) t.Frame(period, period * 13 / 10);
            assert(t.now - fight < 500ms);
        }
    }
    for (const auto period : {33333us, 16667us, 8333us}) { // Just below the limit for five minutes.
        const auto changes = [&](auto time) {
            Turns t;
            int n = 0;
            const auto end = t.now + 300s;
            for (int i = 0; t.now < end; ++i) {
                const bool was = t.wait;
                t.Frame(period, time(i, t.wait));
                n += t.wait != was;
            }
            return n;
        };
        const auto part = [&](int percent) { return period * percent / 100; };
        const int evenly = changes([&](int i, bool) { return part(i * 7919 % 21 + 92); });                     // 92 to 112 %
        const int in_turn = changes([&](int i, bool) { return part(i * period / 3s % 2 ? 109 : 95); });        // 3 s each
        const int waiting = changes([&](int, bool wait) { return part(wait ? 103 : 98); });                    // only late results hold it
        std::printf("just below the limit, %lld us, changes in five minutes: evenly %d, in turn %d, only while waiting %d\n",
                    static_cast<long long>(period.count()), evenly, in_turn, waiting);
        assert(evenly == 0 && in_turn <= 16 && waiting <= 16);
    }
    { // No limit any more (the caller then says not held): not stuck in waiting.
        Game g;
        g.Play(10s, true, true);
        assert(g.wait);
        g.Play(1s, false, false);
        assert(!g.wait);
    }
    std::puts("late results: ok");
}
// Stragglers Online changes on 2026-12-28. See CHANGES.md.
