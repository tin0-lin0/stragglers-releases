// SPDX-License-Identifier: GPL-2.0-or-later
/* Stragglers, lab: the game's own party without PSN. PSN carried two things between friends: "may I join you?" and
 * the room number of the party. Here the launcher's helper carries them.
 *
 * GOW3_PARTY_FILE=<path>:
 *   <path>.want, written by the helper, one line:  open | join <room number, 16 hex digits> | leave
 *   <path>.have, written here whenever it changes:  step=<n> room=<16 hex digits> state=<hex> place=<title | menu | busy>
 * The file is deleted when the wish is carried out. EVERY wish waits until the game stands at the Factions page ("menu").
 * Never while it searches, loads, plays or shows a result: a player who drops out of a match could be counted as a deserter.
 *
 * Offsets in the program of update 1.11. The fields are those that the game's own functions set: 0x37AE10 (open a party),
 * 0x37ADB0 (join one by its room number) and 0x37ADF0 (leave). The party's own update (0x37AE60) does the rest.
 * Two things of these functions are left out on purpose. The byte 0x1598280, set by join and leave, only keeps the three
 * notices about members quiet (0x37BBB0, 0x37BD90, 0x37BF10), and the party's update clears it every time. The calls
 * of 0xC84FF0 with 0x16 and 1, then 0x16 and 0, switch a debug text channel on and off, here around nothing. */
#include "runtime_friends.h"
#include <windows.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

enum { OPEN_CODE = 0x37AE10, JOIN_CODE = 0x37ADB0, LEAVE_CODE = 0x37ADF0, STATE = 0x15C2B3C, STAGE = 0x15D5D40 + 0x57A8,
       MATCH_ROOM = 0x151DC30 + 0x18, PARTY = 0x151C030,
       ROOM = PARTY + 0x18, JOIN_ANSWER = PARTY + 0xB8, SESSION = PARTY + 0x678, WISH_LEAVE = PARTY + 0x1AF0,
       STEP = PARTY + 0x1AF4, WISH_ROOM = PARTY + 0x1AF8, ERROR_SHOWN = PARTY + 0x1B2C,
       TAKE_CODE = 0x996500, MESSAGE_COUNT = 0x16EEE90, MESSAGES = 0x16EEEA0, MESSAGE_SIZE = 0x40, MOST_MESSAGES = 64,
       MESSAGE_KIND = 0x28, SEARCH_BEGINS = 0x107, TO_ROOM = 0x113 };
static const unsigned char open_code[] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xFB, 0xBF, 0x16, 0, 0, 0, 0xBE};
static const unsigned char join_code[] = {0x48, 0x8D, 0x05, 0xC9, 0xD4, 0x21, 0x01, 0x48, 0x85, 0xD2, 0xC6, 0, 0x01, 0xC6, 0x87, 0xB8};
static const unsigned char leave_code[] = {0x48, 0x8D, 0x05, 0x89, 0xD4, 0x21, 0x01, 0xC6, 0, 0x01, 0x48, 0x83, 0x7F, 0x18, 0, 0x74};
static const unsigned char take_code[] = {0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xEC};
static unsigned char *game;
static wchar_t want_path[1024], have_path[1024], temp_path[1024]; /* wide: many player names are not in the ANSI code page */

/* 0: open, 1: join, 2: leave, -1: not a wish. */
int gow3_party_wish(const char *line, uint64_t *room) {
    char word[8] = "", number[17] = "", more[2] = "";
    const int n = sscanf(line, "%7s %16s %1s", word, number, more);
    if (n == 1 && !strcmp(word, "open")) return 0;
    if (n == 1 && !strcmp(word, "leave")) return 2;
    if (n != 2 || strcmp(word, "join") || strlen(number) != 16 || strspn(number, "0123456789abcdef") != 16) return -1;
    *room = strtoull(number, NULL, 16);
    return *room ? 1 : -1;
}

