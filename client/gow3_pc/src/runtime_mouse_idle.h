/* Stragglers 28 Dec 2026: whether the mouse turned the camera enough to be a player's input, for the game's rule about
 * players without input (runtime_mouselook.c). Two degrees within two seconds, start to end: a sensor's single counts
 * and its trembling back and forth stay below that. */
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t frame;
    int any;
    uint64_t since;
    float yaw, pitch;
} MouseIdleTurn;

enum { MOUSE_IDLE_WINDOW_MS = 2000, MOUSE_IDLE_DEGREES = 2 };

/* The turn a camera made in this game frame, in degrees. Two cameras turn by the same movement in a frame: the first
 * counts. Returns 1 when it adds up to an input. */
static inline int mouse_idle_turn(MouseIdleTurn *t, uint32_t frame, uint64_t now_ms, float yaw, float pitch) {
    if (t->any && t->frame == frame) return 0;
    if (!t->any || now_ms - t->since > MOUSE_IDLE_WINDOW_MS) {
        t->since = now_ms;
        t->yaw = t->pitch = 0.0f;
    }
    t->any = 1;
    t->frame = frame;
    t->yaw += yaw;
    t->pitch += pitch;
    if (!(t->yaw * t->yaw + t->pitch * t->pitch >= (float)(MOUSE_IDLE_DEGREES * MOUSE_IDLE_DEGREES))) return 0;
    t->since = now_ms;
    t->yaw = t->pitch = 0.0f;
    return 1;
}
// Stragglers Online changes on 2026-12-28. See CHANGES.md.
