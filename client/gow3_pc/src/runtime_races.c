#ifndef _WIN32
#define _GNU_SOURCE /* process_vm_readv */
#endif
#include "runtime.h"
#include "runtime_races.h"
#include <SDL3/SDL_timer.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <sys/uio.h>
#include <unistd.h>
#endif

enum {
    WALK = 0xbc1800,           /* (loads, unloads, only ask): GenerateLoadsJob's walk */
    WALK_FIND = 0xbc1aa4,      /* its call of FIND for the request it stands on */
    FIND = 0xbbb8e0,
    /* RemoveModule: search the ring and lower the request's use count; done when it is unknown or still
     * in use; else out of the ring and into the free one. */
    REMOVE_START = 0xbbe3d0, REMOVE_SEARCH = 0xbbe3e8, REMOVE_UNKNOWN = 0xbbe415, REMOVE_USED = 0xbbe42e,
    REMOVE_DONE = 0xbbe88e, REMOVE = 0xbbe55d, REMOVE_END = 0xbbe5a0,
    /* UpdateJob: the same for a module that did not load. rcx: the request, or rax: the ring, unknown. */
    UPDATE_START = 0xbc2117, UPDATE_SEARCH = 0xbc211e, UPDATE_FOUND = 0xbc21ee, UPDATE = 0xbc21f8, UPDATE_END = 0xbc222f,
    /* AddModuleRequest: search the ring; raise the use count of a request that is there, or go on to make one.
     * cmp rcx, rax; je ADD_NEW; inc dword [rcx+0x24]. ADD_RAISED is entered from elsewhere too. */
    ADD_START = 0xbbe030, ADD_SEARCH = 0xbbe057, ADD_FOUND = 0xbbe088, ADD_RAISED = 0xbbe090, ADD_NEW = 0xbbe097, ADD_END = 0xbbe0a1,
    SEARCH_BYTES = 7,          /* mov rax, [manager + 0x28]; mov reg, [rax] */
    NOTIFY = 0xc6a820,         /* (counter, value): lock, CHANGED, unlock */
    LOCK = 0xc89c50, UNLOCK = 0xc89c70, CHANGED = 0xc875f0,
    PARTICLE_MANAGER = 0x16970f0,
    JOB_MANAGER = 0x1aa4780,
    SCRIPT_MANAGER = 0x1a7f080, /* starts with its lock */
};
static const uint32_t walk_calls[] = {0xbbfeb7, 0xbc009f, 0xbc168f, 0xbc17ac, 0xbc2733, 0xbc28c3};
/* Where a counter is lowered (lock xadd), that instruction's length, and how far on NOTIFY is
 * called or jumped to. Between the two there are only register operations. */
static const struct { uint32_t at; uint8_t length, report; } places[] = {
    {0x78bd78, 6, 9}, {0x78be9c, 6, 9}, {0x78bfb2, 6, 9}, {0x78cd05, 6, 19}, {0x78d07e, 6, 9},
    {0x78d3c4, 6, 9}, {0x78f2f7, 6, 9}, {0x78f9ea, 6, 9}, {0x78fe89, 6, 9}, {0x8cd5ab, 6, 13},
    {0x8e3d85, 6, 10}, {0x8e4120, 6, 10}, {0x8e43a4, 6, 9}, {0x97aeb0, 6, 9}, {0x97aec2, 6, 12},
    {0x97af17, 6, 9}, {0x97af29, 6, 16}, {0x97d890, 6, 9}, {0x97d8a2, 6, 12}, {0x97d8f7, 6, 9},
    {0x97d909, 6, 16}, {0xa00454, 6, 19}, {0xa00555, 6, 9}, {0xa017d0, 7, 10}, {0xa01841, 6, 12},
    {0xac8793, 6, 9}, {0xac8cd0, 6, 9}, {0xac9484, 6, 15}, {0xac963e, 6, 9}, {0xb2518a, 6, 9},
    {0xb29c12, 6, 73}, /* the GPU's events, see GPU_SET */
    {0xb810ca, 6, 9}, {0xb811fa, 6, 9}, {0xb8121a, 6, 12}, {0xb84662, 6, 9}, {0xc6898f, 6, 9},
    {0xc6cdfe, 6, 9}, {0xc6ce6a, 6, 9}, {0xc6cede, 6, 9}, {0xc6d109, 6, 9}, {0xc6d1f7, 6, 9},
    {0xc6d2ce, 6, 9}, {0xc6d3a7, 6, 9}
};
_Static_assert(sizeof(places) / sizeof(*places) == RUNTIME_COUNTER_PLACES, "43 places");
/* The handler of the GPU's events sets a counter to 0, raises or lowers it, and reports all three with one
 * call: so all three have to take the lock. xchg [rdi+0x20], rax; jmp GPU_REPORT. lock xadd [rdi+0x20], rsi. */