enum { TITLE, MENU, BUSY };
/* Where the player is. Asked ten times a second, only by the one thread below.
 * The page has three states, all seen on 28 December 2026:
 *   0x13  NET_SM_CHOOSE_HOST_JOIN, usually.
 *   4     NET_SM_CREATE_GAME_WAIT, after a private match. It then follows the result (0x22). In a search it flashes up for
 *         under two seconds, while the game opens a room, and never follows the result.
 *   0x28  NET_SM_LEAVE_GAME, after a cancelled search, for as long as the player stays there. In a search it also only
 *         flashes up, between two rooms. So it counts when it stays and there is no match room.
 * STAGE is 3 for as long as a match runs, whatever the state says. */
int gow3_party_place(int state, int stage, uint64_t match_room, uint64_t now) {
    static int last = -1, before = -1;
    static uint64_t since;
    if (state != last) { before = last; last = state; since = now; }
    if (stage == 3) return BUSY;
    if (state == 0) return TITLE;
    return state == 0x13 || (state == 4 && before == 0x22 && now - since >= 5000) ||
           (state == 0x28 && !match_room && now - since >= 5000) ? MENU : BUSY;
}

/* The party is at rest: there is none, or the player is in one. */
int gow3_party_ready(int step, uint64_t room) { return step == 0 || (step == 7 && room); }

/* ---- "Come to this room" ---- */
/* In a public search the leader's game tells the guests each room it goes to (message 0x113). A guest's game takes one of them
 * from its list of messages when it gets that far. While a page of the story waits for a button it does not get that far: "12
 * weeks" before the first match, the page of a new week, the choice of a mission. Meanwhile the leader goes from room to room,
 * and on PSN, where a room soon filled, nobody noticed. Here the guest then goes through all the old rooms, one in each search:
 * "Cannot connect to matchmaking server" every time, until the game is started again. Seen on 31 December 2026.
 * So the old ones go. Old is every room before a newer one, and every room before "the leader's search begins" (0x107). A guest
 * follows one leader at a time, so it does not matter who has sent them. Returns the first to go, or -1. */
int gow3_party_old_message(const int *kinds, int count) {
    int newest = -1;
    for (int i = 0; i < count; ++i) if (kinds[i] == TO_ROOM || kinds[i] == SEARCH_BEGINS) newest = i;
    for (int i = 0; i < newest; ++i) if (kinds[i] == TO_ROOM) return i;
    return -1;
}

/* Called where the state machine is about to look for "search begins" (0x3BCA66) and for a room (0x3C6201, its only place), see the
 * table in runtime_mouselook.c. On the game's thread, between two of its own steps with the list, which has no lock.
 * In the middle of a function the stack is aligned differently than at the entries that the table was made for. */
__attribute__((sysv_abi, force_align_arg_pointer)) void *gow3_party_before_reading(void *unused, void *unused2, void *unused3) {
    (void)unused; (void)unused2; (void)unused3;
    if (!game) return NULL;
    for (int gone = 0; gone < MOST_MESSAGES; ++gone) {
        int kinds[MOST_MESSAGES], sender[16] = {0}; /* it writes one number; the one beside it writes 0x24 bytes */
        const int count = *(const int *)(game + MESSAGE_COUNT);
        if (count <= 0 || count > MOST_MESSAGES) return NULL;
        for (int i = 0; i < count; ++i) memcpy(&kinds[i], game + MESSAGES + i * MESSAGE_SIZE + MESSAGE_KIND, 4);
        const int old = gow3_party_old_message(kinds, count);
        if (old < 0) return NULL;
        /* The game's own way to take one out. Without a place for its text it only frees it. */
        ((__attribute__((sysv_abi)) int (*)(int, int *, void *, int *))(game + TAKE_CODE))(old, sender, NULL, NULL);
        printf("Party: an old room of the leader is forgotten\n");
    }
    return NULL;
}

/* ---- A player who is not there yet ---- */
/* At the start of a round the host goes through everybody with a connection (0x376B3F) and clears a mark in each one's player. Who
 * has come while the match was loading has no player, and the host's game crashed (1 January 2027, a party guest who had closed
 * "12 weeks" late). The public search does not offer a room that loads, so only party guests get there. For the party the game asks
 * whether there is a player (0x376BC4), here it does not. The same loop in the same 38 bytes, with that question. He then waits in
 * the room and plays in the next match. */
