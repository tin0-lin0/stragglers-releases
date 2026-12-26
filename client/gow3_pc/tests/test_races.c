/* The stubs of runtime_races.c on stand-ins for the game's functions, with real threads for the locks.
 * With a file name (our prepared 1.11 image, never part of the repository) also the checks of the code. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
/* Every lock and release of the fixes is counted, and a release without a lock ends the test. */
static int locks, releases;
static int counted_lock(pthread_mutex_t *mutex) {
    const int result = pthread_mutex_lock(mutex);
    __atomic_add_fetch(&locks, 1, __ATOMIC_RELAXED);
    return result;
}
static int counted_unlock(pthread_mutex_t *mutex) {
    if (pthread_mutex_trylock(mutex) == 0) { puts("a release without a lock"); exit(1); }
    __atomic_add_fetch(&releases, 1, __ATOMIC_RELAXED);
    return pthread_mutex_unlock(mutex);
}
#define pthread_mutex_lock counted_lock
#define pthread_mutex_unlock counted_unlock
#include "../src/runtime_races.c"
#undef pthread_mutex_lock
#undef pthread_mutex_unlock
#undef NDEBUG
#include <assert.h>
#include <stddef.h>
#ifndef _WIN32
#include <sys/mman.h>
#endif

enum { IMAGE = 0x1b00000 };
struct counter { uint64_t before[4]; int64_t value; };
static unsigned char *image;
static char calls[16];
static struct counter counter;
static struct { void *counter; int64_t value; } reported;
static pthread_mutex_t scheduler = PTHREAD_MUTEX_INITIALIZER;
static int aligned = 1;
#define ENTERED() (aligned &= ((uintptr_t)__builtin_frame_address(0) & 15) == 0)

static void note(char what) { calls[strlen(calls)] = what; }
static ABI void game_lock(void) { ENTERED(); pthread_mutex_lock(&scheduler); note(counter.value == 5 ? 'L' : 'l'); }
static ABI void game_unlock(void) { ENTERED(); note('U'); pthread_mutex_unlock(&scheduler); }
static ABI void game_changed(void *at, int64_t value) { ENTERED(); reported.counter = at; reported.value = value; note('c'); }
static ABI void game_notify(void *at, int64_t value) { game_lock(); game_changed(at, value); game_unlock(); }

static void environment(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    value ? setenv(name, value, 1) : unsetenv(name);
#endif
}
static unsigned char *executable(size_t size) {
#ifdef _WIN32
    unsigned char *p = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    assert(p);
#else
    unsigned char *p = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(p != MAP_FAILED);
#endif
    return p;
}
static void go(uint64_t at, const void *to) { struct writer w = {image + at}; put_go(&w, to, 1); }
static void rel32(uint64_t at, unsigned char opcode, uint64_t to) { redirect(image, at, opcode, image + to, 5); }

/* Runs guest code at `to` with these registers and gives them back when it returns. The stack is aligned as
 * at the start of a function; `skew` 8 moves it to where a function makes calls. `pops`: bytes the code
 * takes from the stack before it returns. */
