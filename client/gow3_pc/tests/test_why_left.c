/* Which reason the log names, and the list of the last seconds (src/runtime_why_left.h). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/runtime_why_left.h"
#include "../src/runtime_host_patience.h"

static int says(WhyLeft w, const char *word) { return strstr(why_left_reason(&w), word) != NULL; }

int main(void) {
    assert(says((WhyLeft){.asked = 1, .full = 1, .session = 1}, "Windows Full"));
    assert(says((WhyLeft){.asked = 1, .player = 1, .idle_rule = 1, .session = 1}, "idle"));
    assert(says((WhyLeft){.asked = 1, .player = 1, .session = 1}, "menu"));
    assert(says((WhyLeft){.asked = 1, .player = 1, .full = 1, .session = 1}, "menu")); /* he left while it was full */
    assert(says((WhyLeft){.asked = 1, .silent = 1, .session = 1}, "20 s"));
    assert(says((WhyLeft){.over = 1, .session = 1}, "15 s") && says((WhyLeft){.over = 1, .alone = 1, .session = 1}, "nobody else"));
    assert(says((WhyLeft){.asked = 1, .player = 1, .alone = 1, .session = 1}, "menu"));
    assert(says((WhyLeft){.asked = 1, .session = 1}, "30 s"));
    assert(says((WhyLeft){.server = 1, .asked = 1, .session = 1}, "server"));
    assert(says((WhyLeft){0}, "gone") && says((WhyLeft){.asked = 1}, "30 s"));
    /* Seen in the lab: when the state changes the room and the flag for the full window are gone already. */
    const WhyLeft before = {.full = 1, .session = 1}, now = {.asked = 1};
    const WhyLeft both = why_left_both(&before, &now);
    assert(both.session && strstr(why_left_reason(&both), "Windows Full"));
    assert(says((WhyLeft){.full = 1, .session = 1}, "no known")); /* full alone does not leave */

    /* One line per departure, also when the game sets the state twice; the next match counts again. */
    const int states[] = {MATCH_UPDATE, MATCH_LEAVE_GAME, MATCH_LEAVE_GAME, MATCH_SERVER_LOBBY, MATCH_UPDATE, MATCH_RESULTS, MATCH_UPDATE, MATCH_LEAVE_GAME};
    int lines = 0;
    for (unsigned i = 1; i < sizeof states / sizeof states[0]; ++i) lines += why_left_now(states[i - 1], states[i]);
    assert(lines == 2);

    /* The host's limit (src/runtime_host_patience.h): ours only in a running public match, any other number stays. */
    assert(host_patience(17, 1, 1) == 30 && host_patience(30, 1, 1) == 30);
    assert(host_patience(17, 1, 0) == 17 && host_patience(17, 0, 1) == 17 && host_patience(30, 0, 1) == 17 && host_patience(30, 1, 0) == 17);
    assert(host_patience(12, 1, 1) == 12 && host_patience(0, 1, 1) == 0 && host_patience(25, 0, 0) == 25);

    char out[80];
    short ring[WHY_LEFT_SECONDS] = {7, 8, 9, 0, 1, 2, 3, 4, 5, 6};
    assert(why_left_list(out, sizeof out, ring, 3) && !strcmp(out, "0 1 2 3 4 5 6 7 8 9"));
    memset(ring, 0xff, sizeof ring);
    assert(!why_left_list(out, sizeof out, ring, 0) && !strcmp(out, "- - - - - - - - - -"));
    ring[9] = 9999; ring[8] = 17;
    assert(why_left_list(out, sizeof out, ring, 0) && !strcmp(out, "- - - - - - - - 17 9999"));
    assert(why_left_list(out, 8, ring, 8) && strlen(out) < 8);
    puts("why left: ok");
    return 0;
}
// Stragglers Online changes on 2026-12-30. See CHANGES.md.
