/* Stragglers: how long a host waits for players whose connection stalls (runtime_host_patience.c). */
#pragma once
#include <stdint.h>

enum { PATIENCE_GAME = 17, PATIENCE_OURS = 30 };
/* What the number should be now: ours in a running public match, the game's own otherwise. Any other number is not ours to
 * change and stays. */
static inline int host_patience(int now, int playing, int public_match) {
    if (now != PATIENCE_GAME && now != PATIENCE_OURS) return now;
    return playing && public_match ? PATIENCE_OURS : PATIENCE_GAME;
}

/* probe.c, before the hooks change the code: 1 when the game's code is the known one and GOW3_HOST_PATIENCE is not 0. */
int runtime_host_patience_check(const unsigned char *image, int (*readable)(uint64_t offset, uint64_t bytes));
void runtime_host_patience_start(unsigned char *image);
/* On the game's thread, for every new state (runtime_match_notes_state). */
void runtime_host_patience_state(int state);
// Stragglers Online changes on 2026-12-30. See CHANGES.md.
