/* When a match note is shown (src/runtime_match_notes.h). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include "../src/runtime_match_notes.h"

static MatchNotes n;
static uint64_t now = 1000;
static int seconds;
static int step(int state, int session, int host, float idle, int lost) {
    const MatchView v = {.state = state, .session = session, .host = host, .public_match = 1, .idle = idle, .server_lost = lost};
    return match_note(&n, &v, now += 100, &seconds);
}
static void play(int host) {
    n = (MatchNotes){0};
    assert(step(0x1a, 1, host, 0, 0) == NOTE_NONE);
    for (int i = 0; i < 20; ++i) assert(step(MATCH_UPDATE, 1, host, 1.0f + i / 10.0f, 0) == NOTE_NONE);
}

int main(void) {
    /* The host is gone: his session goes first, then the state. For 18 seconds, once. */
    play(0);
    assert(step(MATCH_UPDATE, 0, 1, 3, 0) == NOTE_NONE);
    assert(step(MATCH_SERVER_LOBBY, 0, 1, 3, 0) == NOTE_HOST_LEFT);
    int shown = 1;
    for (int i = 0; i < 600; ++i) shown += step(i < 200 ? MATCH_SERVER_LOBBY : 0x7, 0, 1, 3, 0) == NOTE_HOST_LEFT;
    assert(shown == 180);
    /* A regular end, between rounds, own departure, sent out as idle: nothing. */
    play(0);
    assert(!step(MATCH_ROUND_RESULTS, 1, 0, 3, 0) && !step(MATCH_RESET, 1, 0, 3, 0) && !step(MATCH_UPDATE, 1, 0, 3, 0));
    assert(!step(0x22, 1, 0, 3, 0) && !step(MATCH_CLIENT_LOBBY, 1, 0, 3, 0));
    play(0);
    assert(!step(0x28, 0, 1, 3, 0) && !step(0x13, 0, 1, 3, 0) && !step(MATCH_SERVER_LOBBY, 0, 1, 3, 0));
    /* We left, or it ended regularly, and nobody saw the steps in between: the hook did. The next host who goes counts. */
    play(0);
    MatchView w = {.state = MATCH_SERVER_LOBBY, .left = 1};
    assert(!match_note(&n, &w, now += 100, &seconds));
    play(0);
    assert(step(MATCH_SERVER_LOBBY, 0, 1, 3, 0) == NOTE_HOST_LEFT);
    /* We are the host ourselves, or our own connection broke: nothing. */
    play(1);
    assert(!step(MATCH_SERVER_LOBBY, 0, 1, 3, 0));
    play(0);
    assert(!step(MATCH_SERVER_LOBBY, 0, 1, 3, 1));
    /* A new match takes the line away. */
    play(0);
    assert(step(MATCH_SERVER_LOBBY, 0, 1, 3, 0) == NOTE_HOST_LEFT && !step(MATCH_UPDATE, 1, 0, 0, 0));

    /* Idle: from 45 to 60 seconds, gone with the next input; the host learns more. */
    play(0);
    assert(!step(MATCH_UPDATE, 1, 0, 44.9f, 0) && step(MATCH_UPDATE, 1, 0, 45.0f, 0) == NOTE_IDLE && seconds == 15);
    assert(step(MATCH_UPDATE, 1, 0, 59.9f, 0) == NOTE_IDLE && seconds == 1 && !step(MATCH_UPDATE, 1, 0, 0, 0));
    assert(step(MATCH_UPDATE, 1, 1, 50, 0) == NOTE_IDLE_HOST && !step(0x28, 1, 1, 60.1f, 0));
    /* The counter stands still (dead, watching): not for long. */
    play(0);
    shown = 0;
    for (int i = 0; i < 100; ++i) shown += step(MATCH_UPDATE, 1, 0, 50, 0) == NOTE_IDLE;
    assert(shown <= 11);
    /* A private match or the campaign: never. */
    const MatchView v = {.state = MATCH_UPDATE, .session = 1, .idle = 50};
    n = (MatchNotes){0};
    assert(!match_note(&n, &v, now += 100, &seconds));
    puts("match notes: ok");
    return 0;
}
// Stragglers Online changes on 2026-12-29. See CHANGES.md.
