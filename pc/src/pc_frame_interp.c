/* Ver pc/include/pc_frame_interp.h. Solo int/float (sin `long`). */
#include <math.h>
#include <string.h>

#include "pc_frame_interp.h"

static int eligible(const PcInterpDraw* d)
{
    return d->screen_space >= 2 && d->screen_space <= 4 && d->count > 0 && d->v != NULL;
}

static int same_key(const PcInterpDraw* a, const PcInterpDraw* b)
{
    return a->topology == b->topology && a->count == b->count && a->texture == b->texture && a->screen_space == b->screen_space &&
           a->textured == b->textured && a->blend == b->blend && a->depth_test == b->depth_test && a->depth_write == b->depth_write;
}

int pcInterpPlan(const PcInterpDraw* prev, int np, const PcInterpDraw* cur, int nc, int* pair_out, unsigned char* lerp_out, PcInterpStats* stats)
{
    PcInterpStats st;
    int i, j, p = 0;
    memset(&st, 0, sizeof(st));
    for (i = 0; i < nc; i++) { pair_out[i] = -1; lerp_out[i] = 0; }
    for (i = 0; i < nc; i++) {
        int found = -1, k, lim;
        if (!eligible(&cur[i])) continue;
        st.draws_3d++;
        lim = p + PC_INTERP_WINDOW;
        if (lim > np) lim = np;
        for (j = p; j < lim; j++) {
            if (eligible(&prev[j]) && same_key(&prev[j], &cur[i])) { found = j; break; }
        }
        if (found < 0) continue;
        pair_out[i] = found;
        p = found + 1;
        st.paired++;
        {
            int far_jump = 0;
            for (k = 0; k < cur[i].count; k++) {
                float dx = cur[i].v[k].x - prev[found].v[k].x;
                float dy = cur[i].v[k].y - prev[found].v[k].y;
                if (fabsf(dx) > PC_INTERP_FAR_PX || fabsf(dy) > PC_INTERP_FAR_PX) { far_jump = 1; break; }
            }
            if (far_jump) st.rejected_far++;
            else { lerp_out[i] = 1; st.lerped++; }
        }
    }
    st.cut = 0;
    if (st.draws_3d == 0 || (float)st.paired < PC_INTERP_MIN_PAIRED * (float)st.draws_3d) st.cut = 1;
    else if (st.paired > 0 && (float)st.rejected_far > PC_INTERP_MAX_FAR * (float)st.paired) st.cut = 1;
    if (stats) *stats = st;
    return st.cut;
}

void pcInterpVertices(const PcNativeVertex* a, const PcNativeVertex* b, int n, float t, PcNativeVertex* out)
{
    int i;
    for (i = 0; i < n; i++) {
        out[i] = b[i];
        out[i].x = a[i].x + t * (b[i].x - a[i].x);
        out[i].y = a[i].y + t * (b[i].y - a[i].y);
    }
}
