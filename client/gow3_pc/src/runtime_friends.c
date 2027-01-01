// SPDX-License-Identifier: GPL-2.0-or-later
/* Stragglers, lab: the game's own friends menu without PSN. The game asks PSN's web interface who its friends are, and opens
 * PSN's windows to send and to accept an invitation. Here all of that is answered at once from small files that the launcher's
 * helper keeps up to date (docs/FRIENDS-FILES.md). Nothing goes to the network, nothing waits.
 *
 * GOW3_FRIENDS=1, together with GOW3_PARTY_FILE=<path>. Without it every function answers "signed out", as before.
 *
 * What the game does with it (update 1.11):
 *  - A thread of its own, "Load Friends and Players Met" (0xC0C230), sends GET .../friendList (0xC09CB0) and reads the answer
 *    with 0xC0AEF0: npId, onlineStatus, titleName, gameData. A friend whose titleName is the game's own (0x153BF10 + 0x279)
 *    is "online in this game" (3), but the menu then still says "Playing another game". With gameData, 96 bytes that every
 *    game publishes about itself, he is a player of this version (4): +0 the version, +4 what he does (1 searches, 2 plays),
 *    +5 the size of his party, +7 "may not be joined". +0x14 which map and mode. Ours says the version, +4 and +7, so "Join Party" stays hidden.
 *    The version comes from what this game publishes about itself (PUT .../presence/gameData).
 *  - The push event "np:service:friendlist:friend" makes it load the whole list again (0xC08E80).
 *  - "Invite To Party" opens the invitation window (mode 1) with the name of the friend, "INVITES" the same one in mode 2.
 *    Both wait in threads of their own, so a list may stay open as long as the player likes. */
#include "runtime.h"
#include "runtime_friends.h"
#include "runtime_match_notes.h"
#include "gpu/gow3gpu.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define SIGNED_OUT ((int32_t)0x80550006)
#define WRONG ((int32_t)0x80552902) /* SCE_NP_WEBAPI_ERROR_INVALID_ARGUMENT */
enum { OWN_TITLE = 0x153BF10 + 0x279, MOST_FRIENDS = 100, MOST_INVITES = 8, NAME = 16, NOTE_MS = 15000, ANSWERED_MS = 10000 };

static const unsigned char *game;
static wchar_t base[1024];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char friends[MOST_FRIENDS * (NAME + 8) + 1]; /* one per line, as read: the name, perhaps a space and what he does */
static char invite_ids[MOST_INVITES][17], invite_names[MOST_INVITES][17];
static int invite_count, list_changed, invites_seen, busy;
static char game_data[3][129]; /* the 96 bytes for a friend in the menu, searching, in a match: base64, or "" */
static char asks[8][48];
static int ask_count;

#ifdef _WIN32
static void window_fill(void);
static void window_draw(void);
static struct Window { Gow3Invites view; char ids[MOST_INVITES][17]; } window;
#endif

int gow3_friends_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *want = getenv("GOW3_FRIENDS");
        on = want && !strcmp(want, "1") && getenv("GOW3_PARTY_FILE") != NULL;
    }
    return on;
}

int gow3_friends_name(const char *name) {
    const size_t n = strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-");
    return n >= 1 && n <= NAME && !name[n];
}

/* One line of .friends: "<name>" or "<name> <state>". What he does: 0 menu (also when unknown), 1 search, 2 match. -1: no name. */
int gow3_friends_line(const char *line, size_t length, char name[17]) {
    char text[64] = "", first[20] = "", state[10] = "";
    if (length >= sizeof text) return -1;
    memcpy(text, line, length);
    if (sscanf(text, "%19s %9s", first, state) < 1 || !gow3_friends_name(first)) return -1;
    strcpy(name, first);
    return !strcmp(state, "search") ? 1 : !strcmp(state, "match") ? 2 : 0;
}

/* What a friend's game would publish, made from what ours does: `own` is the body {"gameData":"<base64>"}. Only the version
 * (the first four bytes) is taken over. `doing` as above. Returns 1 when `out` (129 characters) has been filled. */
