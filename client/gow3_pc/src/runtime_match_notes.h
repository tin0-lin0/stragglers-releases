/* Stragglers 29 Dec 2026: two things the game does without a word (runtime_match_notes.c). The decision alone, for the
 * test (tests/test_match_notes.c). */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* The game's own state numbers (0x3afcc0 sets them together with their names). */
enum {
    MATCH_SERVER_LOBBY = 0x11, /* NET_SM_SERVER_LOBBY */
    MATCH_CLIENT_LOBBY = 0x12, /* NET_SM_CLIENT_LOBBY */
    MATCH_UPDATE = 0x1f,       /* NET_SM_UPDATE: a match is running */
    MATCH_RESET = 0x20,        /* NET_SM_RESET */
    MATCH_RESULTS = 0x22,      /* NET_SM_RESULTS: the regular end */
    MATCH_ROUND_RESULTS = 0x23,/* NET_SM_ROUND_RESULTS */
    MATCH_LEAVE_GAME = 0x28,   /* NET_SM_LEAVE_GAME: we go ourselves */
};
enum { NOTE_NONE, NOTE_HOST_LEFT, NOTE_IDLE, NOTE_IDLE_HOST };
enum {
    NOTE_HOST_LEFT_MS = 18000, /* about eight seconds of black, then ten in the menu */
    NOTE_SERVER_LOST_MS = 15000,
    NOTE_IDLE_FROM = 45,
    NOTE_IDLE_LIMIT = 60,      /* the game's own */
    NOTE_IDLE_STILL_MS = 1000,
};

typedef struct {
    int state;
    int session;       /* a match session is up; whether we host it is only known then */
    int host;
    int public_match;  /* the game's rule for idle players applies */
    float idle;        /* seconds, the game's counter */
    int server_lost;   /* our own connection to the server ended a moment ago */
    int left;          /* since the match last ran we left it ourselves, or it ended regularly */
} MatchView;
typedef struct {
    int playing, guest;
    uint64_t host_left; /* when, 0: not */
    float idle;
    uint64_t idle_moved;
} MatchNotes;

/* What to say now. A match that ends regularly goes through a results page, and who leaves or is sent out goes another
 * way: from the running match straight back to the lobby is what remains when the host is gone. `seconds`: until the game
 * sends an idle player out. */
static inline int match_note(MatchNotes *n, const MatchView *v, uint64_t now_ms, int *seconds) {
    const int playing = v->state == MATCH_UPDATE || v->state == MATCH_RESET || v->state == MATCH_ROUND_RESULTS;
    if (playing) {
        if (v->session) n->guest = !v->host;
        n->host_left = 0;
    } else {
        if (n->playing && n->guest && !v->server_lost && !v->left &&
            (v->state == MATCH_SERVER_LOBBY || v->state == MATCH_CLIENT_LOBBY)) n->host_left = now_ms;
        n->guest = 0;
    }
    n->playing = playing;
    if (n->host_left && now_ms - n->host_left < NOTE_HOST_LEFT_MS) return NOTE_HOST_LEFT;
    n->host_left = 0;
    /* The counter stands still while the player is dead or watching: then nothing is about to happen. */
    if (v->idle != n->idle) n->idle_moved = now_ms;
    n->idle = v->idle;
    if (v->state != MATCH_UPDATE || !v->public_match || !(v->idle >= NOTE_IDLE_FROM && v->idle < NOTE_IDLE_LIMIT) ||
        now_ms - n->idle_moved > NOTE_IDLE_STILL_MS) return NOTE_NONE;
    const int left = NOTE_IDLE_LIMIT - (int)v->idle;
    *seconds = left < 1 ? 1 : left;
    return v->session && v->host ? NOTE_IDLE_HOST : NOTE_IDLE;
}

/* probe.c. First, before any hook goes in: whether the notes are wanted and the game's code is the known one. `readable`
 * says whether a range of the image is in a segment the program may read; every place read later is asked for. */
int runtime_match_notes_check(const unsigned char *image, int (*readable)(uint64_t offset, uint64_t bytes));
/* After the check: the handler for the hook in the game's own state change (runtime_mouselook.c has the list of hooks). */
int runtime_match_notes_checked(void);
void *__attribute__((sysv_abi)) runtime_match_notes_state(void *state, void *name, void *unused);
/* Last, once every page of the image has its final access: the thread. */
void runtime_match_notes_start(const unsigned char *image);
/* A text of the launcher, UTF-8, or the English one. And whether one of these lines is in the picture now. */
void runtime_match_notes_text(const char *name, const char *english, char *out, size_t size);
int runtime_match_notes_showing(void);
/* runtime_net.c: milliseconds since a long-standing server connection ended, UINT64_MAX without one. */
uint64_t runtime_net_server_lost_ms(void);
// Stragglers Online changes on 2026-12-29, 2027-01-01. See CHANGES.md.
