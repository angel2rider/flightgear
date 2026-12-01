// getrandom.c - browser shim for a symbol Emscripten does not provide
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Emscripten ships sys/random.h and getentropy() but no getrandom(), so any
// dependency that calls it (c-ares among others) fails at link time. Back it
// with crypto.getRandomValues, which is the browser's CSPRNG.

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