int gow3_friends_game_data(char *out, const char *own, size_t length, int doing) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/", key[] = "\"gameData\":\"";
    unsigned char data[96] = {0};
    size_t at = 0;
    while (at + sizeof key - 1 + 8 <= length && memcmp(own + at, key, sizeof key - 1)) ++at;
    if (at + sizeof key - 1 + 8 > length) return 0;
    own += at + sizeof key - 1;
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        const char *digit = own[i] ? strchr(digits, own[i]) : NULL;
        if (!digit) return 0;
        bits = bits << 6 | (uint64_t)(digit - digits);
    }
    for (int i = 0; i < 4; ++i) data[i] = (unsigned char)(bits >> (40 - 8 * i));
    data[4] = (unsigned char)doing;
    data[7] = 1;
    data[0x14] = data[0x15] = 0xFF; /* which map and mode: not known, or the game would name the first ones it has */
    for (int i = 0; i < 32; ++i) {
        const unsigned three = (unsigned)data[3 * i] << 16 | (unsigned)data[3 * i + 1] << 8 | data[3 * i + 2];
        for (int k = 0; k < 4; ++k) out[4 * i + k] = digits[three >> (18 - 6 * k) & 63];
    }
    out[128] = 0;
    return 1;
}

/* The answer to GET .../friendList. `names`: one line each. `states`: the game data for each thing he can do. Returns its length, 0 when it does not fit. */
int gow3_friends_json(char *out, size_t size, const char *names, const char *title, const char states[3][129]) {
    char safe[400];
    size_t n = 0;
    int count = 0;
    /* The game's JSON reader drops bytes above 127 and turns \uXXXX into UTF-8: the sign in "The Last of Us(TM)". */
    for (const unsigned char *t = (const unsigned char *)title; *t && n + 7 < sizeof safe; ++t) {
        unsigned c = *t;
        const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (more) c &= 0x3F >> more;
        for (int i = 0; i < more && (t[1] & 0xC0) == 0x80; ++i) c = c << 6 | (*++t & 0x3F);
        if (c >= 128 && c < 0x10000) n += (size_t)sprintf(safe + n, "\\u%04x", c);
        else if (c >= 32 && c < 128) {
            if (c == '"' || c == '\\') safe[n++] = '\\';
            safe[n++] = (char)c;
        }
    }
    safe[n] = 0;
    n = (size_t)snprintf(out, size, "{\"start\":0,\"friendList\":[");
    while (*names && n < size) {
        const size_t length = strcspn(names, "\n");
        char name[NAME + 1];
        const int doing = gow3_friends_line(names, length, name);
        names += length + (names[length] == '\n');
        if (doing < 0) continue;
        const char *state = states[doing];
        n += (size_t)snprintf(out + n, size - n, "%s{\"onlineId\":\"%s\",\"npId\":\"%s\",\"presence\":{\"inContext\":"
                              "{\"onlineStatus\":\"online\",\"platform\":\"PS4\",\"titleName\":\"%s\"%s%s%s}}}", count++ ? "," : "", name, name, safe,
                              *state ? ",\"gameData\":\"" : "", state, *state ? "\"" : "");
    }
    if (n < size) n += (size_t)snprintf(out + n, size - n, "],\"size\":%d,\"totalResults\":%d}", count, count);
    return n < size ? (int)n : 0;
}

/* `<id> <name>` per line. */
int gow3_friends_invites(const char *text, char ids[][17], char names[][17], int most) {
    int count = 0;
    while (*text && count < most) {
        const size_t length = strcspn(text, "\n");
        char line[64] = "", id[18] = "", name[18] = "", more[2] = "";
        if (length < sizeof line) memcpy(line, text, length);
        text += length + (text[length] == '\n');
        if (sscanf(line, "%17s %17s %1s", id, name, more) != 2 || strlen(id) > 16 ||
            id[strspn(id, "0123456789abcdef")] || !gow3_friends_name(name)) continue;
        strcpy(ids[count], id); strcpy(names[count++], name);
    }
    return count;
}

/* ---- PSN's web interface ---- */
typedef struct { int64_t id; int what; char *body; size_t length, at; } Request;
enum { NOTHING, FRIEND_LIST, NEW_SESSION, NO_INVITES, OWN_STATE };
static Request requests[16];
static int64_t next_request = 1;
static int next_id = 1;
typedef ABI void (*PushCallback)(int32_t context, int32_t callback, const char *service, uint32_t label, const void *to,
                                 const void *from, const char *type, const char *data, size_t length, const void *more,
                                 size_t count, void *argument);