struct registers { uint64_t rax, rcx, rdx, rsi, rdi, r8, r9, r10, r11, rbx, r12, r13, r14, r15, rbp; };
static void run_popping(const void *to, struct registers *r, uint64_t skew, uint64_t pops) {
    __asm__ volatile(
        "lea -128(%%rsp), %%rsp\n push %%rbp\n mov %%rsp, %%rbp\n and $-16, %%rsp\n sub $1024, %%rsp\n sub %2, %%rsp\n"
        "push %%rbp\n push %%rbp\n push %1\n push %1\n lea 1f(%%rip), %%rax\n push %%rax\n"
        "2: test %3, %3\n jz 3f\n push $0x77\n sub $8, %3\n jmp 2b\n3: push %0\n"
        "mov %1, %%rax\n mov 8(%%rax), %%rcx\n mov 16(%%rax), %%rdx\n mov 24(%%rax), %%rsi\n mov 32(%%rax), %%rdi\n"
        "mov 40(%%rax), %%r8\n mov 48(%%rax), %%r9\n mov 56(%%rax), %%r10\n mov 64(%%rax), %%r11\n mov 72(%%rax), %%rbx\n"
        "mov 80(%%rax), %%r12\n mov 88(%%rax), %%r13\n mov 96(%%rax), %%r14\n mov 104(%%rax), %%r15\n mov 112(%%rax), %%rbp\n"
        "mov (%%rax), %%rax\n ret\n1:\n"
        "xchg %%rax, (%%rsp)\n mov %%rcx, 8(%%rax)\n mov %%rdx, 16(%%rax)\n mov %%rsi, 24(%%rax)\n mov %%rdi, 32(%%rax)\n"
        "mov %%r8, 40(%%rax)\n mov %%r9, 48(%%rax)\n mov %%r10, 56(%%rax)\n mov %%r11, 64(%%rax)\n mov %%rbx, 72(%%rax)\n"
        "mov %%r12, 80(%%rax)\n mov %%r13, 88(%%rax)\n mov %%r14, 96(%%rax)\n mov %%r15, 104(%%rax)\n mov %%rbp, 112(%%rax)\n"
        "pop %%rcx\n mov %%rcx, (%%rax)\n pop %%rcx\n pop %%rsp\n pop %%rbp\n lea 128(%%rsp), %%rsp\n"
        : "+D"(to), "+S"(r), "+d"(skew), "+c"(pops) :
        : "rax", "rbx", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4",
          "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "cc", "memory");
}
static void run(const void *to, struct registers *r, uint64_t skew) { run_popping(to, r, skew, 0); }

/* ---- counters ---- */
/* The GPU's handler: xchg [rdi+0x20], rax or lock xadd [rdi+0x20], rsi; inc rsi, then the same report. */
static void gpu_code(void) {
    memcpy(image + GPU_SET, (const unsigned char[]){0x48, 0x87, 0x47, 0x20, 0xeb, GPU_REPORT - GPU_SET - 6}, 6);
    memcpy(image + GPU_RAISE, (const unsigned char[]){0xf0, 0x48, 0x0f, 0xc1, 0x77, 0x20, 0x48, 0xff, 0xc6}, 9);
}
static void counter_code(void) {
    memset(image + 0x780000, 0xcc, 0x580000);
    go(NOTIFY, (const void *)(uintptr_t)game_notify); go(LOCK, (const void *)(uintptr_t)game_lock);
    go(UNLOCK, (const void *)(uintptr_t)game_unlock); go(CHANGED, (const void *)(uintptr_t)game_changed);
    for (int i = 0; i < RUNTIME_COUNTER_PLACES; ++i) {
        static const unsigned char by_rdi[] = {0xf0, 0x48, 0x0f, 0xc1, 0x77, 0x20}; /* lock xadd [rdi+0x20], rsi */
        static const unsigned char by_r12[] = {0xf0, 0x49, 0x0f, 0xc1, 0x74, 0x24, 0x20}; /* lock xadd [r12+0x20], rsi */
        unsigned char *p = image + places[i].at;
        memcpy(p, places[i].length == 7 ? by_r12 : by_rdi, places[i].length);
        memset(p + places[i].length, 0x90, places[i].report - places[i].length);
        memcpy(p + places[i].length, (const unsigned char[]){0x48, 0xff, 0xce}, 3); /* dec rsi */
        if (places[i].report > 20) memcpy(p + 9, (const unsigned char[]){0xeb, places[i].report - 11}, 2); /* jmp to the report */
        /* called, or left through it as the last thing a function does */
        rel32(places[i].at + places[i].report, i % 2 ? 0xe9 : 0xe8, NOTIFY);
        if (i % 2 == 0) p[places[i].report + 5] = 0xc3;
    }
    rel32(GPU_REPORT, 0xe8, NOTIFY);
    image[GPU_REPORT + 5] = 0xc3;
    gpu_code();
}
static void try_gpu(const char *order) {
    const uint64_t at[] = {GPU_SET, GPU_RAISE};
    for (int i = 0; i < 2; ++i) {
        struct registers r = {.rsi = i ? 1 : 0, .rdi = (uint64_t)(uintptr_t)&counter};
        memset(calls, 0, sizeof(calls)); counter.value = 5;
        run(image + at[i], &r, 8);
        assert(!strcmp(calls, order) && counter.value == (i ? 6 : 0) && reported.value == counter.value);
        assert(pthread_mutex_trylock(&scheduler) == 0);
        pthread_mutex_unlock(&scheduler);
    }
}
static void try_places(const char *order) {
    try_gpu(order);
    for (int i = 0; i < RUNTIME_COUNTER_PLACES; ++i) {
        {   /* A plain call of NOTIFY needs an aligned stack, the jump one that a function starts with. */
            const uint64_t skew = image[places[i].at + places[i].report] == 0xe9 ? 0 : 8;
            struct registers in = {1, 2, 3, (uint64_t)-1, (uint64_t)(uintptr_t)&counter, 6, 7, 8, 9, 10,
                                   (uint64_t)(uintptr_t)&counter, 12, 13, 14, 15}, out = in;
            memset(calls, 0, sizeof(calls)); memset(&reported, 0, sizeof(reported)); counter.value = 5;
            run(image + places[i].at, &out, skew);
            if (strcmp(calls, order) || counter.value != 4 || reported.counter != &counter || reported.value != 4) {
                printf("place %#x: %s instead of %s, counter %lld, reported %lld\n", (unsigned)places[i].at, calls, order,
                       (long long)counter.value, (long long)reported.value);
                abort();
            }
            assert(out.rbx == in.rbx && out.r12 == in.r12 && out.r13 == in.r13 && out.r14 == in.r14 && out.r15 == in.r15);
            assert(pthread_mutex_trylock(&scheduler) == 0); /* free again */
            pthread_mutex_unlock(&scheduler);
        }
    }
    assert(aligned);
}
/* Between the lowering and the report all registers must survive, not only those a call keeps. */
static void try_registers(void) {
    unsigned char *p = image + places[0].at + places[0].length; /* leave before the report */
    unsigned char kept[14];
    memcpy(kept, p, sizeof(kept));
    p[0] = 0xc3;
    struct registers in = {0x11, 0x22, 0x33, (uint64_t)-1, (uint64_t)(uintptr_t)&counter, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee,
                           0xff}, out = in;
    counter.value = 5;
    run(image + places[0].at, &out, 0);
    in.rsi = 5; /* what xadd gives */
    assert(!memcmp(&in, &out, sizeof(in)) && counter.value == 4);
    pthread_mutex_unlock(&scheduler); /* taken by the lowering */
    memcpy(p, kept, sizeof(kept));
}

/* ---- the race itself, with threads: a place that lowers to 0, a poller that reuses the counter ---- */
static volatile int stop_race;
static volatile int64_t wrong_wakes;
static struct counter shared;
static volatile int64_t generation_value;
static ABI void race_changed(void *at, int64_t value) { /* a new user waits for 0 while its value is not */
    struct counter *c = at;
    if (value == 0 && __atomic_load_n(&c->value, __ATOMIC_SEQ_CST) != 0) __atomic_add_fetch(&wrong_wakes, 1, __ATOMIC_RELAXED);
}
static ABI void race_lock(void) { pthread_mutex_lock(&scheduler); }
static ABI void race_unlock(void) { pthread_mutex_unlock(&scheduler); }
static ABI void race_notify(void *at, int64_t value) { race_lock(); race_changed(at, value); race_unlock(); }
static void *poller(void *unused) {
    (void)unused;
    while (!stop_race) {
        if (__atomic_load_n(&shared.value, __ATOMIC_SEQ_CST)) { SDL_DelayNS(1000); continue; }
        /* 0: the old user is done, the counter is the next one's at once. That one starts to wait under
         * the scheduler's lock, as in the game: its wait and the value count from there. */
        pthread_mutex_lock(&scheduler);
        __atomic_store_n(&shared.value, 1, __ATOMIC_SEQ_CST);
        pthread_mutex_unlock(&scheduler);
        __atomic_add_fetch(&generation_value, 1, __ATOMIC_SEQ_CST);
    }
    return NULL;
}
static int64_t race(const char *lock) {
    counter_code();
    go(NOTIFY, (const void *)(uintptr_t)race_notify); go(LOCK, (const void *)(uintptr_t)race_lock);
    go(UNLOCK, (const void *)(uintptr_t)race_unlock); go(CHANGED, (const void *)(uintptr_t)race_changed);
    environment("GOW3_COUNTER_LOCK", lock); environment("GOW3_COUNTER_REPORT_DELAY", "1,2");
    unsigned char *stub = executable(RUNTIME_RACES_STUB_BYTES);
    assert(runtime_counters_install(stub, image));
    pthread_t thread;
    stop_race = 0; wrong_wakes = 0; generation_value = 0; shared.value = 1;
    assert(!pthread_create(&thread, NULL, poller, NULL));
    for (int i = 0; i < 40; ++i) {
        struct registers in = {.rsi = (uint64_t)-1, .rdi = (uint64_t)(uintptr_t)&shared};
        const int64_t before = generation_value;
        run(image + places[0].at, &in, 8);
        while (generation_value == before) SDL_DelayNS(1000);
    }
    stop_race = 1;
    pthread_join(thread, NULL);
    return wrong_wakes;
}

/* ---- the module list ---- */
struct request { struct request *next, *before; uint32_t id, unused[4]; int32_t count; };
static struct request used, unused, requests[8];
static uint64_t manager[8]; /* +0x28: the ring */
static struct registers removal_of(struct request *r) {
    const uint64_t at = (uint64_t)(uintptr_t)r, m = (uint64_t)(uintptr_t)manager;
    return (struct registers){1, at, 3, 4, 5, 0, 7, 8, 9, at, (uint64_t)(uintptr_t)&unused, at, m, m, 15};
}
static int module_list_free(void) {
    if (pthread_mutex_trylock(&module_list)) return 0;
    pthread_mutex_unlock(&module_list);
    return 1;
}
#define GAME_LIST_LOCK ((uint64_t *)(void *)(image + SCRIPT_MANAGER))
static volatile int walks_wrong, walks_done, walk_started;
static uint64_t walk_arguments[3];
static void put_last(struct request *ring, struct request *r) { r->next = ring; r->before = ring->before; r->before->next = r; ring->before = r; }
static ABI void *game_find(uint32_t id) { ENTERED(); (void)id; return NULL; }
static ABI uint64_t game_walk(uint64_t a, uint64_t b, uint64_t c) {
    ENTERED();
    walk_arguments[0] = a; walk_arguments[1] = b; walk_arguments[2] = c;
    walk_started = 1;
    int steps = 0;
    for (struct request *r = used.next; r != &used; r = r->next) {
        /* image + WALK_FIND: call FIND, as the game's walk does for the request it stands on */
        struct registers in = {.rdi = r->id, .r14 = (uint64_t)(uintptr_t)r};
        run(image + WALK_FIND, &in, 8);
        if (++steps > 1000) { walks_wrong = 1; break; } /* never comes back to the start: the game's 1536 */
    }
    walks_done = 1;
    return 0x1234;
}
static void module_code(void) {
    memset(image + 0xbbb000, 0xcc, 0x8000);
    go(FIND, (const void *)(uintptr_t)game_find); go(WALK, (const void *)(uintptr_t)game_walk);
    for (size_t i = 0; i < sizeof(walk_calls) / sizeof(*walk_calls); ++i) { rel32(walk_calls[i], 0xe8, WALK); image[walk_calls[i] + 5] = 0xc3; }
    redirect(image, WALK_FIND, 0xe8, image + FIND, 5); image[WALK_FIND + 5] = 0xc3;
    /* RemoveModule: rbx and r13 the request, r8 0: take it out, 1: unknown, 2: still in use. Ours, not the game's code. */
    unsigned char *p = image + REMOVE_SEARCH;
    memcpy(p, (const unsigned char[]){0x49, 0x8b, 0x47, 0x28, 0x48, 0x8b, 0x08,      /* mov rax, [r15+0x28]; mov rcx, [rax] */
                                      0xff, 0x4b, 0x24, 0x49, 0x83, 0xf8, 0x01}, 14); /* dec dword [rbx+0x24]; cmp r8, 1 */
    redirect(image, REMOVE_SEARCH + 14, 0xe9, image + REMOVE_UNKNOWN, 5);
    for (int i = 0; i < 2; ++i) {                        /* je, jg REMOVE_DONE */
        const uint64_t at = i ? REMOVE_USED : REMOVE_UNKNOWN;
        image[at] = 0x0f; image[at + 1] = i ? 0x8f : 0x84;
        retarget(image, at, image + REMOVE_DONE);
        redirect(image, at + 6, 0xe9, image + (i ? REMOVE : REMOVE_USED), 5);
    }
    image[REMOVE_DONE] = 0xc3;
    /* UpdateJob: rcx the request, or r8 1: unknown */
    memcpy(image + UPDATE_SEARCH, (const unsigned char[]){0x49, 0x8b, 0x46, 0x28, 0x48, 0x8b, 0x10,         /* rax, rdx */
                                                          0x49, 0x83, 0xf8, 0x01, 0x48, 0x0f, 0x44, 0xc8}, 15); /* cmove rcx, rax */
    redirect(image, UPDATE_SEARCH + 15, 0xe9, image + UPDATE_FOUND, 5);
    memcpy(image + UPDATE_FOUND, (const unsigned char[]){0x48, 0x39, 0xc1, 0x74, UPDATE_END - UPDATE_FOUND - 5,  /* cmp; je */
                                                         0xff, 0x49, 0x24, 0x75, UPDATE_END - UPDATE_FOUND - 10}, 10); /* dec; jne */
    /* AddModuleRequest, for the first request in the ring: rcx, or rax when the ring is empty */
    memcpy(image + ADD_SEARCH, (const unsigned char[]){0x49, 0x8b, 0x46, 0x28, 0x48, 0x8b, 0x38, 0x48, 0x89, 0xf9}, 10); /* mov rcx, rdi */
    redirect(image, ADD_SEARCH + 10, 0xe9, image + ADD_FOUND, 5);
    memcpy(image + ADD_FOUND, (const unsigned char[]){0x48, 0x39, 0xc1, 0x74, ADD_NEW - ADD_FOUND - 5, 0xff, 0x41, 0x24, 0xc3}, 9);
    image[ADD_NEW] = 0xc3;
    /* Take rbx's request out of its ring and hang it into the ring of free ones at r12 (the game: +0x20). */
    static const unsigned char removal[] = {
        0x48, 0x8b, 0x0b,             /* mov rcx, [rbx] */
        0x48, 0x8b, 0x53, 0x08,       /* mov rdx, [rbx+8] */
        0x48, 0x89, 0x51, 0x08,       /* mov [rcx+8], rdx */
        0x48, 0x89, 0x0a,             /* mov [rdx], rcx */
        0x49, 0x8b, 0x54, 0x24, 0x08, /* mov rdx, [r12+8] */
        0x48, 0x89, 0x53, 0x08,       /* mov [rbx+8], rdx */
        0x4c, 0x89, 0x23,             /* mov [rbx], r12 */
        0x49, 0x89, 0x5c, 0x24, 0x08, /* mov [r12+8], rbx */
        0x48, 0x89, 0x1a};            /* mov [rdx], rbx */
    static const uint64_t at[][2] = {{REMOVE, REMOVE_END}, {UPDATE, UPDATE_END}};
    for (int i = 0; i < 2; ++i) {
        memset(image + at[i][0], 0x90, at[i][1] - at[i][0]);
        memcpy(image + at[i][0], removal, sizeof(removal));
        image[at[i][1]] = 0xc3;
    }
    manager[5] = (uint64_t)(uintptr_t)&used;
    memcpy(image + SCRIPT_MANAGER + 0x28, &manager[5], 8);
    used.next = used.before = &used; unused.next = unused.before = &unused;
    for (unsigned i = 0; i < 8; ++i) { requests[i].id = i + 1; requests[i].count = 1; put_last(&used, &requests[i]); }
}
static void *walk_thread(void *unused_) {
    (void)unused_;
    struct registers in = {.rdi = 1, .rsi = 2, .rdx = 3};
    run(image + walk_calls[2], &in, 8);
    assert(in.rax == 0x1234);
    return NULL;
}
/* A walk that stops 30 ms on each request, and a removal of all of them meanwhile. */
static int walk_and_remove(const char *lock, uint64_t at) {
    module_code();
    environment("GOW3_MODULE_LIST_LOCK", lock); environment("GOW3_MODULE_LIST_DELAY", "1,30");
    unsigned char *stub = executable(RUNTIME_RACES_STUB_BYTES);
    assert(runtime_module_list_install(stub, image));
    walks_wrong = walks_done = walk_started = 0;
    walk_delay.every = 1;
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, walk_thread, NULL));
    while (!walk_started) SDL_Delay(1);
    SDL_Delay(5);
    for (unsigned i = 0; i < 8; ++i) {
        struct registers in = removal_of(&requests[i]), out = in;
        run(image + at, &out, 0);
        in.rax = (uint64_t)(uintptr_t)&used; in.rcx = out.rcx; in.rdx = out.rdx; /* the removal's own */
        assert(!memcmp(&in, &out, sizeof(in)));
        if (i == 0) walk_delay.ms = 0; /* the rest at once */
    }
    pthread_join(thread, NULL);
    assert(*GAME_LIST_LOCK == 0);
    assert(used.next == &used && unused.next == &requests[0] && aligned);
    assert(walk_arguments[0] == 1 && walk_arguments[1] == 2 && walk_arguments[2] == 3);
    return walks_wrong;
}

