/* SPDX-License-Identifier: GPL-2.0-or-later
 * Stragglers: a party may only be opened, joined or left at the Factions page, never during a search or a match. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

int gow3_party_wish(const char *line, uint64_t *room);
int gow3_party_ready(int step, uint64_t room);
int gow3_party_place(int state, int stage, uint64_t match_room, uint64_t now);
int gow3_party_old_message(const int *kinds, int count);
int gow3_party_missing_player(unsigned char *code);
enum { TITLE, MENU, BUSY };

static uint64_t now, match_room;
/* The game is in this state for so long. Only a state that is a menu all the time counts as one here. */
static int stays(int state, int stage, int ms) {
    int place = BUSY;
    for (int i = 0; i < ms; i += 100, now += 100) place = gow3_party_place(state, stage, match_room, now);
    return place;
}

#include "../src/runtime_friends.h"
void gow3_friends_tick(int place) { (void)place; }
void gow3_friends_start(const unsigned char *image, const wchar_t *path) { (void)image; (void)path; }

/* The loop of the game with everybody who has a connection, run for real: in its place, with a frame like the game's around it,
 * and instead of 0x3f4190 a function that returns what it gets. `player` 0 is somebody without one. */
static void round_starts(void) {
    static const unsigned char old_loop[] = {
        0x90, 0x89, 0xD8, 0x31, 0xD2, 0x4C, 0x89, 0xF7, 0x48, 0x8B, 0xB4, 0xC5, 0x18, 0xFF, 0xFF, 0xFF, 0xE8, 0x3C, 0xD6, 0x07, 0x00,
        0xC6, 0x80, 0x0E, 0x05, 0x00, 0x00, 0x00, 0xFF, 0xC3, 0x3B, 0x9D, 0x10, 0xFF, 0xFF, 0xFF, 0x72, 0xDB};
    static const unsigned char begin[] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x56, 0x53, 0x48, 0x81, 0xEC, 0xF0, 0, 0, 0,  /* rbp, r14, rbx, room */
        0x48, 0x89, 0xFE, 0x48, 0x8D, 0xBD, 0x10, 0xFF, 0xFF, 0xFF, 0xB9, 0x48, 0, 0, 0, 0xF3, 0xA4, 0x31, 0xDB}; /* the list to rbp - 0xf0 */
    static const unsigned char end[] = {0x48, 0x81, 0xC4, 0xF0, 0, 0, 0, 0x5B, 0x41, 0x5E, 0x5D, 0xC3}, same[] = {0x48, 0x89, 0xF0, 0xC3};
    static unsigned char player[3][0x600];
    struct { uint32_t count, unused; void *who[8]; } list = {4, 0, {player[0], NULL, player[1], player[2]}};
    unsigned char *code = VirtualAlloc(NULL, 0x400000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    assert(code && !gow3_party_missing_player(code));       /* other code stays as it is */
    memcpy(code + 0x376B3F, old_loop, sizeof old_loop);
    memcpy(code + 0x376B65, end, sizeof end);
    memcpy(code + 0x376B3F - sizeof begin, begin, sizeof begin);
    memcpy(code + 0x3F4190, same, sizeof same);
    void (*run)(void *) __attribute__((sysv_abi)) = (void *)(code + 0x376B3F - sizeof begin);
    for (int fixed = 0; fixed < 2; ++fixed) {
        memset(player, 7, sizeof player);
        list.who[1] = fixed ? NULL : player[1];             /* the game's own loop cannot do without */
        if (fixed) assert(gow3_party_missing_player(code) && !gow3_party_missing_player(code));
        run(&list);
        for (int i = 0; i < 3; ++i) assert(player[i][0x50E] == 0 && player[i][0x50D] == 7 && player[i][0x50F] == 7);
    }
    VirtualFree(code, 0, MEM_RELEASE);
}