enum { ROUND_LOOP = 0x376B3F };
static const unsigned char round_loop[] = {
    0x90, 0x89, 0xD8, 0x31, 0xD2, 0x4C, 0x89, 0xF7, 0x48, 0x8B, 0xB4, 0xC5, 0x18, 0xFF, 0xFF, 0xFF, 0xE8, 0x3C, 0xD6, 0x07, 0x00,
    0xC6, 0x80, 0x0E, 0x05, 0x00, 0x00, 0x00, 0xFF, 0xC3, 0x3B, 0x9D, 0x10, 0xFF, 0xFF, 0xFF, 0x72, 0xDB};
static const unsigned char round_loop_asks[] = {
    0x31, 0xD2,                                     /* xor edx, edx */
    0x4C, 0x89, 0xF7,                               /* mov rdi, r14 */
    0x48, 0x8B, 0xB4, 0xDD, 0x18, 0xFF, 0xFF, 0xFF, /* mov rsi, [rbp + rbx*8 - 0xe8] */
    0xE8, 0x3F, 0xD6, 0x07, 0x00,                   /* call 0x3f4190: the player of this connection, or 0 */
    0x48, 0x91,                                     /* xchg rax, rcx */
    0xE3, 0x06,                                     /* jrcxz over the next one */
    0x88, 0xB9, 0x0E, 0x05, 0x00, 0x00,             /* mov [rcx + 0x50e], bh: 0, the counter stays below 256 */
    0xFF, 0xC3,                                     /* inc ebx */
    0x3B, 0x9D, 0x10, 0xFF, 0xFF, 0xFF,             /* cmp ebx, [rbp - 0xf0] */
    0x72, 0xDA};                                    /* jb to the beginning */
_Static_assert(sizeof round_loop == sizeof round_loop_asks, "the same place");
/* `code`: the image while it can still be written. 1: done. */
int gow3_party_missing_player(unsigned char *code) {
    if (memcmp(code + ROUND_LOOP, round_loop, sizeof round_loop)) return 0;
    memcpy(code + ROUND_LOOP, round_loop_asks, sizeof round_loop_asks);
    return 1;
}

/* Only at the Factions page. */
static void fulfil(int wish, uint64_t room) {
    const int step = *(volatile int *)(game + STEP), inside = step == 7 && *(volatile uint64_t *)(game + ROOM);
    if (wish == 0) {
        if (!inside) { game[ERROR_SHOWN] = 0; InterlockedCompareExchange((volatile LONG *)(game + STEP), 1, 0); }
    } else if (wish == 1) {
        if (inside && *(volatile uint64_t *)(game + ROOM) == room) return;
        /* Any text: the game only looks whether there is a PSN session, and ignores that it cannot be reached. */
        memcpy(game + SESSION, "stragglers-party", 17);
        game[JOIN_ANSWER] = 0; game[ERROR_SHOWN] = 0;
        MemoryBarrier();
        *(volatile uint64_t *)(game + WISH_ROOM) = room; /* last: the game acts on it */
    } else if (inside) game[WISH_LEAVE] = 1;
}