static struct { PushCallback call; void *argument; int32_t context, id; } push;

static int32_t new_id(void) { return __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED); }

ABI int32_t web_create(void) { return gow3_friends_on() ? new_id() : SIGNED_OUT; }
ABI int32_t web_register_push(int32_t context, int32_t filter, PushCallback call, void *argument) {
    (void)filter;
    if (!gow3_friends_on()) return SIGNED_OUT;
    const int32_t id = new_id();
    /* The game registers two. The one that knows the friends' list is 0xC08E80. */
    if (game && (const unsigned char *)(uintptr_t)call == game + 0xC08E80) {
        pthread_mutex_lock(&lock);
        push.call = call; push.argument = argument; push.context = context; push.id = id;
        pthread_mutex_unlock(&lock);
    }
    return id;
}
ABI int32_t web_request_create(int32_t context, const char *group, const char *path, int32_t method, const void *content,
                               int64_t *out) {
    (void)context; (void)content;
    if (!gow3_friends_on()) return SIGNED_OUT;
    if (!group || !path || !out) return WRONG;
    printf("Friends: %d %s %.120s\n", method, group, path);
    /* The shop and the activity feed get the answer they always got here. */
    if (strcmp(group, "userProfile") && strcmp(group, "sessionInvitation")) return SIGNED_OUT;
    int what = NOTHING;
    if (method == 0 && strstr(path, "/friendList")) what = FRIEND_LIST;
    else if (method == 1 && !strcmp(path, "/v1/sessions")) what = NEW_SESSION;
    else if (method == 0 && strstr(path, "/invitations")) what = NO_INVITES;
    else if (method == 2 && strstr(path, "/presence/gameData")) what = OWN_STATE;
    pthread_mutex_lock(&lock);
    Request *free_one = NULL;
    for (int i = 0; i < 16 && !free_one; ++i) if (!requests[i].id) free_one = &requests[i];
    if (free_one) *free_one = (Request){.id = next_request++, .what = what}, *out = free_one->id;
    pthread_mutex_unlock(&lock);
    return free_one ? 0 : SIGNED_OUT;
}
static Request *request_of(int64_t id) {
    for (int i = 0; id > 0 && i < 16; ++i) if (requests[i].id == id) return &requests[i];
    return NULL;
}
ABI int32_t web_request_send(int64_t id, const void *data, size_t length, void *information) {
    (void)information;
    if (!gow3_friends_on()) return SIGNED_OUT;
    pthread_mutex_lock(&lock);
    Request *r = request_of(id);
    char fresh[129];
    if (r && r->what == OWN_STATE && data && gow3_friends_game_data(fresh, data, length, 0) && strcmp(fresh, game_data[0])) {
        for (int i = 0; i < 3; ++i) gow3_friends_game_data(game_data[i], data, length, i);
        __atomic_store_n(&list_changed, 1, __ATOMIC_RELEASE); /* the list may have been loaded without it */
    }
    if (r && !r->body) {
        const size_t room = r->what == FRIEND_LIST ? 65536 : 64;
        if ((r->body = calloc(1, room))) {
            if (r->what == FRIEND_LIST) r->length = (size_t)gow3_friends_json(r->body, room, friends, (const char *)game + OWN_TITLE, game_data);
            else if (r->what == NEW_SESSION) r->length = (size_t)snprintf(r->body, room, "{\"sessionId\":\"stragglers-party\"}");
            else if (r->what == NO_INVITES) r->length = (size_t)snprintf(r->body, room, "{\"invitations\":[]}");
        }
    }
    pthread_mutex_unlock(&lock);
    return r ? 0 : WRONG;
}
ABI int32_t web_request_read(int64_t id, void *data, size_t size) {
    if (!gow3_friends_on()) return SIGNED_OUT;
    pthread_mutex_lock(&lock);
    Request *r = request_of(id);
    int32_t n = r && data ? 0 : WRONG;
    if (!n && r->body) {
        n = (int32_t)(r->length - r->at < size ? r->length - r->at : size);
        memcpy(data, r->body + r->at, (size_t)n);
        r->at += (size_t)n;
    }
    pthread_mutex_unlock(&lock);
    return n;
}
ABI int32_t web_request_delete(int64_t id) {
    pthread_mutex_lock(&lock);
    Request *r = request_of(id);
    if (r) { free(r->body); *r = (Request){0}; }
    pthread_mutex_unlock(&lock);
    return 0;
}
ABI int32_t web_status_code(int64_t id, int32_t *code) {
    (void)id;
    if (!gow3_friends_on()) return SIGNED_OUT;
    if (code) *code = 200;
    return 0;
}
/* Our "npId" is the plain name. SceNpId: the name in 16 bytes, the rest is not used here. */
ABI int32_t web_parse_np_id(const char *text, unsigned char *id) {
    if (!gow3_friends_on()) return SIGNED_OUT;
    if (!text || !id || !gow3_friends_name(text)) return WRONG;
    memset(id, 0, 36);
    memcpy(id, text, strlen(text));
    return 0;
}

