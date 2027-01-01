/* Stragglers 29 Dec 2026: says in the picture what the game keeps to itself in Factions.
 *  - The host left: the others see a black screen, then the menu, and never learn why.
 *  - Idle: in a public match the game sends a player to the menu after 60 seconds without input (0x377fc0), and a host
 *    takes the match with him. A line from 45 seconds on.
 * Ten times a second a thread of its own reads the game's state; it changes nothing in the game. Whether we left the match
 * ourselves is not left to that: a hook in the game's own state change notes it. All of it only when the code that holds
 * the addresses is the known one (The Last of Us Remastered 1.11). GOW3_MATCH_NOTES=0 turns it off.
 * A private lobby of the website keeps the rule for idle players (probe_tlou.py, PRIVATE_MATCHES_PATCH, leaves the
 * question at 0x3781a1 alone), so the countdown is right there too.
 * The texts come from the launcher in its language (launcher/factions_launcher.pyw). */
#include "runtime_match_notes.h"
#include "runtime_why_left.h"
#include "runtime_host_patience.h"
#include "gpu/gow3gpu.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

enum {
    NET_STATE = 0x15c2b3c,
    MATCH_SESSION = 0x151dc30, /* g_matchSession: +0x18 set while it is up, +0x1a94 we, +0x1a98 the host */
    NET_ME = 0x15d5d40 + 0x48, /* our network player */
    SET_STATE_HOOK = 0x3afcda,
    MATCH_KIND = 0x15dee08 + 0x138, /* not 0: the rule for idle players applies (never in a private match) */
    IDLE_SECONDS = 0x1598070,
};
static const unsigned char *image;
static int checked, left;

static const struct {
    uint64_t offset;
    unsigned length;
    unsigned char expected[33];
} known[] = {
    /* the state: lea rax, [state]; lea rcx, [clock]; mov [rax], edi */
    {0x3afcc0, 16, {0x48, 0x8d, 0x05, 0x75, 0x2e, 0x21, 0x01, 0x48, 0x8d, 0x0d, 0xb2, 0xa7, 0x1b, 0x01, 0x89, 0x38}},
    /* the session: lea rdi, [session]; call IsHost */
    {0x37a57c, 12, {0x48, 0x8d, 0x3d, 0xad, 0x36, 0x1a, 0x01, 0xe8, 0xe8, 0x65, 0x62, 0x00}},
    /* IsHost: cmp qword [rdi + 0x18], 0; mov al, 1; je; mov eax, [rdi + 0x1a94]; cmp eax, [rdi + 0x1a98]; sete al; ret */
    {0x9a0b70, 25, {0x48, 0x83, 0x7f, 0x18, 0x00, 0xb0, 0x01, 0x74, 0x0f, 0x8b, 0x87, 0x94, 0x1a, 0x00, 0x00, 0x3b, 0x87,
                    0x98, 0x1a, 0x00, 0x00, 0x0f, 0x94, 0xc0, 0xc3}},
    /* our player and the counter, as in runtime_mouselook.c */
    {0x37802e, 19, {0x48, 0x8d, 0x3d, 0x0b, 0xdd, 0x25, 0x01, 0x31, 0xf6, 0xe8, 0x24, 0x4b, 0x07, 0x00, 0x48, 0x85, 0xc0,
                    0x74, 0x39}},
    {0x37815a, 33, {0xb0, 0x01, 0xc7, 0x05, 0x0a, 0xff, 0x21, 0x01, 0x00, 0x00, 0x00, 0x00, 0xeb, 0x13, 0xc5, 0xfa, 0x10,
                    0x05, 0x00, 0xff, 0x21, 0x01, 0xc5, 0xf8, 0x2e, 0x05, 0xc8, 0x62, 0xd5, 0x00, 0x0f, 0x96, 0xc0}},
    /* whether the rule applies: lea rdi, [0x15dee08]; call 0x418450; test al, al. cmp dword [rdi + 0x138], 0 */
    {0x37819a, 14, {0x48, 0x8d, 0x3d, 0x67, 0x6c, 0x26, 0x01, 0xe8, 0xaa, 0x02, 0x0a, 0x00, 0x84, 0xc0}},
    {0x418450, 11, {0x83, 0xbf, 0x38, 0x01, 0x00, 0x00, 0x00, 0x0f, 0x95, 0xc0, 0xc3}},
};

/* Everything watch() reads. */
static const struct {
    uint64_t offset, bytes;
} read_places[] = {{NET_STATE, 4}, {MATCH_SESSION + 0x18, 8}, {MATCH_SESSION + 0x1a94, 8}, {NET_ME, 8}, {MATCH_KIND, 4}, {IDLE_SECONDS, 4}};

/* A text of the launcher, UTF-8. The C library's getenv would lose what the PC's code page does not have. */
static void text_of(const char *name, const char *english, char *out, size_t size) {
    out[0] = 0;
#ifdef _WIN32
    wchar_t wide_name[64], wide[256];
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wide_name, 64)) {
        const DWORD n = GetEnvironmentVariableW(wide_name, wide, 256);
        if (n && n < 256 && !WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)size, NULL, NULL)) out[0] = 0;
    }
#else
    const char *value = getenv(name);
    if (value && strlen(value) < size) strcpy(out, value);
