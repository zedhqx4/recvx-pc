#ifndef PC_CNK_WINDING_H
#define PC_CNK_WINDING_H

/* Sign convention used by njCnkCoP3: negative means the same facing as a
 * negative projected XY area when all vertices are in front of the camera. */
static inline float pcCnkFaceOrientation(float x0, float y0, float z0,
                                         float x1, float y1, float z1,
                                         float x2, float y2, float z2)
{
    const float ax = x1 - x0, ay = y1 - y0, az = z1 - z0;
    const float bx = x2 - x0, by = y2 - y0, bz = z2 - z0;
    return -((ay * bz - az * by) * x0 +
             (az * bx - ax * bz) * y0 +
             (ax * by - ay * bx) * z0);
}

/* Single-face CNK strips use the same visible sign as CoP3's ordinary
 * front-face path: positive orientation survives; zero/back-facing is cut. */
static inline int pcCnkSingleFaceVisible(float orientation)
{
    return orientation > 0.0f;
}

/* Logical triangle order for a triangle strip, including the alternating
 * winding required by the graphics API. */
static inline void pcCnkStripTriangleIndices(unsigned int i, unsigned int* a,
                                             unsigned int* b, unsigned int* c)
{
    if (i & 1u) { *a = i - 1; *b = i - 2; }
    else        { *a = i - 2; *b = i - 1; }
    *c = i;
}

#endif