/* A removal waits for a walk before it lowers the use count, and unlinks nothing while the game holds its own
 * lock, as an insertion does. Unknown modules and those still in use stay, and leave both locks free. */
static volatile int removed;
static void *remove_thread(void *at) {
    struct registers in = removal_of(&requests[3]);
    run(image + *(const uint64_t *)at, &in, 0);
    removed = 1;
    return NULL;
}
static void removal_respects_the_game(uint64_t at) {
    module_code();
    environment("GOW3_MODULE_LIST_LOCK", NULL); environment("GOW3_MODULE_LIST_DELAY", NULL);
    assert(runtime_module_list_install(executable(RUNTIME_RACES_STUB_BYTES), image));
    pthread_t thread;
    removed = 0;
    *GAME_LIST_LOCK = UINT64_MAX;
    module_list_lock();                                  /* a walk */
    assert(!pthread_create(&thread, NULL, remove_thread, &at));
    SDL_Delay(50);
    assert(!removed && requests[3].count == 1);
    module_list_unlock();
    SDL_Delay(50);
    assert(!removed && requests[3].count == (at == UPDATE_SEARCH) && requests[2].next == &requests[3]); /* UpdateJob lowers it later */
    __atomic_store_n(GAME_LIST_LOCK, 0, __ATOMIC_RELEASE);
    pthread_join(thread, NULL);
    assert(removed && requests[2].next == &requests[4] && unused.next == &requests[3] && *GAME_LIST_LOCK == 0);
    for (uint64_t why = 1; why < 3; ++why) {             /* unknown, still in use */
        struct registers in = removal_of(&requests[5]);
        in.r8 = why;
        if (why == 2) requests[5].count = 2;
        run(image + at, &in, 0);
        assert(requests[4].next == &requests[5] && requests[5].next == &requests[6] && module_list_free() && *GAME_LIST_LOCK == 0);
    }
}

