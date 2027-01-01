/* Stragglers: why the game left a match by itself, one line for the log (runtime_why_left.c). The decision alone, for the
 * test (tests/test_why_left.c). */
#pragma once
#include "runtime_match_notes.h"
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int asked;      /* 0x151dc18: some rule said "leave" */
    int player;     /* 0x15c2b39: the idle rule or the player himself */
    int idle_rule;  /* 0x1598078: it was the idle rule */
    int silent;     /* 0x1598079: 20 s without a packet from the host */
    int full;       /* 0x15dee08 + 0x4d0: too many unconfirmed packets with everybody ("Windows Full") */
    int over;       /* 0x15dee08 + 0x124: the game gave the session up. Several places set it: 15 s after a round not everybody was
                       ready (0x378d46), 101 tries to remove players without a connection (0x3affa3), no network (0x3b2fae) */
    int alone;      /* no other player had a connection at the end */
    int server;     /* 0x15c2e40: the room server closed the room or the connection to it is gone */
    int invited;    /* 0x1a92110 + 0xb0 */
    int session;    /* 0x151dc30: in a room */
} WhyLeft;

/* What was true just before and at the moment of leaving. The game leaves the room first and tidies up on the way: by the time
 * the state changes the room is gone and the numbers are cleared, whatever the reason was. `session` is the one before. */
static inline WhyLeft why_left_both(const WhyLeft *before, const WhyLeft *now) {
    return (WhyLeft){.asked = before->asked | now->asked, .player = before->player | now->player, .idle_rule = before->idle_rule | now->idle_rule,
                     .silent = before->silent | now->silent, .full = before->full | now->full, .over = before->over | now->over,
                     .server = before->server | now->server, .invited = before->invited | now->invited, .session = before->session, .alone = before->alone};
}
static inline const char *why_left_reason(const WhyLeft *w) {
    if (w->server) return "the room server ended it";
    if (w->idle_rule) return "idle for 60 s";
    if (w->player) return "the player left through the menu";
    if (w->silent) return "nothing heard from the host for 20 s";
    if (w->full && w->asked) return "too many unconfirmed packets (Windows Full)";
    if (w->over && w->alone) return "nobody else had a connection any more";
    if (w->over) return "the game gave the session up, for example not everybody ready 15 s after a round";
    if (w->invited) return "an invitation was accepted";
    if (w->asked) return "not everybody ready 30 s after the start of a round, or the host is missing";
    if (!w->session) return "the room was gone";
    return "no known rule";
}

/* Whether this change of state is one to write about. The game may set "leave game" again while it is on its way out: once is enough. */
static inline int why_left_now(int before, int state) { return state == MATCH_LEAVE_GAME && before != MATCH_LEAVE_GAME; }

/* The last seconds of one number: `out` gets them with the oldest first, separated by spaces. "-" is a second without it.
 * Returns whether there was any. */
enum { WHY_LEFT_SECONDS = 10, WHY_LEFT_PLAYERS = 32 };
static inline int why_left_list(char *out, size_t size, const short *ring, unsigned next) {
    size_t n = 0;
    int seen = 0;
    out[0] = 0;
    for (unsigned i = 0; i < WHY_LEFT_SECONDS; ++i) {
        const short value = ring[(next + i) % WHY_LEFT_SECONDS];
        char one[8] = "-";
        size_t k = 1;
        if (value >= 0) {
            char digits[6];
            unsigned v = (unsigned)value;
            size_t d = 0;
            do digits[d++] = (char)('0' + v % 10); while (v /= 10);
            for (k = 0; d;) one[k++] = digits[--d];
            seen = 1;
        }
        if (n + k + 2 > size) break;
        if (n) out[n++] = ' ';
        for (size_t c = 0; c < k; ++c) out[n++] = one[c];
        out[n] = 0;
    }
    return seen;
}

/* probe.c, as for runtime_match_notes.c: 1 when the places can be read. Then `start` in the running game. */
int runtime_why_left_check(int (*readable)(uint64_t offset, uint64_t bytes));
void runtime_why_left_start(const unsigned char *image);
/* On the game's thread, for every new state (runtime_match_notes_state). */
void runtime_why_left_state(int state);
// Stragglers Online changes on 2026-12-30. See CHANGES.md.