enum { GPU_SET = 0xb29c43, GPU_SET_BYTES = 4, GPU_RAISE = 0xb29c52, GPU_RAISE_BYTES = 6, GPU_REPORT = 0xb29c5b };

static uint32_t hash(uint32_t value, const unsigned char *at, size_t size) {
    while (size--) value = (value ^ *at++) * 0x01000193u;
    return value;
}
static uint32_t code(const unsigned char *image, uint64_t from, uint64_t to) {
    return hash(0x811c9dc5u, image + from, to - from);
}
static uint64_t target(const unsigned char *image, uint64_t at) { /* of a call or jmp rel32 */
    int32_t relative;
    memcpy(&relative, image + at + 1, 4);
    return at + 5 + (uint64_t)(int64_t)relative;
}

int runtime_module_list_matches(const unsigned char *image, uint64_t size) {
    if (size < 0x1b00000 || code(image, WALK, 0xbc1b4c) != 0x7bb945bau || code(image, REMOVE_START, REMOVE_END) != 0xe14e1472u ||
        code(image, UPDATE_START, 0xbc2232) != 0xa9848e8cu || code(image, ADD_START, ADD_END) != 0x5aa9f202u)
        return 0;
    for (size_t i = 0; i < sizeof(walk_calls) / sizeof(*walk_calls); ++i)
        if (image[walk_calls[i]] != 0xe8 || target(image, walk_calls[i]) != WALK) return 0;
    return 1;
}
int runtime_counters_match(const unsigned char *image, uint64_t size) {
    if (size < 0x1b00000 || code(image, NOTIFY, NOTIFY + 45) != 0x920dcce8u || code(image, LOCK, LOCK + 25) != 0x13c2b6cau ||
        code(image, UNLOCK, UNLOCK + 30) != 0xfb6d11d7u || code(image, CHANGED, CHANGED + 25) != 0x27a793eau)
        return 0;
    uint32_t value = 0x811c9dc5u;
    for (int i = 0; i < RUNTIME_COUNTER_PLACES; ++i) value = hash(value, image + places[i].at, places[i].report + 5u);
    return value == 0xf1ae1bbbu;
}

static int on(const char *name) {
    const char *value = getenv(name);
    return !(value && value[0] == '0');
}
struct delay { unsigned every, ms, seen, waits; const char *name; };
static struct delay walk_delay, report_delay;
static int read_delay(struct delay *delay, const char *name) {
    const char *text = getenv(name);
    memset(delay, 0, sizeof(*delay));
    delay->name = name;
    if (!text || sscanf(text, "%u,%u", &delay->every, &delay->ms) != 2) delay->every = 0;
    return delay->every != 0;
}
static void wait_now(struct delay *delay);
static void wait_sometimes(struct delay *delay) {
    if (__atomic_add_fetch(&delay->seen, 1, __ATOMIC_RELAXED) % delay->every) return;
    wait_now(delay);
}
static void wait_now(struct delay *delay) {
    const unsigned waits = __atomic_add_fetch(&delay->waits, 1, __ATOMIC_RELAXED);
    unsigned power = 1;
    while (power < waits && power < 1000000) power *= 10;
    if (power == waits) printf("%s: waited %u times\n", delay->name, waits); /* proof that the test does something */
    SDL_Delay(delay->ms);
}
static int walk_at_last;             /* GOW3_MODULE_LIST_DELAY=last,<ms> */
static const uint64_t *request_ring; /* where the game keeps the ring's address */
static ABI void walk_waits(const uint64_t *request) {
    if (!walk_at_last) wait_sometimes(&walk_delay);
    else if (request[0] == *request_ring) wait_now(&walk_delay); /* next is the ring itself: the last request */
}
static ABI void report_waits(void) { wait_sometimes(&report_delay); }

/* GOW3_MODULE_LIST_DELAY=gap,<ms>: RemoveModule stops between lowering a request's use count to 0 and taking
 * the request out. Raised meanwhile, by AddModuleRequest: that request is lost, its module never comes. */
static int gap_test;
static ABI void gap_waits(const int32_t *request) {
    static unsigned raised;
    wait_now(&walk_delay);
    if (__atomic_load_n(&request[9], __ATOMIC_RELAXED) <= 0) return;
    printf("Script modules: test, a request was raised while it was removed (%u times)\n", __atomic_add_fetch(&raised, 1, __ATOMIC_RELAXED));
}

