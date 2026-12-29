// shivavg_warp.c - the one OpenVG helper SimGearScene calls without canvas
//
// SPDX-License-Identifier: LGPL-2.1-or-later
//
// simgear/scene/model/animation.cxx (texture warp animations) calls
// vguComputeWarpQuadToSquare() from ShaderVG. Normally ShaderVG is compiled
// into SimGearScene by simgear/canvas/CMakeLists.txt, but the browser profile
// skips canvas (it needs Pango), and ShaderVG's own sources include desktop
// OpenGL headers this port does not have. The warp helpers are pure math, so
// provide them here. Formula follows ShaderVG's shVgu.c (itself taken from
// the Khronos OpenVG reference implementation).
//
// Only the two functions referenced by SimGearScene are implemented.

#define VGU_NO_ERROR 0
#define VGU_ILLEGAL_ARGUMENT_ERROR 0x1000
#define VGU_BAD_WARP_ERROR 0x1002

static int compute_warp_square_to_quad(float dx0, float dy0, float dx1, float dy1,
                                       float dx2, float dy2, float dx3, float dy3,
                                       float* matrix)
{
    const float diffx1 = dx1 - dx3;
    const float diffy1 = dy1 - dy3;
    const float diffx2 = dx2 - dx3;
    const float diffy2 = dy2 - dy3;
    const float det = diffx1 * diffy2 - diffx2 * diffy1;
    const float sumx = dx0 - dx1 + dx3 - dx2;
    const float sumy = dy0 - dy1 + dy3 - dy2;

    if (!matrix)
        return VGU_ILLEGAL_ARGUMENT_ERROR;
    if (det == 0.0f)
        return VGU_BAD_WARP_ERROR;

    if (sumx == 0.0f && sumy == 0.0f) {
        /* Affine mapping */
        matrix[0] = dx1 - dx0;
        matrix[1] = dy1 - dy0;
        matrix[2] = 0.0f;
        matrix[3] = dx3 - dx1;
        matrix[4] = dy3 - dy1;
        matrix[5] = 0.0f;
        matrix[6] = dx0;
        matrix[7] = dy0;
        matrix[8] = 1.0f;
        return VGU_NO_ERROR;
    }

    const float oodet = 1.0f / det;
    const float g = (sumx * diffy2 - diffx2 * sumy) * oodet;
    const float h = (diffx1 * sumy - sumx * diffy1) * oodet;

    matrix[0] = dx1 - dx0 + g * dx1;
    matrix[1] = dy1 - dy0 + g * dy1;
    matrix[2] = g;
    matrix[3] = dx2 - dx0 + h * dx2;
    matrix[4] = dy2 - dy0 + h * dy2;
    matrix[5] = h;
    matrix[6] = dx0;
    matrix[7] = dy0;
    matrix[8] = 1.0f;
    return VGU_NO_ERROR;
}

int vguComputeWarpQuadToSquare(float sx0, float sy0, float sx1, float sy1,
                               float sx2, float sy2, float sx3, float sy3,
                               float* matrix)
{
    float mat[3][3];
    float det00, det01, det02, det;

    if (!matrix)
        return VGU_ILLEGAL_ARGUMENT_ERROR;

    if (compute_warp_square_to_quad(sx0, sy0, sx1, sy1, sx2, sy2, sx3, sy3,
                                    (float*)mat) == VGU_BAD_WARP_ERROR)
        return VGU_BAD_WARP_ERROR;

    /* Invert the matrix */
    det00 = mat[1][1] * mat[2][2] - mat[2][1] * mat[1][2];
    det01 = mat[2][0] * mat[1][2] - mat[1][0] * mat[2][2];
    det02 = mat[1][0] * mat[2][1] - mat[2][0] * mat[1][1];

    det = mat[0][0] * det00 + mat[0][1] * det01 + mat[0][2] * det02;
    if (det == 0.0f)
        return VGU_BAD_WARP_ERROR;

    det = 1.0f / det;

    matrix[0] = det * det00;
    matrix[3] = det * det01;
    matrix[6] = det * det02;
    matrix[1] = det * (mat[2][1] * mat[0][2] - mat[0][1] * mat[2][2]);
    matrix[4] = det * (mat[0][0] * mat[2][2] - mat[2][0] * mat[0][2]);
    matrix[7] = det * (mat[2][0] * mat[0][1] - mat[0][0] * mat[2][1]);
    matrix[2] = det * (mat[0][1] * mat[1][2] - mat[1][1] * mat[0][2]);
    matrix[5] = det * (mat[1][0] * mat[0][2] - mat[0][0] * mat[1][2]);
    matrix[8] = det * (mat[0][0] * mat[1][1] - mat[1][0] * mat[0][1]);
    return VGU_NO_ERROR;
}
