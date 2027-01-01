// SPDX-License-Identifier: GPL-2.0-or-later
/* Stragglers 29 Dec 2026: one line in the log when the game leaves a match by itself. Its own texts about it are switched
 * off in the released program, and "Leaving Game..." does not say why. Nothing is changed in the game, only read.
 *
 * While a match runs the game asks one function (0x376e40) whether to give up, and then goes to NET_SM_LEAVE_GAME (0x28).
 * At that moment the flags that led there are still set. Which place sets which flag (update 1.11):
 *   0x3b7593 idle for 60 s, 0x3b75e3 the pause menu, 0x378444 "Windows Full" (only the host, only in a public match, only when
 *   it is so with every player), 0x3b27a1 20 s of silence, 0x376c2c and 0x3775b5 30 s of waiting for everybody at the start of a
 *   round, 0x378d46 15 s after a round, 0x3affa3 nobody left with a connection, 0x3b0590 the room server.
 *
 * Once a second a thread notes how many packets each player has not confirmed yet; that is written only when we leave. Players
 * are numbers here, no names and no addresses.
 * GOW3_WHY_LEFT_TRACE=<file>, lab only: every sample, twenty a second. */
#include "runtime_match_notes.h"
#include "runtime_why_left.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

enum {
    STATE = 0x15c2b3c, SESSION = 0x151dc30, RULES = 0x15dee08, MATCH_KIND = RULES + 0x138, LIMIT = RULES + 0x158,
    GAME = 0x15d5d40 + 0x57a8, /* three numbers of the match: where it is between start, round and results */
    CLOCK = 0x15c2aa0,         /* -> +0x10, 300 a second */
    NET_CLOCK = 0x1524a70 + 0x18, /* -> +0x130, 300 a second */
    IDLE = 0x1598070,
    CONNECTIONS = 0x1524840,   /* -> 32 of 0x260 bytes from +0x10 on. +0x2c in use, +0x60 port, +0x68 its number; the channel is at +0x70: */
    SENT = 0x78, CONFIRMED = 0x88, HEARD = 0x118, /* the last number sent, the last one confirmed, when it last heard from him */
};
static const struct { uint64_t offset, bytes; } places[] = {
    {STATE, 4}, {SESSION, 0x1aa0}, {RULES, 0x4d4}, {GAME, 12}, {CLOCK, 8}, {NET_CLOCK, 8}, {IDLE, 12}, {CONNECTIONS, 8},
    {0x151dc18, 1}, {0x15c2b39, 1}, {0x15c2e40, 1}, {0x1a92110 + 0xb0, 1}};

static const unsigned char *image;
static int checked;
static struct {
    WhyLeft why;
    int before, host, public_match, limit, game[3], players;
    float idle, seconds;
    short open[WHY_LEFT_PLAYERS], quiet[WHY_LEFT_PLAYERS]; /* unconfirmed packets; tenths of a second since we last heard */
} leaving;
/* The match as the thread last saw it running, at most 50 ms before we leave. Two, so that one is always complete. */
typedef struct {
    WhyLeft why;
    int host, public_match, limit, game[3], players;
    short open[WHY_LEFT_PLAYERS], quiet[WHY_LEFT_PLAYERS];
} Seen;
static Seen seen[2];
static int newest = -1; /* release: this one is complete. -1: no match ran */
static int left; /* release: `leaving` is complete. The thread takes it */
static uint64_t began;

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
static uint32_t word(uint64_t offset) { return __atomic_load_n((const uint32_t *)(image + offset), __ATOMIC_RELAXED); }
static uint64_t pointer(uint64_t offset) { return __atomic_load_n((const uint64_t *)(image + offset), __ATOMIC_RELAXED); }
static int flag(uint64_t offset) { return __atomic_load_n(image + offset, __ATOMIC_RELAXED) != 0; }

/* From the game's heap: a wrong address gives 0 instead of a fault. */
static int copy(uint64_t address, void *out, size_t size) {
    if (address < 0x10000) return 0;
#ifdef _WIN32
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void *)(uintptr_t)address, out, size, &got) && got == size;
#else
    memcpy(out, (const void *)(uintptr_t)address, size);
    return 1;
#endif
}