static pthread_mutex_t module_list = PTHREAD_MUTEX_INITIALIZER;
static ABI void module_list_lock(void) { pthread_mutex_lock(&module_list); }
static ABI void module_list_unlock(void) { pthread_mutex_unlock(&module_list); }
/* The unlinking also takes the game's own lock (0 free, -1 taken), as every insertion does. */
static uint64_t *game_list_lock;
static ABI void game_list_take(void) {
    for (unsigned tries = 0;; ++tries) {
        uint64_t open = 0;
        if (__atomic_compare_exchange_n(game_list_lock, &open, UINT64_MAX, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return;
        if (tries > 10000) SDL_Delay(1);
        else __builtin_ia32_pause();
    }
}
static ABI void game_list_give(void) { __atomic_store_n(game_list_lock, 0, __ATOMIC_RELEASE); }

/* A small writer. The game's functions and ours are called through rax. */
struct writer { unsigned char *at; };
static void put(struct writer *w, const void *bytes, size_t size) { memcpy(w->at, bytes, size); w->at += size; }
#define PUT(w, ...) put(w, (const unsigned char[]){__VA_ARGS__}, sizeof((const unsigned char[]){__VA_ARGS__}))
static void put_go(struct writer *w, const void *to, int jump) {
    const uint64_t address = (uint64_t)(uintptr_t)to;
    PUT(w, 0x48, 0xb8); put(w, &address, 8);   /* mov rax, to */
    PUT(w, 0xff, jump ? 0xe0 : 0xd0);
}
static void put_call(struct writer *w, const void *to) { put_go(w, to, 0); }
/* A call from the middle of the game's code: every register is as before afterwards, except xmm. At
 * every place used here a call, or an xmm register's next write, follows before any is read. The stack
 * is aligned for the call whatever it was: two of the places come after the function's pops. */
static void put_safe_call_with(struct writer *w, const void *to, const unsigned char *arguments, size_t size) {
    PUT(w, 0x50, 0x51, 0x52, 0x56, 0x57, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53); /* rax rcx rdx rsi rdi r8-r11 */
    put(w, arguments, size);
    PUT(w, 0x55, 0x48, 0x89, 0xe5, 0x48, 0x83, 0xe4, 0xf0);  /* push rbp; mov rbp, rsp; and rsp, -16 */
    put_call(w, to);
    PUT(w, 0x48, 0x89, 0xec, 0x5d);                          /* mov rsp, rbp; pop rbp */
    PUT(w, 0x41, 0x5b, 0x41, 0x5a, 0x41, 0x59, 0x41, 0x58, 0x5f, 0x5e, 0x5a, 0x59, 0x58);
}
static void put_safe_call(struct writer *w, const void *to) { put_safe_call_with(w, to, NULL, 0); }
static int near_enough(const unsigned char *stub, const unsigned char *image) {
    const int64_t from = (int64_t)(uintptr_t)stub - (int64_t)(uintptr_t)image;
    return from > INT64_C(0xd00000) - INT32_MAX && from < INT64_C(0x7fffe000); /* every place is below 0xd00000 */
}
/* call or jmp rel32 at an image offset; the rest of the old instruction becomes nops */
static void redirect(unsigned char *image, uint64_t at, unsigned char opcode, const unsigned char *to, size_t length) {
    const int32_t relative = (int32_t)((int64_t)(uintptr_t)to - (int64_t)(uintptr_t)(image + at + 5));
    image[at] = opcode;
    memcpy(image + at + 1, &relative, 4);
    memset(image + at + 5, 0x90, length - 5);
}

static void put_back(struct writer *w, const void *to) { /* jmp [rip]: every register stays as it is */
    const uint64_t address = (uint64_t)(uintptr_t)to;
    PUT(w, 0xff, 0x25, 0, 0, 0, 0);
    put(w, &address, 8);
}
static void retarget(unsigned char *image, uint64_t at, const unsigned char *to) { /* a jcc rel32 */
    const int32_t relative = (int32_t)((int64_t)(uintptr_t)to - (int64_t)(uintptr_t)(image + at + 6));
    memcpy(image + at + 2, &relative, 4);
}
/* jcc rel32 to a place that comes later: land() fills it in */
static unsigned char *put_skip(struct writer *w, unsigned char condition) {
    PUT(w, 0x0f, condition, 0, 0, 0, 0);
    return w->at;
}
static void land(const struct writer *w, unsigned char *skip) {
    const int32_t relative = (int32_t)(w->at - skip);
    memcpy(skip - 4, &relative, 4);
}
enum { JE = 0x84, JNE = 0x85, JG = 0x8f };

int runtime_module_list_install(unsigned char *stub, unsigned char *image) {
    const int lock = on("GOW3_MODULE_LIST_LOCK");
    int delay = read_delay(&walk_delay, "GOW3_MODULE_LIST_DELAY");
    const char *text = getenv("GOW3_MODULE_LIST_DELAY");
    walk_at_last = text && sscanf(text, "last,%u", &walk_delay.ms) == 1;
    delay |= walk_at_last;
    request_ring = (const uint64_t *)(const void *)(image + SCRIPT_MANAGER + 0x28);
    gap_test = text && sscanf(text, "gap,%u", &walk_delay.ms) == 1;
    const int requests = lock && on("GOW3_MODULE_REQUEST_LOCK");
    if ((!lock && !delay && !gap_test) || !near_enough(stub, image)) return 0;
    struct writer w = {stub};
    game_list_lock = (uint64_t *)(void *)(image + SCRIPT_MANAGER);
    if (lock) {
        const unsigned char *walk = w.at;
        PUT(&w, 0x57, 0x56, 0x52);                    /* push rdi, rsi, rdx: its arguments; aligned */
        put_call(&w, (const void *)(uintptr_t)module_list_lock);
        PUT(&w, 0x5a, 0x5e, 0x5f, 0x48, 0x83, 0xec, 0x08);
        put_call(&w, image + WALK);
        PUT(&w, 0x48, 0x89, 0x04, 0x24);              /* mov [rsp], rax: its answer */
        put_call(&w, (const void *)(uintptr_t)module_list_unlock);
        PUT(&w, 0x58, 0xc3);                          /* pop rax; ret */
        for (size_t i = 0; i < sizeof(walk_calls) / sizeof(*walk_calls); ++i) redirect(image, walk_calls[i], 0xe8, walk, 5);
        /* Our lock comes before the search: a removal that waited between lowering the count and
         * unlinking would lose a request that is raised again meanwhile. The search that raises it takes
         * the lock too. */
        const uint64_t searches[] = {REMOVE_SEARCH, UPDATE_SEARCH, ADD_SEARCH};
        for (int i = 0; i < 2 + requests; ++i) {
            const unsigned char *search = w.at;
            put_safe_call(&w, (const void *)(uintptr_t)module_list_lock);
            put(&w, image + searches[i], SEARCH_BYTES);
            PUT(&w, 0xc3);
            redirect(image, searches[i], 0xe8, search, SEARCH_BYTES);
        }
        const unsigned char *nothing = w.at;          /* RemoveModule: unknown, or still in use */
        put_safe_call(&w, (const void *)(uintptr_t)module_list_unlock);
        put_back(&w, image + REMOVE_DONE);
        retarget(image, REMOVE_UNKNOWN, nothing);
        retarget(image, REMOVE_USED, nothing);
        const unsigned char *removal = w.at;
        if (gap_test) put_safe_call_with(&w, (const void *)(uintptr_t)gap_waits, (const unsigned char[]){0x4c, 0x89, 0xef}, 3); /* mov rdi, r13 */
        put_safe_call(&w, (const void *)(uintptr_t)game_list_take);
        unsigned char *wanted = NULL;
        if (requests) {                               /* raised by the one place that holds only the game's lock (0xbbf3de) */
            PUT(&w, 0x41, 0x83, 0x7d, 0x24, 0x00);    /* cmp dword [r13+0x24], 0 */
            wanted = put_skip(&w, JG);
        }
        put(&w, image + REMOVE, REMOVE_END - REMOVE); /* the game's own instructions; none depends on its place */
        put_safe_call(&w, (const void *)(uintptr_t)game_list_give);
        put_safe_call(&w, (const void *)(uintptr_t)module_list_unlock);
        put_back(&w, image + REMOVE_END);
        if (wanted) {                                 /* nothing is unloaded yet: leave as for a request in use */
            land(&w, wanted);
            put_safe_call(&w, (const void *)(uintptr_t)game_list_give);
            put_safe_call(&w, (const void *)(uintptr_t)module_list_unlock);
            put_back(&w, image + REMOVE_DONE);
        }
        redirect(image, REMOVE, 0xe9, removal, 5);

        if (requests) {
            const unsigned char *found = w.at;
            PUT(&w, 0x48, 0x39, 0xc1);                /* cmp rcx, rax */
            unsigned char *none = put_skip(&w, JE);
            PUT(&w, 0xff, 0x41, 0x24);                /* inc dword [rcx+0x24] */
            put_safe_call(&w, (const void *)(uintptr_t)module_list_unlock);
            put_back(&w, image + ADD_RAISED);
            land(&w, none);
            put_safe_call(&w, (const void *)(uintptr_t)module_list_unlock);
            put_back(&w, image + ADD_NEW);
            redirect(image, ADD_FOUND, 0xe9, found, 5);
        }

        const unsigned char *update = w.at;           /* UpdateJob: lowered and taken out under both locks at once */
        PUT(&w, 0x48, 0x39, 0xc1);                    /* cmp rcx, rax */
        unsigned char *unknown = put_skip(&w, JE);
        put_safe_call(&w, (const void *)(uintptr_t)game_list_take);
        PUT(&w, 0xff, 0x49, 0x24);                    /* dec dword [rcx+0x24] */
        unsigned char *used = put_skip(&w, JNE);
        put(&w, image + UPDATE, UPDATE_END - UPDATE);
        land(&w, used);
        put_safe_call(&w, (const void *)(uintptr_t)game_list_give);
        land(&w, unknown);
        put_safe_call(&w, (const void *)(uintptr_t)module_list_unlock);
        put_back(&w, image + UPDATE_END);
        redirect(image, UPDATE_FOUND, 0xe9, update, UPDATE - UPDATE_FOUND);
        puts("Script modules: the list of requests is not changed while a job walks it");
        if (requests) puts("Script modules: a request cannot get lost while its module is removed");
    } else if (gap_test) {                            /* the stop alone, in the game's own code */
        const unsigned char *removal = w.at;
        put_safe_call_with(&w, (const void *)(uintptr_t)gap_waits, (const unsigned char[]){0x4c, 0x89, 0xef}, 3);
        put(&w, image + REMOVE, REMOVE_END - REMOVE);
        put_back(&w, image + REMOVE_END);
        redirect(image, REMOVE, 0xe9, removal, 5);
    }
    if (gap_test) printf("Script modules: test, a removal stops for %u ms after lowering the use count\n", walk_delay.ms);
    if (delay) {
        const unsigned char *step = w.at;
        PUT(&w, 0x57, 0x4c, 0x89, 0xf7);              /* push rdi: the module's id; mov rdi, r14: its request; aligned */
        put_call(&w, (const void *)(uintptr_t)walk_waits);
        PUT(&w, 0x5f);
        put_go(&w, image + FIND, 1);
        redirect(image, WALK_FIND, 0xe8, step, 5);
        if (walk_at_last) printf("Script modules: test, the walk stops for %u ms at the last request\n", walk_delay.ms);
        else printf("Script modules: test, one in %u steps of the walk stops for %u ms\n", walk_delay.every, walk_delay.ms);
    }
    return 1;
}

static const unsigned char *races_image;
void runtime_races_set_image(const unsigned char *image) { races_image = image; }

static int copy(void *to, uint64_t from, size_t size) { /* in a crash: a bad address must not fault again */
#ifdef _WIN32
    SIZE_T got = 0;
    return ReadProcessMemory(GetCurrentProcess(), (const void *)(uintptr_t)from, to, size, &got) && got == size;
#else
    struct iovec local = {to, size}, remote = {(void *)(uintptr_t)from, size};
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == (ssize_t)size;
#endif
}
/* GOW3_COUNTER_REPORT_DELAY=zero,<ms>,<every>[,<place>]: only reports of 0, of one place if named. After the
 * stop: is the counter one of the particle frame's now? Then its jobs would be woken by this report. */
static struct { int on, hunt; unsigned patience; uint32_t place; } zero_test;
static uint32_t place_at(unsigned i) { return i < RUNTIME_COUNTER_PLACES ? places[i].at : i == RUNTIME_COUNTER_PLACES ? GPU_SET : GPU_RAISE; }
/* Which of the particle frame's counters this is now, or -1. `gate`: the value of the gate before that step */
static int particle_counter(const int64_t *value, int64_t *gate) {
    uint64_t engine, frame, table, counters[27];
    if (!races_image || !copy(&engine, (uint64_t)(uintptr_t)races_image + PARTICLE_MANAGER, 8) || !engine ||
        !copy(&frame, engine + 0x70, 8) || !frame || !copy(&table, frame + 0x88, 8) || !copy(counters, table, sizeof(counters))) return -1;
    for (int i = 0; i < 27; ++i)
        if (counters[i] + 0x20 == (uint64_t)(uintptr_t)value) {
            if (gate && (i > 12 || !copy(gate, counters[13 + i] + 0x20, 8))) *gate = 1;
            return i;
        }
    return -1;
}
/* The pool of counters (0xc6a740): base at +0xc00, 0x80 bytes each, one bit each from +0xb00, 1: in use */
static int counter_free(const int64_t *value) {
    uint64_t manager, base, bits;
    if (!copy(&manager, (uint64_t)(uintptr_t)races_image + JOB_MANAGER, 8) || !copy(&base, manager + 0xc00, 8)) return 0;
    const uint64_t index = ((uint64_t)(uintptr_t)value - 0x20 - base) / 0x80;
    return index < 4096 && copy(&bits, manager + 0xb00 + index / 64 * 8, 8) && !(bits >> index % 64 & 1);
}
/* =hunt,<ms>[,<us>[,<every>[,<place>]]]: hold a report of 0 until its counter is one of a new particle frame, at the worst moment: the
 * jobs of one of the two last steps before "done" are at work (J3 or J4 above 0, their gate open). At once if nobody frees the counter within <us>
 * (2000: a thread that polls a counter looks once in a millisecond). */
static void zero_hunts(uint32_t place, const int64_t *value) {
    static unsigned freed[RUNTIME_COUNTER_PLACES + 2], hits;
    if (particle_counter(value, NULL) >= 0 || __atomic_add_fetch(&report_delay.seen, 1, __ATOMIC_RELAXED) % report_delay.every) return;
    const unsigned held = __atomic_add_fetch(&report_delay.waits, 1, __ATOMIC_RELAXED);
    if (held == 100 || held == 1000 || held == 10000) printf("%s: waited %u times\n", report_delay.name, held);
    const uint64_t start = SDL_GetTicksNS();
    int gone = 0;
    for (;;) {
        const uint64_t waited = SDL_GetTicksNS() - start;
        if (!gone && (counter_free(value) || particle_counter(value, NULL) >= 0)) {
            gone = 1;
            const unsigned count = __atomic_add_fetch(&freed[place], 1, __ATOMIC_RELAXED);
            if (count <= 3 || count % 1000 == 0)
                printf("Job system: test, the counter of %#x was freed before its report of 0 (%u times)\n", (unsigned)place_at(place), count);
        }
        if (waited > (gone ? report_delay.ms * UINT64_C(1000000) : zero_test.patience * UINT64_C(1000))) return;
        int64_t gate = 1;
        const int now = gone ? particle_counter(value, &gate) : -1;
        if ((now == 3 || now == 4) && gate <= 0 && __atomic_load_n(value, __ATOMIC_RELAXED) > 0) {
            const unsigned count = __atomic_add_fetch(&hits, 1, __ATOMIC_RELAXED);
            if (count <= 20 || count % 100 == 0)
                printf("Job system: test, a report of 0 from %#x comes %u us late and meets J%d (hit %u)\n", (unsigned)place_at(place),
                       (unsigned)(waited / 1000), now, count);
            return;
        }
        for (int i = 0; i < 20; ++i) __builtin_ia32_pause();
    }
}
static ABI void zero_waits(uint32_t place, const int64_t *value) {
    static unsigned hits[RUNTIME_COUNTER_PLACES + 2];
    if (__atomic_load_n(value, __ATOMIC_RELAXED) || (zero_test.place && zero_test.place != place_at(place))) return;
    if (zero_test.hunt) { zero_hunts(place, value); return; }
    const unsigned before = __atomic_load_n(&report_delay.waits, __ATOMIC_RELAXED);
    wait_sometimes(&report_delay);
    if (before == __atomic_load_n(&report_delay.waits, __ATOMIC_RELAXED)) return;
    uint64_t engine, frame, table, counter;
    if (!races_image || !copy(&engine, (uint64_t)(uintptr_t)races_image + PARTICLE_MANAGER, 8) || !engine ||
        !copy(&frame, engine + 0x70, 8) || !frame || !copy(&table, frame + 0x88, 8)) return;
    for (unsigned i = 0; i < 27; ++i) {
        if (!copy(&counter, table + i * 8, 8) || counter + 0x20 != (uint64_t)(uintptr_t)value) continue;
        const unsigned count = __atomic_add_fetch(&hits[place], 1, __ATOMIC_RELAXED);
        if (count <= 5 || count % 100 == 0)
            printf("Job system: test, a late report of 0 from %#x met the particle counter %c%u (%u times)\n",
                   (unsigned)place_at(place), i < 13 ? 'J' : 'G', i < 13 ? i : i - 13, count);
        return;
    }
}
/* lea rsi, [the counter's value], from the instruction that changes it; mov edi, place */
static size_t zero_arguments(unsigned char *to, const unsigned char *change, size_t size, uint32_t place) {
    const int locked = change[0] == 0xf0;                         /* lock xadd: f0 rex 0f c1 modrm; xchg: rex 87 modrm */
    const size_t modrm = locked ? 4 : 2, rest = size - modrm - 1;
    to[0] = (unsigned char)(0x48 | (change[locked] & 1));
    to[1] = 0x8d;
    to[2] = (unsigned char)((change[modrm] & 0xc7) | 6 << 3);
    memcpy(to + 3, change + modrm + 1, rest);
    to[3 + rest] = 0xbf;
    memcpy(to + 4 + rest, &place, 4);
    return 8 + rest;
}

/* call lock; the game's instruction that changes the counter; call the test's delay */
static const unsigned char *put_place(struct writer *w, const unsigned char *const helpers[2], const unsigned char *change, size_t size,
                                      uint32_t index) {
    unsigned char arguments[16], original[8];
    memcpy(original, change, size); /* the caller patches the image afterwards */
    const unsigned char *const place = w->at;
    for (int k = 0; k < 2; ++k) {
        if (k) put(w, original, size);
        if (k && zero_test.on)
            put_safe_call_with(w, (const void *)(uintptr_t)zero_waits, arguments, zero_arguments(arguments, original, size, index));
        if (!helpers[k]) continue;
        const int32_t relative = (int32_t)(helpers[k] - (w->at + 5));
        PUT(w, 0xe8);
        put(w, &relative, 4);
    }
    return place;
}

int runtime_counters_install(unsigned char *stub, unsigned char *image) {
    const int lock = on("GOW3_COUNTER_LOCK");
    int delay = read_delay(&report_delay, "GOW3_COUNTER_REPORT_DELAY");
    const char *text = getenv("GOW3_COUNTER_REPORT_DELAY");
    unsigned place = 0;
    memset(&zero_test, 0, sizeof(zero_test));
    zero_test.on = text && sscanf(text, "zero,%u,%u,%x", &report_delay.ms, &report_delay.every, &place) >= 2 && report_delay.every;
    zero_test.place = place;
    zero_test.patience = 2000;
    if (text && sscanf(text, "hunt,%u,%u,%u,%x", &report_delay.ms, &zero_test.patience, &report_delay.every, &zero_test.place) >= 1) zero_test.on = zero_test.hunt = 1;
    if (zero_test.hunt && !report_delay.every) report_delay.every = 1;
    delay |= zero_test.on;
    if ((!lock && !delay) || !near_enough(stub, image)) return 0;
    struct writer w = {stub};
    const unsigned char *helpers[2] = {NULL, NULL}, *report = NULL;
    const void *const calls[2] = {image + LOCK, (const void *)(uintptr_t)report_waits};
    for (int i = 0; i < 2; ++i) {
        if (!(i ? delay && !zero_test.on : lock)) continue;
        helpers[i] = w.at;
        put_safe_call(&w, calls[i]);
        PUT(&w, 0xc3);
    }
    if (lock) {                                       /* NOTIFY without taking the lock again */
        report = w.at;
        PUT(&w, 0x48, 0x83, 0xec, 0x08);
        put_call(&w, image + CHANGED);
        PUT(&w, 0x48, 0x83, 0xc4, 0x08);
        put_go(&w, image + UNLOCK, 1);
    }
    for (int i = 0; i < RUNTIME_COUNTER_PLACES; ++i) {
        const unsigned char *place = put_place(&w, helpers, image + places[i].at, places[i].length, (uint32_t)i);
        PUT(&w, 0xc3);
        redirect(image, places[i].at, 0xe8, place, places[i].length);
        const uint64_t at = places[i].at + places[i].report;
        if (report) redirect(image, at, image[at], report, 5);
    }
    const unsigned char *set = put_place(&w, helpers, image + GPU_SET, GPU_SET_BYTES, RUNTIME_COUNTER_PLACES);
    put_back(&w, image + GPU_REPORT);
    redirect(image, GPU_SET, 0xe9, set, GPU_SET_BYTES + 2);
    const unsigned char *raise = put_place(&w, helpers, image + GPU_RAISE, GPU_RAISE_BYTES, RUNTIME_COUNTER_PLACES + 1);
    PUT(&w, 0xc3);
    redirect(image, GPU_RAISE, 0xe8, raise, GPU_RAISE_BYTES);
    if (lock) puts("Job system: counters are lowered and reported under one lock");
    if (zero_test.hunt) printf("Job system: test, reports of 0 wait up to %u ms for a new particle frame to use their counter\n", report_delay.ms);
    else if (zero_test.on && zero_test.place) printf("Job system: test, one in %u reports of 0 from %#x waits for %u ms\n", report_delay.every,
                                                (unsigned)zero_test.place, report_delay.ms);
    else if (delay) printf("Job system: test, one in %u reports%s waits for %u ms\n", report_delay.every, zero_test.on ? " of 0" : "",
                           report_delay.ms);
    return 1;
}

/* particle-engine.cpp and particle-setup.cpp: J0-J12 count the jobs of each step, G0-G13 are the gates
 * between the steps, one more counter of the engine ends at -frame when the frame is done. J3 = 0 lowers G4
 * (from 1), G4 = 0 starts the copying (J4 = 1), J4 = 0 lowers the engine's counter. "1 Update jobs still
 * running" is J3 = 1 when the engine's counter says the frame is done, so one link came too early:
 *                                             at the fault   once J3 is 0
 *   one lowering too many: of G4              G4 0           G4 -1
 *                          of J4              G4 1           J4 -1
 *                          of the engine's    G4 1           engine below -frame
 *   a stale report of 0:   for J3             G4 0           all as in a good frame
 *                          for G4 or J4       G4 1           all as in a good frame
 * So G4 = 1 at the fault only says that G4 was not lowered early, G4 = 0 fits both kinds. What tells them
 * apart is a value too low afterwards: one lowering too many, runtime_jobs.h. None: a stale report, 2. above.
 * While J3 or J4 is not 0 nothing is decided. */
struct particles { int known; uint64_t read; int64_t frame, engine, counters[27]; };
static struct particles at_fault;
static void particles_read(struct particles *p) {
    uint64_t engine, frame, counters, done, counter;
    memset(p, 0, sizeof(*p));
    if (!races_image || !copy(&engine, (uint64_t)(uintptr_t)races_image + PARTICLE_MANAGER, 8) || !engine ||
        !copy(&frame, engine + 0x70, 8) || !frame || !copy(&counters, frame + 0x88, 8) || !copy(&p->frame, frame + 8, 8) ||
        !copy(&done, engine, 8) || !copy(&p->engine, done + 0x20, 8)) return;
    for (unsigned i = 0; i < 27; ++i)
        if (copy(&counter, counters + i * 8, 8) && copy(&p->counters[i], counter + 0x20, 8)) p->read |= 1u << i;
    p->known = 1;
}
static void particles_print(const struct particles *p, const char *when) {
    static const char *const names[] = {"setup pre-update", "pre-update", "setup update", "update", "copy", "setup render",
                                        "", "", "setup cull", "cull", "setup sort", "sort", ""};
    char line[1400];
    int n = snprintf(line, sizeof(line), "Particle counters %s: frame %" PRId64 ", engine %" PRId64 ";", when, p->frame, p->engine);
    for (unsigned i = 0; i < 27 && n < (int)sizeof(line) - 60; ++i) {
        n += snprintf(line + n, sizeof(line) - n, i < 13 ? " J%u%s%s " : " G%u%s%s ", i < 13 ? i : i - 13,
                      i < 13 && names[i][0] ? " " : "", i < 13 ? names[i] : "");
        if (p->read >> i & 1) n += snprintf(line + n, sizeof(line) - n, "%" PRId64 ",", p->counters[i]);
        else n += snprintf(line + n, sizeof(line) - n, "unreadable,");
    }
    line[n - 1] = '\n';
#ifdef _WIN32
    _write(2, line, (unsigned)n); /* not through stdio: another crashed thread may hold its lock */
#else
    ssize_t written = write(2, line, (size_t)n); (void)written;
#endif
}
static void pause_ms(unsigned ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    const struct timespec time = {0, (long)ms * 1000000};
    nanosleep(&time, NULL);
#endif
}
void runtime_particles_snapshot(void) { particles_read(&at_fault); }
void runtime_particles_report(void) {
    if (!at_fault.known) return;
    particles_print(&at_fault, "at the fault");
    /* The other workers go on. Wait for the last update and copy job, then for the signal behind it. */
    struct particles later;
    for (int i = 0; particles_read(&later), i < 100 && later.known && (later.counters[3] > 0 || later.counters[4] > 0); ++i) pause_ms(10);
    pause_ms(200);
    particles_read(&later);
    if (!later.known) return;
    particles_print(&later, "afterwards");
    /* Only for "jobs still running": the frame was called done while a job of its last steps was left. In any
     * other crash the counters are simply on their way, or already another frame's. */
    if (at_fault.engine > -at_fault.frame || later.frame != at_fault.frame ||
        (at_fault.counters[3] <= 0 && at_fault.counters[4] <= 0)) return;
    const char *verdict = later.counters[3] > 0 || later.counters[4] > 0 ? "J3 or J4 did not reach 0: undecided\n" :
        later.counters[13 + 4] < 0 || later.counters[4] < 0 || later.engine < -later.frame ? "one lowering too many\n" :
        "no value too low: a stale report\n";
#ifdef _WIN32
    _write(2, verdict, (unsigned)strlen(verdict));
#else
    ssize_t written = write(2, verdict, strlen(verdict)); (void)written;
#endif
}
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
