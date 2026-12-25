/* runtime_rwlock.c: a thread that already reads gets another read while a writer waits, and only
 * its last unlock lets that writer in. The host lock alone deadlocks here (Stragglers #31). */
#include "../src/runtime_rwlock.c"
#undef NDEBUG
#include <assert.h>
#include <stdatomic.h>
#include <unistd.h>

static Rwlock *rw;
static atomic_int wrote, stop;
static long a, b;
static atomic_long operations;

static void *writer(void *unused) {
    (void)unused;
    assert(!rw_write(&rw));
    wrote=1;
    assert(!rw_unlock(&rw));
    return NULL;
}
static int32_t timed(Rwlock **r) {
    static const GuestTime past;
    return rw_timedread(r,&past);
}
static int32_t blocking(Rwlock **r) { return rw_read(r); }
static int32_t attempt(Rwlock **r) { return rw_tryread(r); }

static void nested(int32_t (*again)(Rwlock **)) {
    pthread_t thread;
    wrote=0;
    assert(!rw_read(&rw));
    assert(!pthread_create(&thread,NULL,writer,NULL));
    usleep(50000);                          /* the writer waits by now */
    assert(!again(&rw) && !again(&rw));
    assert(rw_destroy(&rw));                /* in use */
    assert(rw_write(&rw));                  /* a reader cannot become the writer */
    assert(!rw_unlock(&rw) && !rw_unlock(&rw));
    usleep(50000);
    assert(!wrote);
    assert(!rw_unlock(&rw));
    assert(!pthread_join(thread,NULL));
    assert(wrote && rw_unlock(&rw));        /* nothing left to unlock */
}
static void *mixed(void *seed) {
    unsigned s=(unsigned)(uintptr_t)seed*7919u+1;
    while (!stop) {
        s=s*1103515245u+12345u;
        unsigned k=(s>>16)%16;
        if (!k) {
            assert(!rw_write(&rw));
            ++a; ++b;
            assert(!rw_unlock(&rw));
        } else {
            for (unsigned i=0;i<=k%3;++i) assert(!rw_read(&rw));
            assert(a==b);
            for (unsigned i=0;i<=k%3;++i) assert(!rw_unlock(&rw));
        }
        ++operations;
    }
    return NULL;
}
int main(void) {
    assert(!rw_init(&rw,NULL,NULL));
    nested(blocking); nested(attempt); nested(timed);
    pthread_t threads[8];
    for (uintptr_t i=0;i<8;++i) assert(!pthread_create(&threads[i],NULL,mixed,(void *)i));
    for (long before=0,i=0;i<6;++i) {
        usleep(500000);
        long now=operations;
        assert(now>before);                 /* nobody is stuck */
        before=now;
    }
    stop=1;
    for (int i=0;i<8;++i) assert(!pthread_join(threads[i],NULL));
    assert(a==b && a && !rw_destroy(&rw));
    puts("nested rwlock tests passed");
    return 0;
}
// Stragglers Online changes on 2026-12-25. See CHANGES.md.
