/* Ver pc/include/pc_frame_interp.h. Solo int/float (sin `long`). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "pc_frame_interp.h"

void pcInterpDefaults(PcInterpParams* p)
{
    p->far_px = 256.0f;
    p->cut_median_px = 48.0f;
    p->uv_tol = 0.05f;
    p->uv_check = 1;
    p->mode_mask = (1 << 2) | (1 << 3) | (1 << 4);
    p->min_paired = 0.5f;
    p->max_far_frac = 0.35f;
}

static int eligible(const PcInterpDraw* d, const PcInterpParams* p)
{
    return d->screen_space >= 0 && d->screen_space < 31 && ((p->mode_mask >> d->screen_space) & 1) && d->count > 0 && d->v != NULL;
}

static int same_key(const PcInterpDraw* a, const PcInterpDraw* b)
{
    return a->topology == b->topology && a->count == b->count && a->texture == b->texture && a->screen_space == b->screen_space &&
           a->textured == b->textured && a->blend == b->blend && a->depth_test == b->depth_test && a->depth_write == b->depth_write;
}

/* u,v de un vertice: crudas o divididas por q (en los modos crudos S,T llegan multiplicadas por Q y cambian con la profundidad). */
static int uv_close(const PcNativeVertex* a, const PcNativeVertex* b, float tol)
{
    float qa = a->q, qb = b->q;
    if (fabsf(a->u - b->u) <= tol && fabsf(a->v - b->v) <= tol) return 1;
    if (fabsf(qa) > 1e-6f && fabsf(qb) > 1e-6f)
        return fabsf(a->u / qa - b->u / qb) <= tol && fabsf(a->v / qa - b->v / qb) <= tol;
    return 0;
}

static int same_mesh(const PcInterpDraw* a, const PcInterpDraw* b, float tol)
{
    int k;
    for (k = 0; k < a->count; k++)
        if (!uv_close(&a->v[k], &b->v[k], tol)) return 0;
    return 1;
}

static int cmp_float(const void* x, const void* y)
{
    float a = *(const float*)x, b = *(const float*)y;
    return a < b ? -1 : (a > b ? 1 : 0);
}

int pcInterpPlan(const PcInterpDraw* prev, int np, const PcInterpDraw* cur, int nc, const PcInterpParams* prm, int* pair_out, unsigned char* lerp_out, PcInterpStats* stats)
{
    static float* disp;
    static int disp_cap;
    PcInterpParams dflt;
    PcInterpStats st;
    int i, j, p = 0, nd = 0;
    if (!prm) { pcInterpDefaults(&dflt); prm = &dflt; }
    memset(&st, 0, sizeof(st));
    for (i = 0; i < nc; i++) { pair_out[i] = -1; lerp_out[i] = 0; }
    if (nc > disp_cap) {
        float* d = (float*)realloc(disp, (size_t)nc * sizeof(float));
        if (!d) { if (stats) { *stats = st; stats->cut = 1; } return 1; }
        disp = d; disp_cap = nc;
    }
    for (i = 0; i < nc; i++) {
        int found = -1, keyseen = 0, k, lim;
        if (!eligible(&cur[i], prm)) continue;
        st.draws_3d++;
        lim = p + PC_INTERP_WINDOW;
        if (lim > np) lim = np;
        for (j = p; j < lim; j++) {
            if (!eligible(&prev[j], prm) || !same_key(&prev[j], &cur[i])) continue;
            keyseen = 1;
            if (prm->uv_check && !same_mesh(&prev[j], &cur[i], prm->uv_tol)) continue;
            found = j;
            break;
        }
        if (found < 0) { if (keyseen) st.rejected_uv++; continue; }
        pair_out[i] = found;
        p = found + 1;
        st.paired++;
        {
            float maxd = 0.0f, sum = 0.0f;
            for (k = 0; k < cur[i].count; k++) {
                float dx = fabsf(cur[i].v[k].x - prev[found].v[k].x);
                float dy = fabsf(cur[i].v[k].y - prev[found].v[k].y);
                float m = dx > dy ? dx : dy;
                if (m > maxd) maxd = m;
                sum += m;
            }
            disp[nd++] = sum / (float)cur[i].count;
            if (maxd > prm->far_px) st.rejected_far++;
            else { lerp_out[i] = 1; st.lerped++; }
        }
    }
    if (nd > 0) {
        qsort(disp, (size_t)nd, sizeof(float), cmp_float);
        st.median_px = disp[nd / 2];
    }
    st.cut = 0;
    if (st.draws_3d == 0 || (float)st.paired < prm->min_paired * (float)st.draws_3d) st.cut = 1;
    else if (st.paired > 0 && (float)st.rejected_far > prm->max_far_frac * (float)st.paired) st.cut = 1;
    else if (st.median_px > prm->cut_median_px) st.cut = 1;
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
