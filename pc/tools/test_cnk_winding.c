/* gcc -std=c11 -I pc/include pc/tools/test_cnk_winding.c -o /tmp/test_cnk_winding && /tmp/test_cnk_winding */
#include <math.h>
#include <stdio.h>
#include "pc_cnk_winding.h"

static int failures;
#define CHECK(x) do { if (!(x)) { printf("fallo: %s (linea %d)\n", #x, __LINE__); failures++; } } while (0)

static float projected_orientation(float x0, float y0, float z0,
                                   float x1, float y1, float z1,
                                   float x2, float y2, float z2)
{
    float sx0 = x0 / z0, sy0 = y0 / z0;
    float sx1 = x1 / z1, sy1 = y1 / z1;
    float sx2 = x2 / z2, sy2 = y2 / z2;
    return (sx1 - sx2) * (sy0 - sy2) - (sx0 - sx2) * (sy1 - sy2);
}

int main(void)
{
    unsigned int a, b, c, i;
    float base = pcCnkFaceOrientation(0, 0, 2, 1, 0, 2, 0, 1, 2);

    CHECK(base < 0.0f);
    /* Match CoP3's front-face sign: the base order points away from the
     * camera, and swapping two source indices makes it visible. */
    CHECK(!pcCnkSingleFaceVisible(base));
    CHECK(pcCnkSingleFaceVisible(-base));
    /* Viewport excursions on all four sides retain projected winding in front of camera. */
    CHECK(projected_orientation(16, 0, 2, 17, 0, 2, 16, 1, 2) < 0.0f);     /* right */
    CHECK(projected_orientation(-16, 0, 2, -15, 0, 2, -16, 1, 2) < 0.0f);  /* left */
    CHECK(projected_orientation(0, 16, 2, 1, 16, 2, 0, 17, 2) < 0.0f);     /* above */
    CHECK(projected_orientation(0, -16, 2, 1, -16, 2, 0, -15, 2) < 0.0f);  /* below */

    /* A vertex behind the camera makes divided XY winding reverse, while the
     * ordered 3D face orientation used for kick stays tied to the source face. */
    CHECK(projected_orientation(0, 0, 2, 1, 0, 2, 0, 1, -1) > 0.0f);
    CHECK(pcCnkFaceOrientation(0, 0, 2, 1, 0, 2, 0, 1, -1) < 0.0f);
    CHECK(pcCnkFaceOrientation(0, 0, 2, 0, 1, 2, 1, 0, 2) == -base);
    CHECK(pcCnkFaceOrientation(0, 0, 2, 1, 0, 2, 2, 0, 2) == 0.0f); /* degenerate */
    CHECK(pcCnkFaceOrientation(1, 0.001f, 2, 1, 1.001f, 2, 1, 0.001f, 2.000001f) < 0.0f); /* nearly edge-on, exact sign */

    /* Strip triangles alternate facing; expansion after any clipping kick must
     * retain exactly the same logical winding as the native strip. */
    for (i = 2; i < 8; i++) {
        pcCnkStripTriangleIndices(i, &a, &b, &c);
        CHECK(c == i);
        CHECK((i & 1u) ? (a == i - 1 && b == i - 2) : (a == i - 2 && b == i - 1));
    }
    printf("CNK winding: %d fallos\n", failures);
    return failures != 0;
}
