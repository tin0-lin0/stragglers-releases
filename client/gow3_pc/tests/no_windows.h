/* Put in front of every test program (gpu/CMakeLists.txt). Tests also run on PCs where somebody is working: a
 * failed check or a crash goes to the error output and ends the program. It never opens a window with "Ignore". */
#if defined(_WIN32) && !defined(__ASSEMBLER__)
#include <stdlib.h>
#ifdef __cplusplus
extern "C"
#endif
__declspec(dllimport) unsigned int __stdcall SetErrorMode(unsigned int);
__attribute__((constructor)) static void no_windows(void) {
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0,_WRITE_ABORT_MSG|_CALL_REPORTFAULT);
    SetErrorMode(0x8007); /* no box for a crash, a missing DLL or file */
}
#endif
// Stragglers Online changes on 2026-12-26. See CHANGES.md.