/* A removal stops with the count at 0, and somebody asks for the same module. `add` runs until it returns. */
struct race_ { void (*removal)(void *), (*add)(void *); void *context; volatile int removal_done; };
static void *race_remove(void *at) { struct race_ *r = at; r->removal(r->context); r->removal_done = 1; return NULL; }
static void race_run(struct race_ *r, const int32_t *count) {
    pthread_t thread;
    r->removal_done = 0;
    assert(!pthread_create(&thread, NULL, race_remove, r));
    while (__atomic_load_n(count, __ATOMIC_ACQUIRE) != 0) SDL_DelayNS(1000);
    r->add(r->context);
    pthread_join(thread, NULL);
}
static void stand_in_remove(void *unused_) {
    (void)unused_;
    /* from the unlinking on; the lock and the lowering before it by hand */
    module_list_lock();
    --requests[0].count;
    struct registers r = removal_of(&requests[0]);
    run(image + REMOVE, &r, 0);
}
static struct registers added;
static void stand_in_add(void *unused_) {
    (void)unused_;
    added = (struct registers){.r14 = (uint64_t)(uintptr_t)manager};
    run(image + ADD_SEARCH, &added, 0);
}
static void request_and_removal(void) {
    for (int requests_ = 0; requests_ < 2; ++requests_) {
        module_code();
        used.next = used.before = &requests[0]; requests[0].next = requests[0].before = &used; /* one request */
        environment("GOW3_MODULE_LIST_LOCK", NULL); environment("GOW3_MODULE_LIST_DELAY", "gap,60");
        environment("GOW3_MODULE_REQUEST_LOCK", requests_ ? NULL : "0");
        assert(runtime_module_list_install(executable(RUNTIME_RACES_STUB_BYTES), image));
        struct race_ r = {.removal = stand_in_remove, .add = stand_in_add};
        race_run(&r, &requests[0].count);
        const int told_there = added.rcx == (uint64_t)(uintptr_t)&requests[0], there = used.next == &requests[0];
        assert(module_list_free() && *GAME_LIST_LOCK == 0);
        /* before: "it is there", and then it is taken out. now: it is gone, and a new one is made */
        assert(requests_ ? !told_there && !there : told_there && !there);
    }
    /* Raised by somebody who holds only the game's lock, while the removal waits for that lock: it stays. */
    module_code();
    environment("GOW3_MODULE_LIST_DELAY", NULL);
    assert(runtime_module_list_install(executable(RUNTIME_RACES_STUB_BYTES), image));
    *GAME_LIST_LOCK = UINT64_MAX;
    struct race_ r = {.removal = stand_in_remove};
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, race_remove, &r));
    SDL_Delay(30);
    assert(!r.removal_done && requests[0].count == 0);
    requests[0].count = 1;
    __atomic_store_n(GAME_LIST_LOCK, 0, __ATOMIC_RELEASE);
    pthread_join(thread, NULL);
    assert(used.next == &requests[0] && requests[0].count == 1 && unused.next == &unused && module_list_free() && *GAME_LIST_LOCK == 0);
}

