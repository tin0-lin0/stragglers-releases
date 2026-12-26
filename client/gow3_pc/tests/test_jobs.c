/* The stub of runtime_jobs.c, run in a worker's frame against stand-ins for the game's functions.
 * Needs neither the game nor its files. */
#include "../src/runtime.h"
#include "../src/runtime_jobs.h"
#undef NDEBUG
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#endif

enum { IMAGE_SIZE = 0x1b00000, CALL = 0xc88c70, ENDED = 0xc88e50, RELEASE = 0xc89c70, CHANGED = 0xc875f0 };
static char calls[8];
static int64_t changed_value;
static void *changed_counter;
static struct { int64_t before[4], value; } counter;

static void note(char what) { calls[strlen(calls)] = what; }
static ABI void counter_changed(void *at, int64_t value) {
    assert(((uintptr_t)__builtin_frame_address(0) & 15) == 0); /* the stack is aligned as SysV wants */
    changed_counter = at; changed_value = value; note('c');
}
static ABI void lock_release(void) { note(counter.value == 4 ? 'r' : 'R'); } /* r: already taken, R: not yet */

static void set_environment(const char *name, const char *value) {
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
static void jump(unsigned char *at, const void *target) {
    const uint64_t address = (uint64_t)(uintptr_t)target;
    at[0] = 0x48; at[1] = 0xb8; memcpy(at + 2, &address, 8); at[10] = 0xff; at[11] = 0xe0;
}
/* call stub as the worker does: r12 the function, [rsp+0x80] the counter, [rsp+0x88] the fiber. */
static void *worker(const unsigned char *stub, uint64_t function, void *signalled, uint64_t fiber) {
    void *left = NULL;
    register uint64_t r12 __asm__("r12") = function;
    register void *r13 __asm__("r13") = signalled;
    register uint64_t r14 __asm__("r14") = fiber;
    register const unsigned char *r15 __asm__("r15") = stub;
    __asm__ volatile("mov %%rsp, %%rbx\n sub $0x200, %%rsp\n and $-16, %%rsp\n"
                     "mov %%r13, 0x80(%%rsp)\n mov %%r14, 0x88(%%rsp)\n call *%%r15\n"
                     "mov 0x80(%%rsp), %0\n mov %%rbx, %%rsp\n"
                     : "=&a"(left), "+r"(r12), "+r"(r13), "+r"(r14), "+r"(r15)
                     :: "rbx", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2",
                        "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12",
                        "xmm13", "xmm14", "xmm15", "cc", "memory");
    assert(r12 == function); /* the game goes on using it */
    return left;
}
static void expect(const unsigned char *stub, uint64_t function, void *signalled, uint64_t fiber,
                   const char *wanted, void *left, int64_t value) {
    memset(calls, 0, sizeof(calls)); changed_counter = NULL; counter.value = 5;
    assert(worker(stub, function, signalled, fiber) == left);
    if (strcmp(calls, wanted) || counter.value != value) {
        printf("expected %s and %lld, got %s and %lld\n", wanted, (long long)value, calls, (long long)counter.value);
        abort();
    }
}

int main(void) {
    assert(offsetof(__typeof__(counter), value) == 0x20);
    unsigned char *image = executable(IMAGE_SIZE), *stub = executable(4096);
    static const unsigned char unlock[] = {0xe8, 0xfb, 0x0f, 0, 0, 0x41, 0xbe, 0, 0, 0, 0, 0x4d, 0x85, 0xe4, 0x0f, 0x84};
    static const unsigned char ended[] = {0x4d, 0x85, 0xe4, 0x4c, 0x8b, 0xa4, 0x24, 0x80, 0, 0, 0, 0x0f, 0x84};
    static const unsigned char changed[] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
                                            0x48, 0x83, 0xec, 0x28, 0x48, 0x89, 0x75, 0xc0, 0x48, 0x89, 0x7d, 0xd0};
    assert(!runtime_jobs_code_matches(image, IMAGE_SIZE)); /* another game */
    memcpy(image + CALL, unlock, sizeof(unlock)); memcpy(image + ENDED, ended, sizeof(ended));
    memcpy(image + CHANGED, changed, sizeof(changed));
    assert(runtime_jobs_code_matches(image, IMAGE_SIZE) && !runtime_jobs_code_matches(image, IMAGE_SIZE - 1));
    ++image[CHANGED + 16];
    assert(!runtime_jobs_code_matches(image, IMAGE_SIZE)); /* another version */
    --image[CHANGED + 16];
    runtime_jobs_report(); /* no job manager yet: silent */

    /* The report of a crash survives broken structures: no manager, a wild one, wild lists. */
    unsigned char *manager = executable(0x10000);
    const uint64_t wild[] = {8, 0x7ff123456000, UINT64_MAX - 7, (uint64_t)(uintptr_t)manager};
    for (unsigned i = 0; i < 4; ++i) {
        memcpy(image + 0x1aa4780, &wild[i], 8);
        for (unsigned k = 0; k < 4; ++k) {
            const uint64_t waiting = k ? 3 : UINT64_MAX;
            memcpy(manager + 0x4ee0, &waiting, 8); memcpy(manager + 0x4ed8, &wild[k], 8);
            memcpy(manager + 0x4ed0, &wild[k], 8); memcpy(manager + 0x4f10, &wild[3 - k], 8);
            runtime_jobs_report();
        }
    }
    /* A readable job that waits for a counter nobody can read. */
    unsigned char *jobs = manager + 0x8000;
    const uint64_t one = 1, at = (uint64_t)(uintptr_t)manager, list = (uint64_t)(uintptr_t)jobs, none = 0;
    memcpy(image + 0x1aa4780, &at, 8);
    memcpy(manager + 0x4ee0, &one, 8); memcpy(manager + 0x4ed8, &list, 8);
    memcpy(manager + 0x4ed0, &none, 8); memcpy(manager + 0x4f10, &none, 8);
    memcpy(jobs + 0x18, &wild[1], 8); /* first counter */
    fflush(stderr);
    FILE *report = freopen("jobs-test-report.txt", "w", stderr);
    assert(report);
    runtime_jobs_report();
    fclose(report);
    char text[512] = {0};
    report = fopen("jobs-test-report.txt", "r");
    assert(report && fread(text, 1, sizeof(text) - 1, report));
    fclose(report); remove("jobs-test-report.txt");
    assert(strstr(text, "unreadable") && !strstr(text, "holds"));
    memset(image + 0x1aa4780, 0, 8);

    jump(image + CHANGED, (const void *)(uintptr_t)counter_changed);
    jump(image + RELEASE, (const void *)(uintptr_t)lock_release);
    set_environment("GOW3_JOB_SIGNALS", NULL); set_environment("GOW3_JOB_SIGNAL_DELAY", NULL);
    assert(runtime_jobs_signals_wanted());
    memset(stub, 0xcc, 4096);
    assert(runtime_jobs_build_stub(stub, image) == CALL);
    for (unsigned i = RUNTIME_JOBS_STUB_BYTES; i < 4096; ++i) assert(stub[i] == 0xcc);
    /* A declaration takes effect before the lock is released, once. */
    expect(stub, 0, &counter, 0, "cr", NULL, 4);
    assert(changed_counter == &counter && changed_value == 4);
    expect(stub, 0, NULL, 0, "R", NULL, 5);                 /* signals nothing */
    expect(stub, 0x1234, &counter, 0, "R", &counter, 5);    /* a job with code: signals when it ends */
    expect(stub, 0, &counter, 0x5678, "R", &counter, 5);    /* a job going on after a wait */

    set_environment("GOW3_JOB_SIGNAL_DELAY", "2,30");       /* the test's delay, with the change */
    runtime_jobs_build_stub(stub, image);
    expect(stub, 0, &counter, 0, "cr", NULL, 4);
    expect(stub, 0x1234, &counter, 0, "R", &counter, 5);
    set_environment("GOW3_JOB_SIGNALS", "0");               /* and as the game does it */
    assert(!runtime_jobs_signals_wanted());
    runtime_jobs_build_stub(stub, image);
    expect(stub, 0, &counter, 0, "R", &counter, 5);
    expect(stub, 0, &counter, 0, "R", &counter, 5);
    for (unsigned i = RUNTIME_JOBS_STUB_BYTES; i < 4096; ++i) assert(stub[i] == 0xcc);
    puts("Job signals: taken under the lock, once, everything else unchanged PASS");
    return 0;
}
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