void gow3_friends_callbacks(void) {
    if (!gow3_friends_on() || !__atomic_exchange_n(&list_changed, 0, __ATOMIC_ACQ_REL)) return;
    pthread_mutex_lock(&lock);
    const PushCallback call = push.call;
    void *const argument = push.argument;
    const int32_t context = push.context, id = push.id;
    pthread_mutex_unlock(&lock);
    static const char type[65] = "np:service:friendlist:friend";
    if (call) call(context, id, NULL, 0, NULL, NULL, type, NULL, 0, NULL, 0, argument);
}

/* ---- The files ---- */
#ifdef _WIN32
static int read_file(const wchar_t *suffix, char *out, size_t size) {
    wchar_t path[1100];
    DWORD got = 0;
    out[0] = 0;
    _snwprintf(path, 1099, L"%ls%ls", base, suffix); path[1099] = 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    const BOOL ok = ReadFile(file, out, (DWORD)size - 1, &got, NULL);
    CloseHandle(file);
    out[ok ? got : 0] = 0;
    for (char *from = out, *to = out;; ++from) { if (*from != '\r') *to++ = *from; if (!*from) break; }
    return ok ? 1 : -1;
}

static void ask(const char *word, const char *what) {
    pthread_mutex_lock(&lock);
    if (ask_count < 8) snprintf(asks[ask_count++], sizeof asks[0], "%s %s\n", word, what);
    pthread_mutex_unlock(&lock);
}
/* The next request, once the helper has taken the last one. */
static void write_ask(void) {
    wchar_t path[1100], fresh[1100];
    char line[48];
    _snwprintf(path, 1099, L"%ls.ask", base); path[1099] = 0;
    _snwprintf(fresh, 1099, L"%ls.asking", base); fresh[1099] = 0;
    if (!__atomic_load_n(&ask_count, __ATOMIC_ACQUIRE) || GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return;
    pthread_mutex_lock(&lock);
    memcpy(line, asks[0], sizeof line);
    pthread_mutex_unlock(&lock);
    FILE *out = _wfopen(fresh, L"wb");
    if (!out) return;
    fputs(line, out);
    if (fclose(out) || !MoveFileExW(fresh, path, 0)) return; /* never over one that waits */
    printf("Friends: asked %s", line);
    pthread_mutex_lock(&lock);
    memmove(asks[0], asks[1], sizeof asks - sizeof asks[0]);
    --ask_count;
    pthread_mutex_unlock(&lock);
}

/* A line over the picture for every new invitation, one after another. */
static void show_invitation(int place) {
    static char told[32][17], text[768], shown[17];
    static int told_at, showing;
    static ULONGLONG until;
    /* The player has just opened the list, so he knows all that are in it. */
    const int seen = __atomic_exchange_n(&invites_seen, 0, __ATOMIC_ACQ_REL);
    if (seen) {
        pthread_mutex_lock(&lock);
        for (int i = 0; i < invite_count; ++i) {
            int known = 0;
            for (int k = 0; k < 32; ++k) known |= !strcmp(told[k], invite_ids[i]);
            if (!known) strcpy(told[told_at++ % 32], invite_ids[i]);
        }
        pthread_mutex_unlock(&lock);
    }
    if (showing) {
        int waiting = 0; /* not withdrawn or answered in the launcher meanwhile */
        pthread_mutex_lock(&lock);
        for (int i = 0; i < invite_count; ++i) waiting |= !strcmp(shown, invite_ids[i]);
        pthread_mutex_unlock(&lock);
        if (GetTickCount64() < until && place != 2 && !seen && waiting) return;
        gow3gpu_note("");
        showing = 0;
    }
    if (place == 2 || runtime_match_notes_showing()) return;
    char id[17] = "", name[17] = "";
    pthread_mutex_lock(&lock);
    for (int i = 0; i < invite_count && !id[0]; ++i) {
        int known = 0;
        for (int k = 0; k < 32; ++k) known |= !strcmp(told[k], invite_ids[i]);
        if (!known) { strcpy(id, invite_ids[i]); strcpy(name, invite_names[i]); }
    }
    pthread_mutex_unlock(&lock);
    if (!id[0]) return;
    strcpy(told[told_at++ % 32], id); strcpy(shown, id);
    if (!text[0]) runtime_match_notes_text("STRAGGLERS_NOTE_INVITED", "{name} invites you to a party. Accept: INVITES, bottom right in the Factions menu.", text, sizeof text);
    char line[800];
    const char *mark = strstr(text, "{name}");
    if (mark) snprintf(line, sizeof line, "%.*s%s%s", (int)(mark - text), text, name, mark + 6);
    else snprintf(line, sizeof line, "%s", text);
    printf("Friends: invited by %s\n", name);
    gow3gpu_note(line);
    showing = 1;
    until = GetTickCount64() + NOTE_MS;
}

void gow3_friends_tick(int place) {
    static unsigned count;
    if (!game) return;
    __atomic_store_n(&busy, place == 2, __ATOMIC_RELEASE);
    if (count++ % 10 == 0) {
        static char text[8192], ids[MOST_INVITES][17], names[MOST_INVITES][17];
        if (read_file(L".friends", text, sizeof text) >= 0) {
            /* Only whole, good lines, so that nothing else has to check again. */
            static char good[sizeof friends];
            size_t n = 0;
            static const char *const doing[] = {"", " search", " match"};
            for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
                char name[NAME + 1];
                const int what = gow3_friends_line(line, strlen(line), name);
                if (what >= 0 && n + strlen(name) + 9 <= sizeof good) n += (size_t)sprintf(good + n, "%s%s\n", name, doing[what]);
            }
            good[n] = 0;
            if (strcmp(good, friends)) {
                pthread_mutex_lock(&lock);
                strcpy(friends, good);
                pthread_mutex_unlock(&lock);
                __atomic_store_n(&list_changed, 1, __ATOMIC_RELEASE);
                printf("Friends: the list has changed\n");
            }
        }
        if (read_file(L".invites", text, sizeof text) >= 0) {
            const int n = gow3_friends_invites(text, ids, names, MOST_INVITES);
            pthread_mutex_lock(&lock);
            memcpy(invite_ids, ids, sizeof ids); memcpy(invite_names, names, sizeof names);
            invite_count = n;
            if (window.view.open) {
                window_fill();
                if (place == 2) __atomic_store_n(&window.view.open, 0, __ATOMIC_RELEASE); /* a match has begun */
                window_draw();
            }
            pthread_mutex_unlock(&lock);
        }
    }
    write_ask();
    show_invitation(place);
}