/* Unconfirmed packets for every connection in use, -1 for the others. Returns how many are in use. */
static int count_open(unsigned char *all, short *open, short *quiet) {
    int n = 0;
    for (int i = 0; i < WHY_LEFT_PLAYERS; ++i) open[i] = quiet[i] = -1;
    const uint64_t list = pointer(CONNECTIONS);
    if (!list || !copy(list + 0x10, all, WHY_LEFT_PLAYERS * 0x260)) return 0;
    uint32_t ticks = 0;
    copy(pointer(NET_CLOCK) + 0x130, &ticks, 4);
    for (int i = 0; i < WHY_LEFT_PLAYERS; ++i) {
        const unsigned char *const c = all + i * 0x260;
        uint32_t sent, confirmed, number;
        uint16_t port;
        float heard;
        memcpy(&sent, c + SENT, 4); memcpy(&confirmed, c + CONFIRMED, 4); memcpy(&number, c + 0x68, 4);
        memcpy(&port, c + 0x60, 2); memcpy(&heard, c + HEARD, 4);
        if (!c[0x2c] || !number || !port) continue;
        const uint32_t difference = sent - confirmed;
        open[i] = (short)(difference < 9999 ? difference : 9999);
        ++n;
        if (ticks && heard > 0) {
            const float tenths = ((float)ticks / 300 - heard) * 10;
            quiet[i] = (short)(tenths < 0 ? 0 : tenths > 9999 ? 9999 : tenths);
        }
    }
    return n;
}

static WhyLeft flags(void) {
    return (WhyLeft){.asked = flag(0x151dc18), .player = flag(0x15c2b39), .idle_rule = flag(0x1598078), .silent = flag(0x1598079),
                     .full = flag(RULES + 0x4d0), .over = flag(RULES + 0x124), .server = flag(0x15c2e40),
                     .invited = flag(0x1a92110 + 0xb0), .session = flag(SESSION + 0xc8) && pointer(SESSION + 0x18)};
}

void runtime_why_left_state(int state) {
    static int before;
    if (!image) return;
    const int last = before;
    before = state;
    if (state == MATCH_UPDATE && last != MATCH_RESET && last != MATCH_ROUND_RESULTS) __atomic_store_n(&began, now_ms(), __ATOMIC_RELAXED);
    if (!why_left_now(last, state) || __atomic_load_n(&left, __ATOMIC_ACQUIRE)) return;
    const int last_seen = __atomic_load_n(&newest, __ATOMIC_ACQUIRE);
    const WhyLeft now = flags();
    static const Seen nothing;
    if (last_seen < 0 && !now.asked) return; /* out of the search or a lobby: no match ran, and no rule asked */
    const Seen *const s = last_seen < 0 ? &nothing : &seen[last_seen];
    leaving.why = why_left_both(&s->why, &now);
    leaving.before = last;
    leaving.host = s->host;
    leaving.public_match = s->public_match;
    leaving.limit = s->limit;
    for (int i = 0; i < 3; ++i) leaving.game[i] = s->game[i];
    leaving.players = s->players;
    memcpy(leaving.open, s->open, sizeof leaving.open);
    memcpy(leaving.quiet, s->quiet, sizeof leaving.quiet);
    const uint32_t idle = word(IDLE);
    memcpy(&leaving.idle, &idle, 4);
    const uint64_t start = __atomic_load_n(&began, __ATOMIC_RELAXED);
    leaving.seconds = start ? (float)(now_ms() - start) / 1000 : 0;
    __atomic_store_n(&left, 1, __ATOMIC_RELEASE);
}

static void write_it(short open[WHY_LEFT_PLAYERS][WHY_LEFT_SECONDS], unsigned next, uint32_t stood_still) {
    printf("Why left: %s | %s, %s match, %.0f s in, state before %#x, game %d/%d/%d | other players %d, limit %d, idle %.1f s, "
           "our game stood still for %u ms at most | flags %d%d%d%d%d%d%d%d%d\n",
           why_left_reason(&leaving.why), leaving.host ? "host" : "guest", leaving.public_match ? "public" : "private",
           (double)leaving.seconds, (unsigned)leaving.before, leaving.game[0], leaving.game[1], leaving.game[2], leaving.players,
           leaving.limit, (double)leaving.idle, stood_still, leaving.why.asked, leaving.why.player, leaving.why.idle_rule,
           leaving.why.silent, leaving.why.full, leaving.why.over, leaving.why.server, leaving.why.invited, leaving.why.session);
    for (int i = 0, player = 0; i < WHY_LEFT_PLAYERS; ++i) {
        char list[80];
        const int before = why_left_list(list, sizeof list, open[i], next);
        if (!before && leaving.open[i] < 0) continue;
        printf("Why left: player %d, unconfirmed packets second by second: %s, now %d, last heard %.1f s ago\n", ++player, list,
               leaving.open[i], leaving.quiet[i] < 0 ? -1.0 : leaving.quiet[i] / 10.0);
    }
    fflush(stdout);
}