/* Reads the wish and carries it out while nobody else can touch the file, so that a newer one is never deleted unread. */
static void look_for_wish(void) {
    char line[64] = "";
    DWORD got = 0;
    uint64_t room = 0;
    int wish;
    /* On its way from one state to another. Step 7 without a room is what an earlier visit has left behind: the game clears
     * it when the player comes back to Factions, and until then nothing could be carried out. */
    if (!gow3_party_ready(*(volatile int *)(game + STEP), *(volatile uint64_t *)(game + ROOM))) return;
    HANDLE file = CreateFileW(want_path, GENERIC_READ | DELETE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return;
    if (ReadFile(file, line, sizeof line - 1, &got, NULL)) {
        FILE_DISPOSITION_INFO gone = {TRUE};
        line[got] = 0;
        line[strcspn(line, "\r\n")] = 0;
        wish = gow3_party_wish(line, &room);
        printf("Party: %s%s\n", line, wish < 0 ? " (not understood)" : "");
        if (wish >= 0) fulfil(wish, room);
        SetFileInformationByHandle(file, FileDispositionInfo, &gone, sizeof gone);
    }
    CloseHandle(file);
}

/* The server does not answer a player whom it does not let in, and the game then waits in step 6 without an end (seen on
 * 28 December 2026). After 15 seconds the join counts as failed: the answer is there and is an error, as 0x9A0C20 reads it.
 * The game then opens a party of its own. */
static void no_endless_join(void) {
    static ULONGLONG since;
    if (*(volatile int *)(game + STEP) != 6) { since = 0; return; }
    if (!since) since = GetTickCount64();
    volatile LONG64 *answer = (volatile LONG64 *)(game + JOIN_ANSWER);
    const LONG64 none = *answer;
    if (GetTickCount64() - since < 15000 || (none & 0xFF)) return;
    /* In one step, and only if no real answer has come in between. */
    if (InterlockedCompareExchange64(answer, (LONG64)0xFFFFFFFF00000001ull, none) == none)
        printf("Party: nobody opened, the join has ended\n");
}

/* For the log of a tester whose buttons stay locked: which state is it? Once for every state that stays, not for a match. */
static void note_long_wait(int place) {
    static int last = -1;
    static ULONGLONG since;
    static BOOL told;
    const int state = *(volatile int *)(game + STATE), stage = *(volatile int *)(game + STAGE);
    if (place != BUSY || stage == 3 || state != last) { last = state; since = GetTickCount64(); told = FALSE; return; }
    if (told || GetTickCount64() - since < 60000) return;
    told = TRUE;
    printf("Party: waits for the Factions page since a minute, state %x, stage %d, match room %016" PRIx64 "\n", state, stage,
           *(volatile uint64_t *)(game + MATCH_ROOM));
}

static DWORD WINAPI party_thread(void *unused) {
    static const char *const places[] = {"title", "menu", "busy"};
    char have[112], told[112] = "";
    (void)unused;
    for (;; Sleep(100)) {
        const int place = gow3_party_place(*(volatile int *)(game + STATE), *(volatile int *)(game + STAGE),
                                           *(volatile uint64_t *)(game + MATCH_ROOM), GetTickCount64());
        if (place == MENU) look_for_wish();
        note_long_wait(place);
        gow3_friends_tick(place);
        no_endless_join();
        snprintf(have, sizeof have, "step=%d room=%016" PRIx64 " state=%x place=%s\n", *(volatile int *)(game + STEP),
                 *(volatile uint64_t *)(game + ROOM), *(volatile unsigned *)(game + STATE), places[place]);
        if (strcmp(have, told)) {
            FILE *out = _wfopen(temp_path, L"w");
            if (!out) continue;
            fputs(have, out); fclose(out);
            if (MoveFileExW(temp_path, have_path, MOVEFILE_REPLACE_EXISTING)) strcpy(told, have);
        }
    }
    return 0;
}

void gow3_party_start(unsigned char *image) {
    const wchar_t *path = _wgetenv(L"GOW3_PARTY_FILE");
    if (!path || !*path || wcslen(path) > 1024 - 8) return;
    if (memcmp(image + OPEN_CODE, open_code, sizeof open_code) || memcmp(image + JOIN_CODE, join_code, sizeof join_code) ||
        memcmp(image + LEAVE_CODE, leave_code, sizeof leave_code) || memcmp(image + TAKE_CODE, take_code, sizeof take_code)) {
        printf("Party: another program than update 1.11, not available\n");
        return;
    }
    game = image;
    _snwprintf(want_path, 1023, L"%ls.want", path);
    _snwprintf(have_path, 1023, L"%ls.have", path);
    _snwprintf(temp_path, 1023, L"%ls.new", path);
    DeleteFileW(want_path); /* a wish of an earlier game */
    printf("Party: waits for a wish of the launcher (GOW3_PARTY_FILE)\n");
    gow3_friends_start(image, path);
    CloseHandle(CreateThread(NULL, 0, party_thread, NULL, 0, NULL));
}
// Stragglers Online changes on 2026-12-29, 2027-01-01. See CHANGES.md.