/* ---- PSN's invitation window ---- */
/* Our list of the received ones, drawn by gow3_overlay.cpp over the game's own empty window. The buttons come from
 * runtime_pad.c, which keeps them from the game meanwhile. */
static struct { char id[17]; ULONGLONG until; } answered[16];
static int answered_at;

/* Caller holds the lock. The list from the file, without what the player has answered in the last seconds: the helper needs a
 * moment for it, and when it did not work the invitation comes back. The mark stays on the same invitation. */
static void window_fill(void) {
    char marked[17];
    strcpy(marked, window.view.count ? window.ids[window.view.selected] : "");
    int n = 0, at = window.view.selected;
    for (int i = 0; i < invite_count; ++i) {
        int gone = 0;
        for (int k = 0; k < 16; ++k) gone |= !strcmp(answered[k].id, invite_ids[i]) && GetTickCount64() < answered[k].until;
        if (gone) continue;
        if (!strcmp(marked, invite_ids[i])) at = n;
        strcpy(window.ids[n], invite_ids[i]); strcpy(window.view.names[n++], invite_names[i]);
    }
    window.view.count = n;
    window.view.selected = at < n ? at : n ? n - 1 : 0;
}
static void window_draw(void) { gow3gpu_invites(&window.view); }

int gow3_friends_window_open(void) { return __atomic_load_n(&window.view.open, __ATOMIC_ACQUIRE); }
void gow3_friends_window_pad(unsigned pressed) {
    if (!pressed) return;
    char id[17] = "";
    pthread_mutex_lock(&lock);
    if (window.view.open) {
        const int n = window.view.count;
        if (n && pressed & (FRIENDS_UP | FRIENDS_DOWN)) window.view.selected = (window.view.selected + (pressed & FRIENDS_UP ? n - 1 : 1)) % n;
        if (n && pressed & (FRIENDS_ACCEPT | FRIENDS_DECLINE)) {
            strcpy(id, window.ids[window.view.selected]);
            strcpy(answered[answered_at % 16].id, id);
            answered[answered_at++ % 16].until = GetTickCount64() + ANSWERED_MS;
            window_fill();
        }
        if (pressed & FRIENDS_CLOSE || (id[0] && pressed & FRIENDS_ACCEPT)) __atomic_store_n(&window.view.open, 0, __ATOMIC_RELEASE);
        window_draw();
    }
    pthread_mutex_unlock(&lock);
    if (id[0]) ask(pressed & FRIENDS_ACCEPT ? "accept" : "decline", id);
}