/* The same on the game's own RemoveModule and AddModuleRequest */
struct real_race { unsigned char *image; struct registers remove, add; int raised; };
static void real_remove(void *at) { struct real_race *r = at; run(r->image + REMOVE_SEARCH, &r->remove, 8); }
static void real_add(void *at) {
    struct real_race *r = at;
    r->add.rbx = 0;
    run(r->image + ADD_SEARCH, &r->add, 8);
    r->raised = (r->add.rcx != r->add.rax);              /* the game compares these two: rax is the ring */
}
/* ---- the game's own code at every place, unchanged and patched: same registers, memory and return ---- */
static uint64_t *register_by_number(struct registers *r, unsigned number) {
    uint64_t *const all[] = {&r->rax, &r->rcx, &r->rdx, &r->rbx, NULL, &r->rbp, &r->rsi, &r->rdi,
                             &r->r8, &r->r9, &r->r10, &r->r11, &r->r12, &r->r13, &r->r14, &r->r15};
    assert(number < 16 && all[number]);
    return all[number];
}
static struct registers patterns(void) {
    struct registers r;
    for (unsigned i = 0; i < sizeof(r) / 8; ++i) ((uint64_t *)&r)[i] = UINT64_C(0x1111111111111111) * i + 7;
    return r;
}
static uint64_t pops_before(const unsigned char *p, const unsigned char *end) { /* what lies between change and report */
    uint64_t pops = 0;
    while (p < end) {
        if (*p == 0x41) { pops += 8; p += 2; }                                     /* pop r8-r15 */
        else if (*p >= 0x58 && *p <= 0x5f) { pops += 8; ++p; }
        else if (p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xc4) { pops += p[3]; p += 4; } /* add rsp, n */
        else if (*p == 0xeb) p += 2 + p[1];
        else if (p[0] == 0x48 && p[1] == 0x8d) p += 4;                             /* lea rsi, [rbx-1] */
        else p += 3;                                                               /* dec, inc, mov */
    }
    assert(p == end);
    return pops;
}
static void compare_place(unsigned char *const images[2], uint64_t at, unsigned length, uint64_t report, int64_t delta, int64_t after) {
    const unsigned char *original = images[0] + at;
    const int jump = images[0][report] == 0xe9;
    const int locked = *original == 0xf0;                                          /* lock xadd, or xchg without a prefix */
    const unsigned rex = original[locked], modrm = original[locked ? 4 : 2];
    const unsigned value = ((rex & 4) << 1) | (modrm >> 3 & 7), base = ((rex & 1) << 3) | (modrm & 7);
    const int displacement = original[length - 1];
    const uint64_t pops = jump ? pops_before(original + length, images[0] + report) : 0;
    struct registers out[2];
    for (int k = 0; k < 2; ++k) {
        const unsigned char kept = images[k][report + 5];
        if (!jump) images[k][report + 5] = 0xc3;
        out[k] = patterns();
        out[k].rdi = (uint64_t)(uintptr_t)&counter; /* the report's argument */
        *register_by_number(&out[k], value) = (uint64_t)delta;
        *register_by_number(&out[k], base) = (uint64_t)(uintptr_t)&counter.value - (uint64_t)displacement;
        if (!locked) out[k].rsi = (uint64_t)delta;
        memset(calls, 0, sizeof(calls)); memset(&reported, 0, sizeof(reported)); counter.value = 5;
        run_popping(images[k] + at, &out[k], jump ? 0 : 8, pops);
        images[k][report + 5] = kept;
        if (strcmp(calls, k ? "LcU" : "lcU") || counter.value != after || reported.value != after ||
            reported.counter != &counter || pthread_mutex_trylock(&scheduler)) {
            printf("real place %#x, image %d: %s, counter %lld, reported %lld\n", (unsigned)at, k, calls,
                   (long long)counter.value, (long long)reported.value);
            abort();
        }
        pthread_mutex_unlock(&scheduler);
    }
    /* with pops they come from the stack, the same for both */
    assert(out[0].rbx == out[1].rbx && out[0].rbp == out[1].rbp && out[0].r12 == out[1].r12 && out[0].r13 == out[1].r13 &&
           out[0].r14 == out[1].r14 && out[0].r15 == out[1].r15 && aligned);
}
/* RemoveModule from its search, UpdateJob from its search: removed, still in use, unknown. */
static void compare_removal(unsigned char *const images[2], int update, int what) {
    static struct { struct request ring[1], free_ring, all[3]; } state, left[2];
    struct registers out[2];
    static uint64_t loaded[8], buckets[2], job[12], stops[3];
    _Static_assert(offsetof(struct request, count) == 0x24, "a request's use count");
    stops[0] = REMOVE_END; stops[1] = REMOVE_DONE; stops[2] = UPDATE_END;
    for (int k = 0; k < 2; ++k) {
        uint64_t *const rings = (uint64_t *)(void *)&state; /* +0 requests, +0x20 free ones, as the game has them */
        memset(&state, 0, sizeof(state));
        rings[0] = (uint64_t)(uintptr_t)&state.all[0]; rings[1] = (uint64_t)(uintptr_t)&state.all[2];
        rings[4] = rings[5] = (uint64_t)(uintptr_t)&rings[4];
        for (int i = 0; i < 3; ++i) {
            state.all[i].next = i < 2 ? &state.all[i + 1] : (struct request *)(void *)rings;
            state.all[i].before = i ? &state.all[i - 1] : (struct request *)(void *)rings;
            state.all[i].id = 0x100u + (unsigned)i;
            state.all[i].count = what == 1 ? 2 : 1;
        }
        unsigned char *const m = images[k] + SCRIPT_MANAGER;
        memset(m, 0, 0x100);
        uint64_t *const bucket = buckets;
        memset(loaded, 0, sizeof(loaded));
        ((uint32_t *)(void *)loaded)[4] = 0x101;         /* the module, loaded: +0x10 its id */
        loaded[3] = (uint64_t)(uintptr_t)loaded;         /* +0x18 what RemoveModule goes on with */
        bucket[0] = (uint64_t)(uintptr_t)loaded; bucket[1] = 0;
        memcpy(m + 0x28, &(uint64_t){(uint64_t)(uintptr_t)rings}, 8);
        memcpy(m + 0x98, &(uint64_t){(uint64_t)(uintptr_t)bucket}, 8);
        memcpy(m + 0xd4, &(uint32_t){1}, 4);
        const uint32_t id = what == 2 ? 0x999 : 0x101;
        memset(job, 0, sizeof(job));
        ((uint32_t *)(void *)job)[10] = id;              /* +0x28 */
        static uint64_t stack[64];
        out[k] = patterns();
        out[k].rbp = (uint64_t)(uintptr_t)&stack[48];    /* RemoveModule's locals */
        if (update) { out[k].r14 = (uint64_t)(uintptr_t)m; out[k].r15 = (uint64_t)(uintptr_t)job; }
        else { out[k].r15 = (uint64_t)(uintptr_t)m; out[k].rdi = id; }
        unsigned char kept[3];
        for (int i = 0; i < 3; ++i) { kept[i] = images[k][stops[i]]; images[k][stops[i]] = 0xc3; }
        run(images[k] + (update ? UPDATE_SEARCH : REMOVE_SEARCH), &out[k], 8);
        for (int i = 0; i < 3; ++i) images[k][stops[i]] = kept[i];
        assert(module_list_free() && *(uint64_t *)(void *)m == 0);
        if (update) out[k].r14 = 0; else out[k].r15 = 0; /* the image's own address */
        left[k] = state;
        const int32_t count = state.all[1].count;
        const int gone = state.all[0].next == &state.all[2] && rings[4] == (uint64_t)(uintptr_t)&state.all[1];
        assert(gone == (what == 0) && count == (what == 0 ? 0 : 1) && state.all[2].count == (what == 1 ? 2 : 1));
    }
    for (unsigned i = 0; i < sizeof(out[0]) / 8; ++i)
        if (((uint64_t *)&out[0])[i] != ((uint64_t *)&out[1])[i]) {
            printf("removal %d, case %d: register %u is %#llx, patched %#llx\n", update, what, i,
                   (unsigned long long)((uint64_t *)&out[0])[i], (unsigned long long)((uint64_t *)&out[1])[i]);
            abort();
        }
    assert(!memcmp(&left[0], &left[1], sizeof(left[0])));
}
/* `original`: the unpatched image; `how`: 0 the game alone, 1 our first version, 2 now */
static void real_request_and_removal(const unsigned char *original, long size, int how) {
    unsigned char *const real = executable((size_t)size);
    memcpy(real, original, (size_t)size);
    environment("GOW3_MODULE_LIST_LOCK", how ? NULL : "0"); environment("GOW3_MODULE_REQUEST_LOCK", how == 2 ? NULL : "0");
    environment("GOW3_MODULE_LIST_DELAY", "gap,60");
    assert(runtime_module_list_install(executable(RUNTIME_RACES_STUB_BYTES), real));
    static struct { struct request ring[1], free_ring, one; } state;
    static uint64_t loaded[8], bucket[2], stack[64];
    memset(&state, 0, sizeof(state)); memset(loaded, 0, sizeof(loaded));
    uint64_t *const rings = (uint64_t *)(void *)&state;
    rings[0] = rings[1] = (uint64_t)(uintptr_t)&state.one; rings[4] = rings[5] = (uint64_t)(uintptr_t)&rings[4];
    state.one.next = state.one.before = (struct request *)(void *)rings; state.one.id = 0x101; state.one.count = 1;
    ((uint32_t *)(void *)loaded)[4] = 0x101; loaded[3] = (uint64_t)(uintptr_t)loaded; bucket[0] = (uint64_t)(uintptr_t)loaded;
    unsigned char *const m = real + SCRIPT_MANAGER;
    memset(m, 0, 0x100);
    memcpy(m + 0x28, &(uint64_t){(uint64_t)(uintptr_t)rings}, 8); memcpy(m + 0x98, &(uint64_t){(uint64_t)(uintptr_t)bucket}, 8);
    memcpy(m + 0xd4, &(uint32_t){1}, 4);
    const uint32_t stops[] = {REMOVE_END, REMOVE_DONE, ADD_RAISED, ADD_NEW};
    for (int i = 0; i < 4; ++i) real[stops[i]] = 0xc3;
    static struct real_race context;
    context.image = real; context.remove = context.add = patterns();
    context.remove.rbp = (uint64_t)(uintptr_t)&stack[48]; context.remove.r15 = context.add.r14 = (uint64_t)(uintptr_t)m;
    context.remove.rdi = context.add.r13 = 0x101;
    struct race_ r = {.removal = real_remove, .add = real_add, .context = &context};
    race_run(&r, &state.one.count);
    const int there = rings[0] == (uint64_t)(uintptr_t)&state.one;
    assert(module_list_free() && *(uint64_t *)(void *)m == 0);
    assert(how == 2 ? !context.raised && !there : context.raised && !there);
    /* an ordinary request for a module that is there, and the removal of one of the two uses: it stays */
    rings[0] = rings[1] = (uint64_t)(uintptr_t)&state.one; state.one.next = state.one.before = (struct request *)(void *)rings; state.one.count = 1;
    context.add.rcx = 0; real_add(&context); assert(context.raised && state.one.count == 2);
    context.remove.rdi = 0x101; context.remove.r15 = (uint64_t)(uintptr_t)m; /* the first run left its own values */
    real_remove(&context);
    assert(state.one.count == 1 && rings[0] == (uint64_t)(uintptr_t)&state.one && module_list_free());
    environment("GOW3_MODULE_LIST_DELAY", NULL); environment("GOW3_MODULE_LIST_LOCK", NULL); environment("GOW3_MODULE_REQUEST_LOCK", NULL);
}
static void compare_real_code(unsigned char *before, unsigned char *patched, long size) {
    unsigned char *const images[2] = {before, patched}, *const stand_ins = image;
    (void)size;
    for (int k = 0; k < 2; ++k) {
        image = images[k];
        go(LOCK, (const void *)(uintptr_t)game_lock); go(UNLOCK, (const void *)(uintptr_t)game_unlock);
        go(CHANGED, (const void *)(uintptr_t)game_changed);
    }
    image = stand_ins;
    for (int i = 0; i < RUNTIME_COUNTER_PLACES; ++i)
        compare_place(images, places[i].at, places[i].length, places[i].at + places[i].report, -1, 4);
    compare_place(images, GPU_SET, GPU_SET_BYTES, GPU_REPORT, 0, 0);
    compare_place(images, GPU_RAISE, GPU_RAISE_BYTES, GPU_REPORT, 1, 6);
    for (int update = 0; update < 2; ++update)
        for (int what = 0; what < 3; ++what) compare_removal(images, update, what);
    puts("The real image: every place does the same as before, with the locks");
}

