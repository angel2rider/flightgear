// gl_gles3_compat.h - GL enums the GLES2 headers lack but WebGL2 supports
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Emscripten's GLES2 headers expose only GLES2 enums, but the context the port
// creates is WebGL2 (GLES3 class hardware). SimGear's scene code uses float and
// depth-stencil formats that exist in GLES3/WebGL2. Defining the constants here
// lets that code compile; the driver accepts them at runtime.
//
// This header is force-included (-include) for browser builds.

#ifndef SG_WASM_GL_GLES3_COMPAT_H
#define SG_WASM_GL_GLES3_COMPAT_H

#if defined(__EMSCRIPTEN__)

/* Sized float colour formats (GLES3 / WebGL2) */
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif
#ifndef GL_RGB32F
#define GL_RGB32F 0x8815
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_RGB16F
#define GL_RGB16F 0x881B
#endif
#ifndef GL_R11F_G11F_B10F
#define GL_R11F_G11F_B10F 0x8C3A
#endif

/* Packed depth/stencil formats */
#ifndef GL_DEPTH_STENCIL
#define GL_DEPTH_STENCIL 0x84F9
#endif
#ifndef GL_UNSIGNED_INT_24_8
#define GL_UNSIGNED_INT_24_8 0x84FA
#endif
#ifndef GL_DEPTH24_STENCIL8
#define GL_DEPTH24_STENCIL8 0x88F0
#endif
#ifndef GL_DEPTH32F_STENCIL8
#define GL_DEPTH32F_STENCIL8 0x8CAD
#endif
#ifndef GL_FLOAT_32_UNSIGNED_INT_24_8_REV
#define GL_FLOAT_32_UNSIGNED_INT_24_8_REV 0x8DAD
#endif

/* Stencil clear bits */
#ifndef GL_STENCIL
#define GL_STENCIL 0x1802
#endif

#endif /* __EMSCRIPTEN__ */

#endif /* SG_WASM_GL_GLES3_COMPAT_H */
