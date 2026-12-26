#ifndef RUNTIME_RACES_H
#define RUNTIME_RACES_H
#include <stdint.h>
/* The Last of Us Remastered 1.11: two more races in the game's own code (the first is in
 * runtime_jobs.h). Both stopped a client on 26 Dec 2026, in matches on an overloaded PC. A PS4
 * core runs a worker without interruption, on a PC a thread may stop for milliseconds anywhere.
 *
 * 1. The script manager's list of requested modules (GOW3_MODULE_LIST_LOCK, on; =0: as the game
 *    does). "ListArray: m_size(1536) met or exceeded m_allocSize(1536)". GenerateLoadsJob (0xbc1800)
 *    walks the ring of requests every frame without a lock. RemoveModule (0xbbe3d0) and
 *    UpdateJob (0xbc211e) take a request out and hang it into the ring of free ones, without a
 *    lock either. A walk that stands on that request follows the free ring for ever and fills its
 *    list of 1536. The walk had copied the same ring into 512 places just before.
 *    The two removals also race with an insertion, which does hold the game's lock (0x1a7f080): a request
 *    can end up in both rings, and then every walk is lost.
 *    The game's lock alone cannot cover the walk, which takes it for each module (0xbbb8e0); it is not
 *    recursive. So a lock of ours covers the walk and the removals, from their search of the ring on, and
 *    the unlinking holds the game's as well. The order is always ours, then the game's; no path
 *    reaches a removal or the walk with the game's lock held.
 *    AddModuleRequest searches the ring and raises a request's use count (0xbbe08d) without a lock. In the
 *    moment RemoveModule has lowered it to 0, that request is lost: the caller believes in it, the module is
 *    unloaded, and a level's loading screen (0x22970) can wait for ever. Search and raise now hold our lock as
 *    well (GOW3_MODULE_REQUEST_LOCK, on; =0: as before). One more place raises it, with the game's lock
 *    (0xbbf3de, the script commands reload-module and the like): RemoveModule looks at the count again before it takes the
 *    request out. Between its reading and writing of the count (0xbbe41b-0xbbe42a) that place could still
 *    slip in, as in the original.
 *    Not covered: searches of the ring without a lock that change nothing (0xbbdc50, 0xbbfb30, 0xbc25c0,
 *    ...), two new requests for the same module at once, and the use of the walk's result after it: a module
 *    asked for right after the walk can still be unloaded once, and is then loaded again.
 *
 * 2. Counters of the job system (GOW3_COUNTER_LOCK, on; =0: as the game does). Probably "1 Update jobs
 *    still running!", seen without the fix of runtime_jobs.h, but in a frame with 3D. The game's
 *    workers lower a counter and report the new value under the scheduler's lock. 43 other places
 *    lower it first and lock afterwards. Whoever polls that counter may see 0 in between and free it, the next user gets the same place, and the late report of 0
 *    wakes jobs that wait for the new counter: the report (0xc875f0) compares the address and the
 *    value it was given. These places now lower under the lock too, as the workers do. No wait sees
 *    another value than before. Reading the counter again in the report would lose wake-ups.
 *    The 43rd, for events of the GPU, shares its report with a raising and a setting to 0: these too.
 *    Not covered: other places that raise a counter or set one to a value and then report it (to 0:
 *    0xcacf8, 0x710fb9, 0x7915e0, 0x791e37, 0xb5c98a).
 *
 * Tests, off without the variable:
 * GOW3_MODULE_LIST_DELAY=<every>,<ms>: one in <every> steps of the walk stops for <ms> on its request.
 *    =last,<ms>: every walk stops once, on the request added last (a level's module, removed when leaving).
 *    Many stops hide the fault: a walk that is lost needs time to fill its list, and finds back when a free
 *    request it stands on is used again.
 *    =gap,<ms>: RemoveModule stops between lowering the count and taking the request out.
 * GOW3_COUNTER_REPORT_DELAY=<every>,<ms>: one in <every> of these places stops for <ms> before the
 * report. With the lock it stops while it holds it, as a thread would that Windows stops there.
 *    =zero,<ms>,<every>[,<place>]: only reports of 0, those that can wake another's jobs, of one place if its
 *    address is given. The log names the places whose late report met a counter of the particle frame.
 *    =hunt,<ms>[,<us>[,<every>[,<place>]]]: holds a report of 0 until its counter was freed and is one of a new particle frame, at most
 *    <ms>: the worst moment directly. */
enum { RUNTIME_RACES_STUB_BYTES = 4096, RUNTIME_COUNTER_PLACES = 43 };
/* 1 when the image holds the instructions of 1.11 at every place used here. */
int runtime_module_list_matches(const unsigned char *image, uint64_t size);
int runtime_counters_match(const unsigned char *image, uint64_t size);
/* Write the stubs and point the game's code at them. 0 without a change (nothing wanted, or out of
 * range of a rel32). The caller makes `stub` executable afterwards. */
int runtime_module_list_install(unsigned char *stub, unsigned char *image);
int runtime_counters_install(unsigned char *stub, unsigned char *image);
/* For the report below. */
void runtime_races_set_image(const unsigned char *image);
/* At a crash: the particle system's counters of this frame, read first thing (snapshot), printed to stderr
 * later and again once the update jobs are done, at most 1.2 s after that. */
void runtime_particles_snapshot(void);
void runtime_particles_report(void);
#endif
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