#endif
    if (!out[0]) snprintf(out, size, "%s", english);
}
void runtime_match_notes_text(const char *name, const char *english, char *out, size_t size) { text_of(name, english, out, size); }
static int now_shown;
int runtime_match_notes_showing(void) { return __atomic_load_n(&now_shown, __ATOMIC_ACQUIRE); }
/* `{seconds}` in a text becomes the number. */
static void fill(char *out, size_t size, const char *text, int seconds) {
    const char *mark = strstr(text, "{seconds}");
    if (mark) snprintf(out, size, "%.*s%d%s", (int)(mark - text), text, seconds, mark + 9);
    else snprintf(out, size, "%s", text);
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
}
static uint32_t word(uint64_t offset) { return __atomic_load_n((const uint32_t *)(image + offset), __ATOMIC_RELAXED); }
static uint64_t pointer(uint64_t offset) { return __atomic_load_n((const uint64_t *)(image + offset), __ATOMIC_RELAXED); }

static void *watch(void *unused) {
    (void)unused;
    char host_left[768], idle[768], ends[768], line[1600], one[800];
    static const char host_left_english[] = "The host left. The search goes on by itself.",
                      idle_english[] = "Still there? The game sends you to the menu in {seconds} s.",
                      ends_english[] = "The match ends for everyone.";
    text_of("STRAGGLERS_NOTE_HOST_LEFT", host_left_english, host_left, sizeof(host_left));
    text_of("STRAGGLERS_NOTE_IDLE", idle_english, idle, sizeof(idle));
    text_of("STRAGGLERS_NOTE_IDLE_HOST", ends_english, ends, sizeof(ends));
    const int japanese = getenv("STRAGGLERS_NOTE_JAPANESE") != NULL;
    static const char *const names[] = {"none", "the host left", "idle", "idle, as the host"};
    MatchNotes notes = {0};
    int shown = NOTE_NONE, shown_seconds = 0;
    for (;;) {
        nanosleep(&(struct timespec){0, 100000000}, NULL);
        MatchView v = {.state = (int)word(NET_STATE), .session = pointer(MATCH_SESSION + 0x18) != 0,
                       .host = word(MATCH_SESSION + 0x1a94) == word(MATCH_SESSION + 0x1a98),
                       .public_match = word(MATCH_KIND) != 0 && pointer(NET_ME) != 0,
                       .server_lost = runtime_net_server_lost_ms() < NOTE_SERVER_LOST_MS,
                       .left = __atomic_load_n(&left, __ATOMIC_ACQUIRE)};
        const uint32_t bits = word(IDLE_SECONDS);
        memcpy(&v.idle, &bits, sizeof(v.idle));
        int seconds = 0;
        const int note = match_note(&notes, &v, now_ms(), &seconds);
        if (note == shown && seconds == shown_seconds) continue;
        if (note != shown) {
            printf("Match note: %s (state %#x, idle %.1f)\n", names[note], (unsigned)v.state, (double)v.idle);
            fflush(stdout);
        }
        shown = note;
        shown_seconds = seconds;
        const int english = japanese && !gow3gpu_note_japanese(); /* no font for it here (Linux) */
        fill(one, sizeof(one), note == NOTE_HOST_LEFT ? (english ? host_left_english : host_left)
                                                      : (english ? idle_english : idle), seconds);
        if (note == NOTE_IDLE_HOST) snprintf(line, sizeof(line), "%s\n%s", one, english ? ends_english : ends);
        else snprintf(line, sizeof(line), "%s", one);
        __atomic_store_n(&now_shown, note != NOTE_NONE, __ATOMIC_RELEASE);
        gow3gpu_note(note == NOTE_NONE ? "" : line);
    }
    return NULL;
}

int runtime_match_notes_check(const unsigned char *base, int (*readable)(uint64_t offset, uint64_t bytes)) {
    const char *net = getenv("GOW3_NET_ENABLE"), *off = getenv("GOW3_MATCH_NOTES");
    if (!net || strcmp(net, "1") || (off && off[0] == '0')) return 0;
    for (unsigned i = 0; i < sizeof(known) / sizeof(known[0]); ++i)
        if (!readable(known[i].offset, known[i].length) || memcmp(base + known[i].offset, known[i].expected, known[i].length)) {
            printf("Match notes: the game's code is not the known one (%#llx), none\n", (unsigned long long)known[i].offset);
            return 0;
        }
    for (unsigned i = 0; i < sizeof(read_places) / sizeof(read_places[0]); ++i)
        if (!readable(read_places[i].offset, read_places[i].bytes)) {
            printf("Match notes: %#llx is not readable, none\n", (unsigned long long)read_places[i].offset);
            return 0;
        }
    return checked = 1;
}
int runtime_match_notes_checked(void) { return checked; }

/* On the game's thread, in 0x3afcc0 right after it has set the state: nothing slow here. */
void *__attribute__((sysv_abi)) runtime_match_notes_state(void *state, void *name, void *unused) {
    (void)name;
    (void)unused;
    const int now = (int)(uintptr_t)state;
    runtime_why_left_state(now); /* first: it writes down the limit that applied */
    runtime_host_patience_state(now);
    if (now == MATCH_UPDATE) __atomic_store_n(&left, 0, __ATOMIC_RELEASE);
    else if (now == MATCH_LEAVE_GAME || now == MATCH_RESULTS) __atomic_store_n(&left, 1, __ATOMIC_RELEASE);
    return NULL;
}

void runtime_match_notes_start(const unsigned char *base) {
    if (!checked) return;
    if (base[SET_STATE_HOOK] != 0xe9) { /* the jump of our hook */
        puts("Match notes: no hook in the game's state change, none");
        return;
    }
    image = base;
    pthread_t thread;
    if (pthread_create(&thread, NULL, watch, NULL)) return;
    pthread_detach(thread);
    puts("Match notes: a line when the host leaves, and before an idle player is sent out (GOW3_MATCH_NOTES=0: none)");
}
// Stragglers Online changes on 2026-12-29, 2026-12-30. See CHANGES.md.