static void *watch(void *unused) {
    (void)unused;
    static short open[WHY_LEFT_PLAYERS][WHY_LEFT_SECONDS];
    static unsigned char all[WHY_LEFT_PLAYERS * 0x260];
    memset(open, 0xff, sizeof open);
    unsigned next = 0, still[WHY_LEFT_SECONDS] = {0};
    uint64_t second = 0, moved = now_ms();
    uint32_t clock = 0;
    const char *const path = getenv("GOW3_WHY_LEFT_TRACE");
    FILE *const trace = path && *path ? fopen(path, "a") : NULL;
    for (;;) {
        nanosleep(&(struct timespec){0, 50000000}, NULL);
        const uint64_t now = now_ms();
        uint32_t ticks = clock;
        copy(pointer(CLOCK) + 0x10, &ticks, 4);
        if (ticks != clock) { clock = ticks; moved = now; }
        else if (now - moved > still[next]) still[next] = (unsigned)(now - moved);
        if (__atomic_load_n(&left, __ATOMIC_ACQUIRE)) {
            unsigned most = 0;
            for (int i = 0; i < WHY_LEFT_SECONDS; ++i) if (still[i] > most) most = still[i];
            write_it(open, next, most);
            memset(open, 0xff, sizeof open);
            __atomic_store_n(&newest, -1, __ATOMIC_RELEASE);
            __atomic_store_n(&left, 0, __ATOMIC_RELEASE);
        }
        const int state = (int)word(STATE), playing = state == MATCH_UPDATE || state == MATCH_RESET || state == MATCH_ROUND_RESULTS;
        short sample[WHY_LEFT_PLAYERS], quiet[WHY_LEFT_PLAYERS];
        memset(sample, 0xff, sizeof sample);
        memset(quiet, 0xff, sizeof quiet);
        if (playing) {
            const int players = count_open(all, sample, quiet), next_seen = __atomic_load_n(&newest, __ATOMIC_RELAXED) == 0;
            Seen *const s = &seen[next_seen];
            const WhyLeft why = flags();
            if (why.session) { /* once the room is gone the game is on its way out: what counts is from before */
                *s = (Seen){.why = why, .host = word(SESSION + 0x1a94) == word(SESSION + 0x1a98), .public_match = word(MATCH_KIND) != 0,
                            .limit = (int)word(LIMIT), .game = {(int)word(GAME), (int)word(GAME + 4), (int)word(GAME + 8)}, .players = players};
                s->why.alone = !players;
                /* The game notes "full" once a frame; the numbers say it too. */
                int least = 9999;
                for (int i = 0; i < WHY_LEFT_PLAYERS; ++i) if (sample[i] >= 0 && sample[i] < least) least = sample[i];
                if (players && s->host && s->public_match && least >= s->limit) s->why.full = 1; /* one more by the next look */
                memcpy(s->open, sample, sizeof sample);
                memcpy(s->quiet, quiet, sizeof quiet);
                __atomic_store_n(&newest, next_seen, __ATOMIC_RELEASE);
            }
        }
        else if (state != MATCH_LEAVE_GAME) __atomic_store_n(&newest, -1, __ATOMIC_RELEASE); /* it ended regularly */
        if (trace && playing) {
            struct timespec wall;
            clock_gettime(CLOCK_REALTIME, &wall);
            fprintf(trace, "%lld.%03ld %x %d %u %d/%d/%d", (long long)wall.tv_sec, wall.tv_nsec / 1000000, (unsigned)state,
                    word(SESSION + 0x1a94) == word(SESSION + 0x1a98), ticks, (int)word(GAME), (int)word(GAME + 4), (int)word(GAME + 8));
            for (int i = 0; i < WHY_LEFT_PLAYERS; ++i) if (sample[i] >= 0) fprintf(trace, " %d:%d:%d", i, sample[i], quiet[i]);
            fputc('\n', trace);
            fflush(trace);
        }
        if (now - second < 1000) continue;
        second = now;
        for (int i = 0; i < WHY_LEFT_PLAYERS; ++i) open[i][next] = sample[i];
        next = (next + 1) % WHY_LEFT_SECONDS;
        still[next] = 0;
    }
    return NULL;
}

int runtime_why_left_check(int (*readable)(uint64_t offset, uint64_t bytes)) {
    if (!runtime_match_notes_checked()) return 0; /* the same program and the same hook */
    for (unsigned i = 0; i < sizeof places / sizeof places[0]; ++i)
        if (!readable(places[i].offset, places[i].bytes)) {
            printf("Why left: %#llx is not readable, no line\n", (unsigned long long)places[i].offset);
            return 0;
        }
    return checked = 1;
}

void runtime_why_left_start(const unsigned char *base) {
    if (!checked) return;
    image = base;
    pthread_t thread;
    if (pthread_create(&thread, NULL, watch, NULL)) { image = NULL; return; }
    pthread_detach(thread);
    puts("Why left: one line when the game leaves a match by itself");
}
// Stragglers Online changes on 2026-12-30. See CHANGES.md.