/* =last: one stop in a walk of eight, and the walk is lost when that request goes. */
static void stop_at_the_last(void) {
    module_code();
    environment("GOW3_MODULE_LIST_LOCK", "0"); environment("GOW3_MODULE_LIST_DELAY", "last,60");
    assert(runtime_module_list_install(executable(RUNTIME_RACES_STUB_BYTES), image));
    pthread_t thread;
    walks_wrong = walks_done = walk_started = 0;
    assert(!pthread_create(&thread, NULL, walk_thread, NULL));
    while (!__atomic_load_n(&walk_delay.waits, __ATOMIC_RELAXED)) SDL_Delay(1);
    struct registers in = removal_of(&requests[7]);
    run(image + REMOVE_SEARCH, &in, 0);
    pthread_join(thread, NULL);
    assert(walks_wrong && walk_delay.waits == 1);
}

static void check_image(const char *path) {
    FILE *f = fopen(path, "rb");
    assert(f && !fseek(f, 0, SEEK_END));
    const long size = ftell(f);
    unsigned char *real = executable((size_t)size);
    rewind(f);
    assert(fread(real, 1, (size_t)size, f) == (size_t)size);
    fclose(f);
    assert(runtime_module_list_matches(real, (uint64_t)size) && runtime_counters_match(real, (uint64_t)size));
    static const uint32_t offsets[] = {WALK + 100, ADD_FOUND, REMOVE_UNKNOWN, UPDATE_FOUND + 4, 0xbbfeb8, NOTIFY + 1, 0x78bd78, 0xc6d3ae, GPU_SET};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) {
        ++real[offsets[i]];
        assert(runtime_module_list_matches(real, (uint64_t)size) + runtime_counters_match(real, (uint64_t)size) == 1);
        --real[offsets[i]];
    }
    environment("GOW3_COUNTER_REPORT_DELAY", NULL); environment("GOW3_MODULE_LIST_DELAY", NULL);
    environment("GOW3_COUNTER_LOCK", NULL); environment("GOW3_MODULE_LIST_LOCK", NULL);
    unsigned char *before = executable((size_t)size);
    memcpy(before, real, (size_t)size);
    assert(runtime_module_list_install(executable(RUNTIME_RACES_STUB_BYTES), real) && runtime_counters_install(executable(RUNTIME_RACES_STUB_BYTES), real));
    long changed = 0;
    for (long i = 0; i < size; ++i) changed += before[i] != real[i];
    printf("The real image: all places found, %ld bytes changed\n", changed);
    assert(changed > 0 && changed < 700);
    compare_real_code(before, real, size);
    for (int how = 0; how < 3; ++how) real_request_and_removal(before, size, how);
    puts("The real code: a request in the moment of a removal is lost in the game and in our first version, not now");
    memcpy(real, before, (size_t)size);                  /* the same with the test that names the place */
    environment("GOW3_COUNTER_REPORT_DELAY", "zero,0,1");
    assert(runtime_module_list_install(executable(RUNTIME_RACES_STUB_BYTES), real) && runtime_counters_install(executable(RUNTIME_RACES_STUB_BYTES), real));
    compare_real_code(before, real, size);
}

