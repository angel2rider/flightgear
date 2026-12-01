// pthread_setname_np.c - browser shim for a thread-debugging helper
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// SimGear names its worker threads for debugging via pthread_setname_np, which
// Emscripten does not provide. Thread names are meaningless in a browser, so a
// no-op is both sufficient and correct.

#include <stddef.h>

int pthread_setname_np(unsigned long thread, const char* name)
{
    (void)thread;
    (void)name;
    return 0;
}
