// SPDX-License-Identifier: GPL-2.0-or-later
/* Stragglers 29 Dec 2026, lab: a host waits longer for players whose connection stalls.
 *
 * A host gives up a public match when every other player has left more than 17 of his packets unconfirmed ("Windows Full",
 * 0x3781df). With one opponent that is a stall of 1 to 2.8 s, and everybody is back in the lobby. The number 17 comes with the
 * game's network settings (0x3bb79b, field +0x4c), and only that one rule reads it. The game accepts up to 30 (0x997580): it
 * numbers its packets in a ring of 32 and gives no new number when 31 are open (0x997430), so more is not possible.
 *
 * Here the number is 30 while a public match runs, and the game's own again afterwards. The rule stays: a host whose connection
 * is really gone still leaves. GOW3_HOST_PATIENCE=0: the game's own number. */
#include "runtime_host_patience.h"
#include "runtime_match_notes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RULES = 0x15dee08, MATCH_KIND = RULES + 0x138, NUMBER = RULES + 0x158 };
static const struct {
    uint64_t offset;
    unsigned length;
    unsigned char expected[30];
} known[] = {
    /* the rule: lea rbx, [RULES]; mov rdi, [rax]; mov esi, [rbx + 0x158]; mov rax, [rdi]; call [rax + 0x88] */
    {0x3781df, 25, {0x48, 0x8d, 0x1d, 0x22, 0x6c, 0x26, 0x01, 0x48, 0x8b, 0x38, 0x8b, 0xb3, 0x58, 0x01, 0x00, 0x00, 0x48, 0x8b, 0x07, 0xff,
                    0x90, 0x88, 0x00, 0x00, 0x00}},
    /* where the number comes from: mov eax, [rax + 0x4c]; mov [r14 + 0x158], eax */
    {0x3bb79b, 10, {0x8b, 0x40, 0x4c, 0x41, 0x89, 0x86, 0x58, 0x01, 0x00, 0x00}},
    /* the next number for a packet, none when 31 are open: ... sub ecx, [rbx + 0x18]; cmp ecx, 0x1f */
    {0x997430, 24, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x48, 0x89, 0xfb, 0x49, 0x89, 0xf6, 0x8b, 0x43, 0x08, 0x89, 0xc1, 0x2b, 0x4b,
                    0x18, 0x83, 0xf9, 0x1f}},
    /* whether more than min(number, 30) are open */
    {0x997580, 30, {0x31, 0xc0, 0x85, 0xf6, 0xb9, 0x1e, 0x00, 0x00, 0x00, 0x0f, 0x49, 0xc6, 0x83, 0xf8, 0x1e, 0x0f, 0x4e, 0xc8, 0x8b, 0x47,
                    0x08, 0x2b, 0x47, 0x18, 0x39, 0xc1, 0x0f, 0x92, 0xc0, 0xc3}},
};
static unsigned char *image;
static int checked;

int runtime_host_patience_check(const unsigned char *base, int (*readable)(uint64_t offset, uint64_t bytes)) {
    const char *const off = getenv("GOW3_HOST_PATIENCE");
    if (!runtime_match_notes_checked()) return 0; /* the same program and the same hook */
    if (off && off[0] == '0') { puts("Host patience: off, the game's own limit (GOW3_HOST_PATIENCE=0)"); return 0; }
    for (unsigned i = 0; i < sizeof known / sizeof known[0]; ++i)
        if (!readable(known[i].offset, known[i].length) || memcmp(base + known[i].offset, known[i].expected, known[i].length)) {
            printf("Host patience: the game's code is not the known one (%#llx), its own limit stays\n", (unsigned long long)known[i].offset);
            return 0;
        }
    if (!readable(NUMBER, 4) || !readable(MATCH_KIND, 4)) { puts("Host patience: not readable, the game's own limit stays"); return 0; }
    return checked = 1;
}

void runtime_host_patience_start(unsigned char *base) {
    if (!checked) return;
    image = base;
    printf("Host patience: a host leaves a public match at more than %d unconfirmed packets instead of %d (GOW3_HOST_PATIENCE=0: %d)\n",
           PATIENCE_OURS, PATIENCE_GAME, PATIENCE_GAME);
}

void runtime_host_patience_state(int state) {
    if (!image) return;
    int now, kind;
    memcpy(&now, image + NUMBER, 4);
    memcpy(&kind, image + MATCH_KIND, 4);
    const int playing = state == MATCH_UPDATE || state == MATCH_RESET || state == MATCH_ROUND_RESULTS;
    const int next = host_patience(now, playing, kind != 0);
    static int told;
    if (now != PATIENCE_GAME && now != PATIENCE_OURS && playing && !told) {
        told = 1;
        printf("Host patience: the game's limit is %d, not %d. It stays\n", now, PATIENCE_GAME);
    }
    if (next != now) memcpy(image + NUMBER, &next, 4);
}
// Stragglers Online changes on 2026-12-30. See CHANGES.md.