/* An engine like the game's: +0 its own counter, +0x70 the frame (+8 its number, +0x88 the 27 counters). */
static struct counter particle_counters[27], engine_counter;
static void *finish_update(void *unused_) {
    (void)unused_;
    SDL_Delay(300);
    particle_counters[3].value = 0;
    particle_counters[13 + 4].value = -1;
    return NULL;
}
static void particle_report(void) {
    static uint64_t engine[16], frame[32], table[27];
    for (int i = 0; i < 27; ++i) table[i] = (uint64_t)(uintptr_t)&particle_counters[i];
    engine[0] = (uint64_t)(uintptr_t)&engine_counter; engine[0x70 / 8] = (uint64_t)(uintptr_t)frame;
    frame[1] = 77; frame[0x88 / 8] = (uint64_t)(uintptr_t)table;
    engine_counter.value = -77; particle_counters[3].value = 1;
    const uint64_t at = (uint64_t)(uintptr_t)engine;
    memcpy(image + PARTICLE_MANAGER, &at, 8);
    runtime_particles_snapshot();
    assert(at_fault.known && at_fault.frame == 77 && at_fault.engine == -77 && at_fault.counters[3] == 1 && at_fault.read == 0x7ffffff);
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, finish_update, NULL));
    runtime_particles_report();
    pthread_join(thread, NULL);
    struct particles later;
    particles_read(&later);
    assert(later.counters[3] == 0 && later.counters[17] == -1);
}

