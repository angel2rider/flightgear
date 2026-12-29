// getrandom.c - browser shims for symbols Emscripten does not provide
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Emscripten ships sys/random.h and getentropy() but no getrandom(), so any
// dependency that calls it (c-ares among others) fails at link time. Back it
// with crypto.getRandomValues, which is the browser's CSPRNG.
//
// writeRandomBytes_getentropy is SimGear's bundled expat entropy hook. The
// port defines HAVE_GETENTROPY so expat calls it, but expat's CMake only adds
// random_getentropy.c for Linux/BSD hosts, so wasm links against a missing
// symbol. Same CSPRNG backs it here.

#include <stdbool.h>
#include <stddef.h>
#include <emscripten.h>

EM_JS(void, sg_em_fill_random, (void* buffer, size_t length), {
    var view = new Uint8Array(HEAPU8.buffer, buffer, length);
    if (typeof crypto !== 'undefined' && crypto.getRandomValues) {
        crypto.getRandomValues(view);
    } else {
        for (var i = 0; i < length; i++) {
            view[i] = (Math.random() * 256) | 0;
        }
    }
});

int getrandom(void* buffer, size_t length, unsigned int flags)
{
    (void)flags;
    if (length == 0) {
        return 0;
    }
    sg_em_fill_random(buffer, length);
    return (int)length;
}

bool writeRandomBytes_getentropy(void* target, size_t count)
{
    if (count == 0) {
        return true;
    }
    sg_em_fill_random(target, count);
    return true;
}