int main(void) {
    uint64_t room = 0;
    assert(gow3_party_wish("open", &room) == 0 && gow3_party_wish("leave", &room) == 2);
    assert(gow3_party_wish("join d007000001000070", &room) == 1 && room == 0xd007000001000070ull);
    const char *bad[] = {"", "join", "open 1", "join 0000000000000000", "join D007000001000070", "join d00700000100007",
                         "join d0070000010000701", "join d007000001000070 x", "leave now", "opens"};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) assert(gow3_party_wish(bad[i], &room) == -1);

    assert(gow3_party_ready(0, 0) && gow3_party_ready(7, 1) && !gow3_party_ready(7, 0));     /* left over from an earlier visit */
    for (int step = 1; step < 10; ++step) assert(step == 7 || !gow3_party_ready(step, 1));

    assert(stays(0, 0, 3000) == TITLE);
    assert(stays(0x13, 0, 100) == MENU);
    /* A public search that opens a room of its own, as seen: 4 is there for a moment. Also when the server takes long. */
    const int before[] = {0x14, 0x7, 0x28, 0x12};
    for (unsigned i = 0; i < 4; ++i) {
        assert(stays(before[i], 0, 5000) == BUSY);
        for (int t = 0; t < 30000; t += 100) assert(stays(4, 0, 100) == BUSY);
        assert(stays(0x11, 0, 20000) == BUSY);
    }
    const int match[] = {0x15, 0x17, 0x18, 0x19, 0x1a, 0x2f, 0x30, 0x31, 0x32};
    for (unsigned i = 0; i < sizeof match / sizeof *match; ++i) assert(stays(match[i], 0, 1000) == BUSY);
    assert(stays(0x1f, 3, 60000) == BUSY);
    assert(stays(0x22, 3, 5000) == BUSY && stays(0x22, 0, 5000) == BUSY);
    /* Back at the page after a private match: not at once, then for as long as the player likes. */
    assert(stays(4, 0, 4900) == BUSY && stays(4, 0, 1000) == MENU && stays(4, 0, 600000) == MENU);
    /* While a match runs nothing counts but the match. */
    assert(stays(0x13, 3, 5000) == BUSY && stays(0, 3, 1000) == BUSY);
    assert(stays(0x13, 0, 100) == MENU);
    /* The next search from there. */
    assert(stays(0x14, 0, 3000) == BUSY && stays(4, 0, 5000) == BUSY);
    /* Cancelled: the page keeps the state of leaving. */
    assert(stays(0x28, 0, 4900) == BUSY && stays(0x28, 0, 600000) == MENU);
    /* Between two rooms of a search it is the same state for a moment. */
    assert(stays(0x7, 0, 3000) == BUSY && stays(0x28, 0, 2000) == BUSY && stays(0xa, 0, 1000) == BUSY);
    /* Leaving a match by the pause menu: not before the match and its room are gone. */
    match_room = 0xd007000001000090ull;
    assert(stays(0x1f, 3, 60000) == BUSY && stays(0x28, 3, 20000) == BUSY && stays(0x28, 0, 20000) == BUSY);
    match_room = 0;
    assert(stays(0x28, 0, 100) == MENU);
    /* Rooms of the leader (0x113) that the guest's game has not read. Only the newest counts, everything else stays. */
    const int rooms[] = {0x103, 0x113, 0x110, 0x113, 0x104, 0x113}, next[] = {0x113, 0x107, 0x113, 0x104};
    assert(gow3_party_old_message(rooms, 6) == 1 && gow3_party_old_message(rooms + 2, 4) == 1);
    assert(gow3_party_old_message(rooms + 4, 2) == -1 && gow3_party_old_message(rooms, 3) == -1);
    assert(gow3_party_old_message(rooms, 1) == -1 && gow3_party_old_message(rooms, 0) == -1);
    /* The leader's next search (0x107) makes the rooms before it old, and not the one after it. */
    assert(gow3_party_old_message(next, 2) == 0 && gow3_party_old_message(next, 3) == 0);
    assert(gow3_party_old_message(next + 1, 3) == -1 && gow3_party_old_message(next + 1, 1) == -1);
    round_starts();
    puts("party-test: passed");
    return 0;
}
// Stragglers Online changes on 2026-12-29, 2027-01-01. See CHANGES.md.
