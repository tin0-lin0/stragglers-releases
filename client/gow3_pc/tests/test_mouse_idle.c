/* The mouse as a player's input for the game's rule about players without input (src/runtime_mouse_idle.h). */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "../src/runtime_mouse_idle.h"

int main(void) {
    const float count = 0.0011f * 57.29578f; /* degrees per mouse count at sensitivity 1 */
    MouseIdleTurn t = {0};
    uint32_t frame = 100;
    uint64_t now = 5000;

    /* A real look: 40 counts in one frame, then again. */
    assert(mouse_idle_turn(&t, ++frame, now += 16, 40 * count, 0.0f) == 1);
    assert(mouse_idle_turn(&t, ++frame, now += 16, 0.0f, -40 * count) == 1);

    /* Slowly, 1 count per frame at 60 FPS: an input within two seconds. */
    int inputs = 0;
    for (int i = 0; i < 120; ++i) inputs += mouse_idle_turn(&t, ++frame, now += 16, count, 0.0f);
    assert(inputs >= 1);

    /* Trembling between two counts and a single stray count a second, for ten minutes each: none. */
    t = (MouseIdleTurn){0};
    for (int i = 0; i < 36000; ++i) assert(!mouse_idle_turn(&t, ++frame, now += 16, (i & 1) ? count : -count, 0.0f));
    for (int i = 0; i < 600; ++i) assert(!mouse_idle_turn(&t, ++frame, now += 1000, count, count));

    /* Two cameras in one frame count once: 1.5 degrees each are no input. */
    t = (MouseIdleTurn){0};
    ++frame;
    assert(!mouse_idle_turn(&t, frame, now += 16, 1.5f, 0.0f));
    assert(!mouse_idle_turn(&t, frame, now, 1.5f, 0.0f));
    assert(mouse_idle_turn(&t, ++frame, now += 16, 1.5f, 0.0f) == 1);

    /* A turn that is not a number is no input. */
    t = (MouseIdleTurn){0};
    assert(!mouse_idle_turn(&t, ++frame, now += 16, NAN, 0.0f));
    puts("mouse idle: ok");
    return 0;
}
// Stragglers Online changes on 2026-12-28. See CHANGES.md.