/* SceInvitationDialogParam: 0x30 bytes common, size, +0x34 mode, +0x48 the data. Data for sending (mode 1), as the game fills
 * it at 0xC0E31E: +0 text, +8 session, +0x10 count, +0x18 names (16 characters and a zero, 20 bytes), +0x20 "may be changed". */
int gow3_friends_send_open(const unsigned char *param) {
    if (!gow3_friends_on() || !param) return 0;
    int32_t mode;
    const unsigned char *data;
    memcpy(&mode, param + 0x34, 4); memcpy(&data, param + 0x48, 8);
    if (mode == 1 && data) {
        const char *who;
        char name[NAME + 1] = "";
        memcpy(&who, data + 0x18, 8);
        if (who) memcpy(name, who, NAME);
        printf("Friends: invitation for %.16s\n", name);
        if (gow3_friends_name(name)) ask("invite", name);
        return 0;
    }
    /* Like the parties themselves: only at the Factions page, not while searching or in a match. */
    if (mode != 2 || __atomic_load_n(&busy, __ATOMIC_ACQUIRE)) return 0;
    pthread_mutex_lock(&lock);
    window.view.count = window.view.selected = 0;
    window_fill();
    runtime_match_notes_text("STRAGGLERS_INVITES_ACCEPT", "Join", window.view.accept, sizeof window.view.accept);
    runtime_match_notes_text("STRAGGLERS_INVITES_DECLINE", "Not now", window.view.decline, sizeof window.view.decline);
    runtime_match_notes_text("STRAGGLERS_INVITES_BACK", "Back", window.view.back, sizeof window.view.back);
    runtime_match_notes_text("STRAGGLERS_INVITES_EMPTY", "No invitations", window.view.empty, sizeof window.view.empty);
    printf("Friends: INVITES opened, %d waiting\n", window.view.count);
    __atomic_store_n(&window.view.open, 1, __ATOMIC_RELEASE);
    window_draw();
    pthread_mutex_unlock(&lock);
    __atomic_store_n(&invites_seen, 1, __ATOMIC_RELEASE);
    return 1;
}
int gow3_friends_window_done(void) { return !gow3_friends_window_open(); }

void gow3_friends_start(const unsigned char *image, const wchar_t *path) {
    if (!gow3_friends_on()) return;
    wcsncpy(base, path, 1023);
    game = image;
    printf("Friends: the game's own menu, from the files of the launcher (GOW3_FRIENDS=1)\n");
}
#else
int gow3_friends_send_open(const unsigned char *param) { (void)param; return 0; }
int gow3_friends_window_done(void) { return 1; }
int gow3_friends_window_open(void) { return 0; }
void gow3_friends_window_pad(unsigned pressed) { (void)pressed; }
void gow3_friends_tick(int place) { (void)place; }
void gow3_friends_start(const unsigned char *image, const wchar_t *path) { (void)image; (void)path; }
#endif
// Stragglers Online changes on 2026-12-29. See CHANGES.md.