/* =hunt: the report waits until the counter was freed and is J4 of the frame, 1; at once if nobody frees it. */
static void *reuse_counter(void *table) {
    static uint64_t *bits;
    bits = (uint64_t *)table;
    SDL_DelayNS(100000);
    bits[0xb00 / 8] = 0;                                 /* freed */
    SDL_Delay(5);
    particle_counters[4].value = 1;
    bits[0xb00 / 8] = 1;                                 /* and J4 of the new frame */
    ((uint64_t *)(uintptr_t)bits[1])[13 + 4] = (uint64_t)(uintptr_t)&particle_counters[13 + 4]; /* its gate is open */
    ((uint64_t *)(uintptr_t)bits[1])[4] = (uint64_t)(uintptr_t)&particle_counters[4];
    return NULL;
}
static void hunting(void) {
    static uint64_t manager_[0x200], engine[16], frame[32], table[27];
    memset(particle_counters, 0, sizeof(particle_counters));
    engine[0x70 / 8] = (uint64_t)(uintptr_t)frame; frame[0x88 / 8] = (uint64_t)(uintptr_t)table;
    manager_[0xc00 / 8] = (uint64_t)(uintptr_t)&particle_counters[4]; manager_[0xb00 / 8] = 1; manager_[1] = (uint64_t)(uintptr_t)table;
    const uint64_t at[] = {(uint64_t)(uintptr_t)engine, (uint64_t)(uintptr_t)manager_};
    memcpy(image + PARTICLE_MANAGER, &at[0], 8); memcpy(image + JOB_MANAGER, &at[1], 8);
    zero_test.on = zero_test.hunt = 1; zero_test.place = 0; zero_test.patience = 2000; report_delay.ms = 50; report_delay.every = 1;
    uint64_t start = SDL_GetTicksNS();
    zero_waits(0, &particle_counters[4].value);          /* nobody frees it */
    assert(SDL_GetTicksNS() - start < 15000000);
    pthread_t thread;
    assert(!pthread_create(&thread, NULL, reuse_counter, manager_));
    start = SDL_GetTicksNS();
    while (manager_[0xb00 / 8]) __builtin_ia32_pause();
    zero_waits(0, &particle_counters[4].value);
    assert(particle_counters[4].value == 1 && SDL_GetTicksNS() - start < 45000000);
    pthread_join(thread, NULL);
    memset(&zero_test, 0, sizeof(zero_test));
}

int main(int argc, char **argv) {
#ifdef _WIN32
    _set_error_mode(_OUT_TO_STDERR); /* no window for a failed assertion */
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    setvbuf(stdout, NULL, _IONBF, 0);
    assert(offsetof(struct counter, value) == 0x20);
    image = executable(IMAGE);
    assert(!runtime_module_list_matches(image, IMAGE) && !runtime_counters_match(image, IMAGE)); /* another game */
    assert(!runtime_module_list_matches(image, 100) && !runtime_counters_match(image, 100));
    static const char *const names[] = {"GOW3_COUNTER_LOCK", "GOW3_COUNTER_REPORT_DELAY", "GOW3_MODULE_LIST_LOCK", "GOW3_MODULE_LIST_DELAY",
                                        "GOW3_MODULE_REQUEST_LOCK"};
    for (int i = 0; i < 5; ++i) environment(names[i], NULL);

    counter_code();
    try_places("lcU");                                   /* the game: lowered before the lock (l) */
    unsigned char *stub = executable(2 * RUNTIME_RACES_STUB_BYTES);
    memset(stub, 0xcc, 2 * RUNTIME_RACES_STUB_BYTES);
    assert(runtime_counters_install(stub, image));
    try_places("LcU");                                   /* lowered under it (L), once, same value */
    try_registers();
    counter_code();
    environment("GOW3_COUNTER_REPORT_DELAY", "7,1");
    assert(runtime_counters_install(stub, image));
    for (int i = RUNTIME_RACES_STUB_BYTES; i < 2 * RUNTIME_RACES_STUB_BYTES; ++i) assert(stub[i] == 0xcc);
    try_places("LcU");
    counter_code();
    environment("GOW3_COUNTER_LOCK", "0");
    assert(runtime_counters_install(stub, image));
    try_places("lcU");                                   /* only the delay */
    for (int lock = 0; lock < 2; ++lock) {               /* reports of 0 only: same order, and which place it was */
        counter_code();
        environment("GOW3_COUNTER_LOCK", lock ? NULL : "0");
        environment("GOW3_COUNTER_REPORT_DELAY", "zero,1,1");
        memset(stub, 0xcc, 2 * RUNTIME_RACES_STUB_BYTES);
        assert(runtime_counters_install(stub, image) && zero_test.on);
        for (int i = RUNTIME_RACES_STUB_BYTES; i < 2 * RUNTIME_RACES_STUB_BYTES; ++i) assert(stub[i] == 0xcc);
        try_places(lock ? "LcU" : "lcU");
        assert(report_delay.waits == 1);                 /* 5 to 4 nowhere waits; only the GPU's set to 0 */
        struct registers r = {.rsi = (uint64_t)-1, .rdi = (uint64_t)(uintptr_t)&counter};
        counter.value = 1;
        run(image + places[0].at, &r, 8);
        assert(report_delay.waits == 2 && counter.value == 0);
    }
    environment("GOW3_COUNTER_LOCK", "0");
    counter_code();
    environment("GOW3_COUNTER_REPORT_DELAY", NULL);
    unsigned char *copy_ = malloc(IMAGE);
    memcpy(copy_, image, IMAGE);
    assert(!runtime_counters_install(stub, image) && !memcmp(copy_, image, IMAGE)); /* off: nothing changes */
    const int64_t without = race("0"), with = race(NULL);
    printf("Reports of 0 that woke the counter's next user: %lld of 40 as the game does it, %lld with the lock\n",
           (long long)without, (long long)with);
    assert(without > 0 && with == 0);

    module_code();
    memcpy(copy_, image, IMAGE);
    environment("GOW3_MODULE_LIST_LOCK", "0");
    assert(!runtime_module_list_install(stub, image) && !memcmp(copy_, image, IMAGE));
    const uint64_t removals[] = {REMOVE_SEARCH, UPDATE_SEARCH};
    for (int i = 0; i < 2; ++i) {
        assert(walk_and_remove("0", removals[i]) == 1);  /* lost, as in the crash */
        assert(walk_and_remove(NULL, removals[i]) == 0);
        removal_respects_the_game(removals[i]);
    }
    stop_at_the_last();
    request_and_removal();
    puts("Walks over the module list: lost as the game does it, complete with the lock");

    runtime_particles_snapshot();
    runtime_particles_report();                          /* no image yet: silent */
    runtime_races_set_image(image);
    uint64_t bad = 8;
    memcpy(image + PARTICLE_MANAGER, &bad, 8);
    runtime_particles_snapshot();
    assert(!at_fault.known);
    runtime_particles_report();                          /* a bad pointer must not fault */
    particle_report();
    hunting();
    printf("%d locks, %d releases\n", locks, releases);
    assert(locks && locks == releases);
    if (argc > 1) check_image(argv[1]);
    puts("Races: PASS");
    return 0;
}
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
