/* The files of the friends menu and the answer the game gets (src/runtime_friends.c). */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/runtime_friends.h"
#include "gpu/gow3gpu.h"

void gow3gpu_note(const char *text) { (void)text; }
void gow3gpu_invites(const Gow3Invites *view) { (void)view; }
void runtime_match_notes_text(const char *name, const char *english, char *out, size_t size) { (void)name; snprintf(out, size, "%s", english); }
int runtime_match_notes_showing(void) { return 0; }

int main(void) {
    static const char none[3][129];
    static char out[65536], many[2000];
    assert(gow3_friends_name("Anna") && gow3_friends_name("a_-9") && gow3_friends_name("1234567890123456"));
    assert(!gow3_friends_name("") && !gow3_friends_name("12345678901234567") && !gow3_friends_name("A b") && !gow3_friends_name("\"x"));

    assert(gow3_friends_json(out, sizeof out, "", "T", none) == (int)strlen(out));
    assert(!strcmp(out, "{\"start\":0,\"friendList\":[],\"size\":0,\"totalResults\":0}"));
    assert(gow3_friends_json(out, sizeof out, "Anna\nbad!name\n1234567890123456\n", "Say \"hi\"\\", none) > 0);
    assert(strstr(out, "\"npId\":\"Anna\"") && strstr(out, "\"npId\":\"1234567890123456\"") && !strstr(out, "bad"));
    assert(strstr(out, "\"titleName\":\"Say \\\"hi\\\"\\\\\"") && strstr(out, "\"totalResults\":2}"));
    assert(gow3_friends_json(out, sizeof out, "Anna\n", "Us\xe2\x84\xa2 R\xc3\xa9", none) > 0 && strstr(out, "\"titleName\":\"Us\\u2122 R\\u00e9\""));
    for (int i = 0; i < 100; ++i) sprintf(many + strlen(many), "Player%010d\n", i);
    assert(gow3_friends_json(out, sizeof out, many, "The Last of Us Remastered, and a long name of the game that goes on and on", none) > 0);
    assert(strstr(out, "\"totalResults\":100}"));
    assert(gow3_friends_json(out, 100, many, "T", none) == 0);

    char state[129];
    const char own[] = "{\"gameData\":\"NBIAAAIDAAAAAAAA\"}"; /* version 0x1234, playing, a party of three */
    assert(gow3_friends_game_data(state, own, sizeof own - 1, 0) && strlen(state) == 128);
    /* the version, "may not be joined", and no map */
    assert(!strncmp(state, "NBIAAAAAAAEAAAAAAAAAAAAAAAD//wAA", 32) && strspn(state + 30, "A") == 98);
    assert(!gow3_friends_game_data(state, "{\"gameData\":\"NB\"}", 18, 0) && !gow3_friends_game_data(state, "{}", 2, 0));
    assert(!gow3_friends_game_data(state, "{\"gameData\":\"NB!AAAAA\"}", 24, 0));
    assert(gow3_friends_game_data(state, own, sizeof own - 1, 2) && !strncmp(state, "NBIAAAIAAAEAAAAA", 16)); /* in a match */
    static const char states[3][129] = {"MENU", "FIND", "PLAY"};
    assert(gow3_friends_json(out, sizeof out, "Anna\nBen search\nClara match\nDora dances\n", "T", states) > 0 && strstr(out, "\"totalResults\":4}"));
    assert(strstr(out, "\"npId\":\"Anna\",\"presence\":{\"inContext\":{\"onlineStatus\":\"online\",\"platform\":\"PS4\",\"titleName\":\"T\",\"gameData\":\"MENU\"}}}"));
    assert(strstr(strstr(out, "Ben"), "\"gameData\":") == strstr(out, "\"gameData\":\"FIND\""));
    assert(strstr(strstr(out, "Clara"), "\"gameData\":") == strstr(out, "\"gameData\":\"PLAY\""));
    assert(strstr(strstr(out, "Dora"), "\"gameData\":\"MENU\""));

    char ids[8][17], names[8][17];
    assert(gow3_friends_invites("1a Anna\nXY Ben\n2b Carl more\n00112233445566778 Dora\nff 1234567890123456\n3c\n", ids, names, 8) == 2);
    assert(!strcmp(ids[0], "1a") && !strcmp(names[0], "Anna") && !strcmp(ids[1], "ff") && !strcmp(names[1], "1234567890123456"));
    assert(gow3_friends_invites("1 A\n2 B\n3 C\n", ids, names, 2) == 2);
    assert(gow3_friends_invites("", ids, names, 8) == 0);
    puts("friends: ok");
    return 0;
}
// Stragglers Online changes on 2026-12-29. See CHANGES.md.
