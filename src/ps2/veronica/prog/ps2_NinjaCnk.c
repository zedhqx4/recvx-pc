#include "../../../ps2/veronica/prog/ps2_NinjaCnk.h"
#include "../../../ps2/veronica/prog/objitm.h"
#include "../../../ps2/veronica/prog/ps2_dummy.h"
#include "../../../ps2/veronica/prog/ps2_NaDraw2D.h"
#include "../../../ps2/veronica/prog/ps2_NaFog.h"
#include "../../../ps2/veronica/prog/ps2_NaMath.h"
#include "../../../ps2/veronica/prog/ps2_NaMatrix.h"
#include "../../../ps2/veronica/prog/ps2_NaSystem.h"
#include "../../../ps2/veronica/prog/ps2_NaTextureFunction.h"
#include "../../../ps2/veronica/prog/ps2_NaView.h"
#include "../../../ps2/veronica/prog/ps2_Vu1Strip.h"
#include "../../../../pc/include/pc_game_profile.h"
#include "../../../../pc/include/pc_cnk_winding.h"
#include "../../../../pc/include/pc_renderer.h"
#include <emmintrin.h>
#include <stdlib.h>
#include "../../../../pc/include/pc_vu.h"
#include "../../../../pc/include/pc_calcpoint.h"
#include "../../../../pc/include/pc_clip.h"
#include "../../../../pc/include/pc_platform.h"

/* Perfil opt-in (debug=1, profile_game=1): cuantas tiras de la ruta del EE llegan a vu1Draw* y cuantas se descartan por
 * recorte de frustum tras pasar todos sus vertices por _CVV. Una linea "PROFILE cnk strips" cada 20000 tiras. */
static unsigned int pcck_strips, pcck_culled, pcck_verts;
static void pcCnkCount(unsigned int verts, int culled)
{
    pcck_strips++;
    pcck_verts += verts;
    if (culled) pcck_culled++;
    if (pcck_strips >= 20000)
    {
        pcLog("PROFILE cnk strips: %u tiras, %u descartadas por frustum (%.0f%%), %u vertices por _CVV (%.1f por tira)",
              pcck_strips, pcck_culled, 100.0 * pcck_culled / pcck_strips, pcck_verts, (double)pcck_verts / pcck_strips);
        pcck_strips = pcck_culled = pcck_verts = 0;
    }
}
#define PC_CNK_COUNT(verts, culled) do { if (pcGameProfileEnabled()) pcCnkCount((verts), (culled)); } while (0)

static VU1_STRIP_BUF* pNaCnkVerBufTop;
static int iNaCnkVerBufMax;
static float (*pcCnkOptNormals)[3];
static PcNativeVertex* pcCnkOptVertices;
static unsigned char* pcCnkOptNormalValid;
static int pcCnkOptNormalCapacity;
static unsigned short* pcCnkOptIndexScratch;
static PcNativeVertex* pcCnkOptVertexScratch;
static unsigned int pcCnkOptStripCapacity;
static void pcCnkOptDraw(unsigned long prim, PcNativeVertex* vertices, unsigned int count, int cull);
extern unsigned int ulNaCnkFlagConstMaterial;
extern CNK_LIGHTING* pNaCnkCrntLighting;
extern VU1_COLOR NaCnkConstantMaterial;
extern float fNaCnkConstantA;
extern float fNaCnkAlphaMaterial;
static int pcCnkGeometryOpt(void)
{
    static int enabled = -1;
    if (enabled < 0)
    {
        enabled = pcIniGetInt("geometry_opt", 0) != 0;
        if (enabled) pcCnkTrace("CNK_GEOMETRY option=1 runtime route markers follow");
    }
    return enabled;
}

static int pcCnkOptEnsureNormals(int count)
{
    float (*normals)[3];
    PcNativeVertex* vertices;
    unsigned char* valid;
    if (count <= 0) return 0;
    if (pcCnkOptNormals != NULL && pcCnkOptNormalValid != NULL && count <= pcCnkOptNormalCapacity) return 1;
    normals = (float (*)[3])realloc(pcCnkOptNormals, (size_t)count * sizeof(*normals));
    if (normals == NULL) return 0;
    pcCnkOptNormals = normals;
    vertices = (PcNativeVertex*)realloc(pcCnkOptVertices, (size_t)count * sizeof(*vertices));
    if (vertices == NULL) return 0;
    pcCnkOptVertices = vertices;
    valid = (unsigned char*)realloc(pcCnkOptNormalValid, (size_t)count);
    if (valid == NULL) return 0;
    pcCnkOptNormalValid = valid;
    memset(pcCnkOptNormalValid, 0, (size_t)count);
    pcCnkOptNormalCapacity = count;
    return 1;
}

static int pcCnkOptEnsureStrip(unsigned int count)
{
    unsigned short* indices;
    PcNativeVertex* vertices;
    if (count <= pcCnkOptStripCapacity && pcCnkOptIndexScratch != NULL && pcCnkOptVertexScratch != NULL) return 1;
    indices = (unsigned short*)realloc(pcCnkOptIndexScratch, (size_t)count * sizeof(*indices));
    if (indices == NULL) return 0;
    pcCnkOptIndexScratch = indices;
    vertices = (PcNativeVertex*)realloc(pcCnkOptVertexScratch, (size_t)(count - 2u) * 3u * sizeof(*vertices));
    if (vertices == NULL) return 0;
    pcCnkOptVertexScratch = vertices;
    pcCnkOptStripCapacity = count;
    return 1;
}

/* Native CNK shading. This consumes the solver's light accumulation and CNK
 * material state directly; the opt path never builds a VU1_STRIP_BUF or calls
 * the VU1 color/cull helpers. Values are in the renderer's legacy 0..255
 * vertex-color scale. */
static float pcCnkOptClamp01(float x)
{
    if (!(x > 0.0f)) return 0.0f;
    return x < 1.0f ? x : 1.0f;
}

static void pcCnkOptShade(unsigned short mode, const PcNativeVertex* in, PcNativeVertex* out)
{
    const VU1_COLOR* diffuse = ulNaCnkFlagConstMaterial ? &NaCnkConstantMaterial : pNaCnkCrntLighting->pDiffuse;
    const VU1_COLOR* ambient = ulNaCnkFlagConstMaterial ? &NaCnkConstantMaterial : pNaCnkCrntLighting->pAmbient;
    const VU1_COLOR* specular = ulNaCnkFlagConstMaterial ? &NaCnkConstantMaterial : pNaCnkCrntLighting->pSpecula;
    const float c[3] = { in->r, in->g, in->b };
    const float vertex_alpha = in->a;
    const float amb[3] = { ambient->fR, ambient->fG, ambient->fB };
    const float dif[3] = { diffuse->fR, diffuse->fG, diffuse->fB };
    const float spe[3] = { specular->fR, specular->fG, specular->fB };
    float rgb[3];
    int k;
    for (k = 0; k < 3; ++k)
    {
        const float x = c[k];
        float a = 0.0f, b = 0.0f;
        switch (mode & 15)
        {
        case 0: a = x * 128.0f; break;
        case 1: a = dif[k] * 128.0f; break;
        case 2: a = 128.0f; break;
        case 3: a = pcCnkOptClamp01(x) * dif[k] * 128.0f; break;
        case 4: a = pcCnkOptClamp01(x + amb[k]) * dif[k] * 128.0f; break;
        case 5: a = (pcCnkOptClamp01(x) + pcCnkOptClamp01(x - 1.0f)) * x * 128.0f; break;
        case 6: a = pcCnkOptClamp01(x) * dif[k] * 128.0f + pcCnkOptClamp01(x + amb[k] - 1.0f) * spe[k] * 128.0f; break;
        case 7: { float p = 1.0f; int n; for (n = 0; n < 17; ++n) p *= x; a = pcCnkOptClamp01(x) * dif[k] * 128.0f + pcCnkOptClamp01(p) * spe[k] * 128.0f; break; }
        case 8: a = pcCnkOptClamp01(x - 1.0f) * spe[k] * 128.0f + pcCnkOptClamp01(x + amb[k]) * dif[k] * 128.0f; break;
        case 9: b = x + amb[k]; a = pcCnkOptClamp01(b) * dif[k] * 128.0f + pcCnkOptClamp01(b - 1.0f) * spe[k] * 128.0f; break;
        case 10: { float d = x + amb[k], p = 1.0f; int n; for (n = 0; n < 17; ++n) p *= d; a = pcCnkOptClamp01(d) * dif[k] * 128.0f + pcCnkOptClamp01(p) * spe[k] * 128.0f; break; }
        default: a = 128.0f; break;
        }
        rgb[k] = a;
    }
    out->r = rgb[0] / 255.0f;
    out->g = rgb[1] / 255.0f;
    out->b = rgb[2] / 255.0f;
    out->a = (mode & 15) == 0 ? vertex_alpha * 2.0f :
             (ulNaCnkFlagConstMaterial ? fNaCnkConstantA : fNaCnkAlphaMaterial);
}

/* Keep the strip's source winding and classify from its unprojected view-space
 * positions. Screen clipping/projection is deliberately absent from this test. */
static float pcCnkOptFaceZ(const PcNativeVertex* a, const PcNativeVertex* b, const PcNativeVertex* c)
{
    return pcCnkFaceOrientation(a->x, a->y, a->z,
                                b->x, b->y, b->z,
                                c->x, c->y, c->z);
}

/* Match the CNK clip AND used by njCnkDrawModelLocal's type-51 vlist test,
 * directly from the already transformed view positions. */
static unsigned int pcCnkOptClipFlags(const float* view, float x, float y, float z)
{
    const float cx = view[0] * x + view[4] * y + view[8] * z + view[12];
    const float cy = view[1] * x + view[5] * y + view[9] * z + view[13];
    const float cz = view[2] * x + view[6] * y + view[10] * z + view[14];
    const float cw = view[3] * x + view[7] * y + view[11] * z + view[15];
    const float aw = fabsf(cw);
    unsigned int flags = 0;
    if (cx > aw) flags |= 0x01;
    if (cx < -aw) flags |= 0x02;
    if (cy > aw) flags |= 0x04;
    if (cy < -aw) flags |= 0x08;
    if (cz > aw) flags |= 0x10;
    if (cz < -aw) flags |= 0x20;
    return flags;
}

static void pcCnkOptEmitUvStrip(unsigned short* data, unsigned int count, float uv_scale,
                                unsigned short color_mode, int single, unsigned long prim)
{
    unsigned int i, emitted = 0;
    static unsigned int trace_drops, trace_draws;
    float texture_width = 1.0f, texture_height = 1.0f;
    if (count < 3) return;
    if (!pcCnkOptEnsureStrip(count))
    {
        if (trace_drops++ < 16) pcCnkTrace("CNK_GEOMETRY strip_drop reason=scratch-allocation count=%u", count);
        return;
    }
    pcRendererCurrentTextureSize(&texture_width, &texture_height);
    for (i = 2; i < count; ++i)
    {
        unsigned int a = (i & 1u) ? i - 1u : i - 2u;
        unsigned int b = (i & 1u) ? i - 2u : i - 1u;
        unsigned int c = i;
        PcNativeVertex tri[3];
        const unsigned int ids[3] = { data[3u * a], data[3u * b], data[3u * c] };
        unsigned int k;
        for (k = 0; k < 3; ++k)
        {
            if (ids[k] >= (unsigned int)pcCnkOptNormalCapacity || !pcCnkOptNormalValid[ids[k]])
            {
                if (trace_drops++ < 16) pcCnkTrace("CNK_GEOMETRY strip_drop reason=missing-source-vertex strip_count=%u source_index=%u capacity=%d valid=%d",
                                                    count, ids[k], pcCnkOptNormalCapacity,
                                                    ids[k] < (unsigned int)pcCnkOptNormalCapacity ? pcCnkOptNormalValid[ids[k]] : 0);
                return;
            }
            tri[k] = pcCnkOptVertices[ids[k]];
            tri[k].u = (float)data[3u * (k == 0 ? a : (k == 1 ? b : c)) + 1u] * uv_scale * texture_width;
            tri[k].v = (float)data[3u * (k == 0 ? a : (k == 1 ? b : c)) + 2u] * uv_scale * texture_height;
        }
        if (single && !pcCnkSingleFaceVisible(pcCnkOptFaceZ(&tri[0], &tri[1], &tri[2]))) continue;
        pcCnkOptShade(color_mode, &tri[0], &tri[0]);
        pcCnkOptShade(color_mode, &tri[1], &tri[1]);
        pcCnkOptShade(color_mode, &tri[2], &tri[2]);
        pcCnkOptVertexScratch[emitted++] = tri[0];
        pcCnkOptVertexScratch[emitted++] = tri[1];
        pcCnkOptVertexScratch[emitted++] = tri[2];
    }
    if (emitted)
    {
        if (trace_draws++ < 16) pcCnkTrace("CNK_GEOMETRY strip_draw count=%u emitted=%u uv_scale=%.9g color_mode=%u single=%d first=(%.3f,%.3f,%.3f rgba=%.3f,%.3f,%.3f,%.3f uv=%.4f,%.4f)",
                                           count, emitted, uv_scale, color_mode, single,
                                           pcCnkOptVertexScratch[0].x, pcCnkOptVertexScratch[0].y, pcCnkOptVertexScratch[0].z,
                                           pcCnkOptVertexScratch[0].r, pcCnkOptVertexScratch[0].g,
                                           pcCnkOptVertexScratch[0].b, pcCnkOptVertexScratch[0].a,
                                           pcCnkOptVertexScratch[0].u, pcCnkOptVertexScratch[0].v);
        pcCnkOptDraw(prim, pcCnkOptVertexScratch, emitted, 0);
    }
    else if (single && trace_drops++ < 16)
        pcCnkTrace("CNK_GEOMETRY strip_drop reason=backface-or-degenerate count=%u", count);
}

static void pcCnkOptDraw(unsigned long prim, PcNativeVertex* vertices, unsigned int count, int cull)
{
    PcNativeDrawState state;
    unsigned int texture = pcRendererCurrentTexture();
    memset(&state, 0, sizeof(state));
    state.texture = texture;
    pcRendererCurrentTextureSize(&state.texture_width, &state.texture_height);
    pcRendererCurrentTextureCombine(&state.texture_function, &state.texture_alpha);
    state.textured = (prim & PC_PRIM_TME) != 0 && texture != 0;
    state.blend = (prim & PC_PRIM_ABE) != 0;
    /* Keep blended CNK draws in the native OT queue. Its opaque-alpha pass
     * writes depth for alpha-128 surfaces; the translucent pass tests depth
     * but leaves it untouched, so additive lights remain occluded correctly. */
    state.depth_test = 1;
    state.depth_write = !state.blend;
    state.alpha_test = 1;
    state.alpha_ref = 0.004f;
    state.linear_filter = 1;
    state.screen_space = 0;
    state.cull_backfaces = cull;
    state.fog = (prim & PC_PRIM_FGE) != 0;
    state.cnk_geometry = 1;
    pcRendererDrawTriangles(vertices, (int)count, &state);
}
static VU1_STRIP_BUF NaCnkStrBufTop[200];
static unsigned int Vu0ClipFlag;
static unsigned int Ps2_chunk_buff_flip;
unsigned int ulCnkCurrentDrawMode;
unsigned short* uspCnkCrntTexColCalcTbl;
CNK_LIGHTING* pNaCnkCrntLighting;
void* vpDummy;
unsigned char ucNaCnkAttr;
unsigned int ulNaCnkFlagModelClip;
unsigned int ulNaCnkFlagConstAttr;
unsigned int ulNaCnkFlagConstMaterial;
int lCnkModClipFace;
CHUNK_HEAD* (*pCnkFuncTbl[76])(CHUNK_HEAD*) = 
{
	njCnkCn,
	njCnkCbBa,
	njCnkCbDa,
	njCnkCbExp,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkCtTid,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkCmD,
	njCnkCmA,
	njCnkCmDa,
	njCnkCmS,
	njCnkCmDs,
	njCnkCmAs,
	njCnkCmDas,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkCvVn,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkCvVnPs2,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkDefaultLong,
	njCnkCoP3,
	njCnkCoP4,
	njCnkCoSt,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkCs,
	njCnkCsUvn,
	njCnkCsUvh,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort,
	njCnkDefaultShort
};
void (*pCnkCsVu1FuncTbl[32])(unsigned long, VU1_STRIP_BUF*, unsigned short, unsigned short) = 
{
	vu1DrawTriangleStripOpaqueDouble,
	vu1DrawTriangleStripOpaqueDouble,
	vu1DrawTriangleStripOpaqueSingle,
	vu1DrawTriangleStripOpaqueSingle,
	NULL,
	NULL,
	NULL,
	NULL,
	vu1DrawTriangleStripTransDouble,
	vu1DrawTriangleStripTransDouble,
	vu1DrawTriangleStripTransSingle,
	vu1DrawTriangleStripTransSingle,
	NULL,
	NULL,
	NULL,
	NULL,
	vu1DrawTriangleStripOpaqueDouble,
	vu1DrawTriangleStripOpaqueDouble,
	vu1DrawTriangleStripOpaqueDouble,
	vu1DrawTriangleStripOpaqueDouble,
	NULL,
	NULL,
	NULL,
	NULL,
	vu1DrawTriangleStripTransDouble,
	vu1DrawTriangleStripTransDouble,
	vu1DrawTriangleStripTransDouble,
	vu1DrawTriangleStripTransDouble,
	vu1DrawTriangleStripTransDoubleI,
	vu1DrawTriangleStripTransDoubleI,
	vu1DrawTriangleStripTransDoubleI,
	vu1DrawTriangleStripTransDoubleI
};
unsigned short usCnkCsPolColorCalcFunc[8] = { 4, 2, 4, 2, 4, 2, 4, 2 };
unsigned short usCnkCsTexColorCalcFunc[4][8] = { { 9, 2, 4, 2, 6, 2, 3, 2 }, { 9, 2, 4, 2, 6, 2, 3, 2 }, 
												 { 10, 2, 4, 2, 7, 2, 3, 2 }, { 8, 2, 4, 2, 5, 2, 3, 2 } };
int lNaCnkSrcAlphaMode[8] = { 11, 10, 3, 5, 8, 6, 2, 4 };
int lNaCnkDstAlphaMode[8] = { 11, 10, 9, 7, 8, 6, 2, 4 };
int lNaCnkSrcBlendMode = 8;
int lNaCnkDstBlendMode = 6;
VU1_COLOR NaCnkDefaultOne = { 1.0f, 1.0f, 1.0f, 1.0f };
float fNaCnkConstantA = 1.0f;
float fNaCnkConstantR = 1.0f;
float fNaCnkConstantG = 1.0f;
float fNaCnkConstantB = 1.0f;
VU1_COLOR NaCnkConstantMaterial = { 1.0f, 1.0f, 1.0f, 1.0f };
float fNaCnkAlphaMaterial = { 1.0f }; 
VU1_COLOR NaCnkDiffuseMaterial __attribute__((aligned(64))) = { 1.0f, 1.0f, 1.0f, 1.0f };
float fNaCnkMaterialSpeE = 17.0f;
VU1_COLOR NaCnkSpeculaMaterial __attribute__((aligned(64))) = { 1.0f, 1.0f, 1.0f, 1.0f };
VU1_COLOR NaCnkAmbientMaterial __attribute__((aligned(64))) = { 1.0f, 1.0f, 1.0f, 1.0f };
VU1_COLOR NaCnkAmbientFunctionEm __attribute__((aligned(64))) = { 1.0f, 1.0f, 1.0f, 1.0f };
VU1_COLOR NaCnkAmbientFunctionSm = { 1.0f, 1.0f, 1.0f, 1.0f };
VU1_COLOR NaCnkAmbientEs __attribute__((aligned(64))) = { 1.0f, 1.0f, 1.0f, 1.0f };
VU1_COLOR NaCnkAmbientEm __attribute__((aligned(64))) = { 1.0f, 1.0f, 1.0f, 1.0f };
VU1_COLOR NaCnkAmbientSs __attribute__((aligned(64))) = { 1.0f, 1.0f, 1.0f, 1.0f };
VU1_COLOR NaCnkAmbientSm = { 1.0f, 1.0f, 1.0f, 1.0f };
CNK_LIGHT NaCnkLightEs __attribute__((aligned(64))) = { 1.401298464f, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 };
CNK_LIGHT NaCnkLightEm[6] = { { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 } };
CNK_LIGHT NaCnkLightSs = { 1.401298464f, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 };
CNK_LIGHT NaCnkLightSm[6] = { { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 },
														   { 0, 0, 1.0f, 10.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0, 0, 0, 0, 0, 0, 0, 0 } };
CNK_LIGHTING NaCnkLighting[4] = { { &NaCnkLightEs, 1, &NaCnkDefaultOne, &NaCnkSpeculaMaterial, &NaCnkAmbientEs, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
														       { NaCnkLightEm, 6, &NaCnkDefaultOne, &NaCnkDefaultOne, &NaCnkAmbientEm, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
														       { &NaCnkLightSs, 1, &NaCnkDiffuseMaterial, &NaCnkSpeculaMaterial, &NaCnkAmbientSs, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
														       { NaCnkLightSm, 6, &NaCnkDiffuseMaterial, &NaCnkDefaultOne, &NaCnkAmbientSm, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } };
/*unsigned int njCnkConvTest; - unused*/
extern void VU0_CALCPOINT() __attribute__((section(".vutext")));
extern void VU0_CALCPOINT_END() __attribute__((section(".vutext")));
extern void VU0_CALCPOINT_INIT() __attribute__((section(".vutext")));

// 100% matching!
void	njInit3D( NJS_VERTEX_BUF *vbuf, Int vn )
{
    pNaCnkVerBufTop = (VU1_STRIP_BUF*)vbuf; 
    
    iNaCnkVerBufMax = vn; 
    if (pcCnkGeometryOpt()) pcCnkOptEnsureNormals(vn);
    
    _Init_ScissorSystem(); 
}

// 100% matching!
void	njDrawModel( NJS_MODEL *model )
{
    vpDummy = model;
}

// 100% matching!
void	njControl3D( Uint32 flag )
{
    _nj_control_3d_flag_ = Ps2_njControl3D_flag = flag;
    
    Ps2_use_pt_flag = flag & 0x4000;
    
    ulNaCnkFlagConstMaterial = flag & 0x10;
    ulNaCnkFlagConstAttr = flag & 0x800;
    
    ulNaCnkFlagModelClip = flag & 0x100;
}

// 100% matching!
void	njSetConstantAttr( Uint32 and_attr, Uint32 or_attr )
{
    ucNaCnkAttr &= and_attr >> 8;
    ucNaCnkAttr |= or_attr >> 8;
}

// 100% matching!
void	njSetConstantMaterial( NJS_ARGB *mat )
{
    fNaCnkConstantA = mat->a; 
    fNaCnkConstantR = mat->r; 
    fNaCnkConstantG = mat->g; 
    fNaCnkConstantB = mat->b; 

    NaCnkConstantMaterial.fA = mat->a;
    NaCnkConstantMaterial.fR = mat->r;
    NaCnkConstantMaterial.fG = mat->g;
    NaCnkConstantMaterial.fB = mat->b;
}

// 100% matching!
void njSetCnkBlendMode(Uint32 attr)
{
    lNaCnkSrcBlendMode = lNaCnkSrcAlphaMode[(attr >> 3) & 0x7]; 
    lNaCnkDstBlendMode = lNaCnkDstAlphaMode[attr & 0x7];
}

// 100% matching!
void    njCnkModDrawModel( NJS_CNK_MODEL *model ) 
{
    njCnkDrawModelLocalMod(model);
}

// 100% matching!
void    njCnkSetEasyLight( Float x,Float y,Float z ) 
{
    NaCnkLightEs.fCx = -x;
    NaCnkLightEs.fCy = -y;
    NaCnkLightEs.fCz = -z;
}

// 100% matching!
void    njCnkSetEasyLightIntensity( Float inten, Float ambient ) 
{
    NaCnkLightEs.fI = inten;
    
    NaCnkAmbientEs.fB = ambient;
    NaCnkAmbientEs.fG = ambient;
    NaCnkAmbientEs.fR = ambient;
}

// 100% matching!
void    njCnkSetEasyLightColor( Float r, Float g, Float b ) 
{    
    NaCnkLightEs.fR = r;    
    NaCnkLightEs.fG = g;    
    NaCnkLightEs.fB = b;
}

// 100% matching! 
void    njCnkSetEasyMultiLight(Int num)
{
    NaCnkLighting[1].lLightMax = num;
    
    njCnkSetEasyMultiLightSwitch(0, 1);
}

// 100% matching!
void    njCnkSetEasyMultiLightSwitch(Int light, Int flag) 
{
    int lCnt; // not from the debugging symbols

    if (light == 0) 
    {
        for (lCnt = 0; lCnt < NaCnkLighting[1].lLightMax; lCnt++) 
        {
            NaCnkLightEm[lCnt].ulState = flag;
        }
    } 
    else 
    {
        NaCnkLightEm[light - 1].ulState = flag;
    }    
}

// 100% matching!
void    njCnkSetEasyMultiAmbient(Float ar, Float ag, Float ab)
{
    NaCnkAmbientFunctionEm.fR = ar;
    NaCnkAmbientFunctionEm.fG = ag;
    NaCnkAmbientFunctionEm.fB = ab;
    
    NaCnkAmbientEm.fR = ar * NaCnkAmbientMaterial.fR;
    NaCnkAmbientEm.fG = ag * NaCnkAmbientMaterial.fG;
    NaCnkAmbientEm.fB = ab * NaCnkAmbientMaterial.fB;
}

// 100% matching!
void    njCnkSetEasyMultiLightColor(Int light, Float lr, Float lg, Float lb)
{
    int lCnt; // not from the debugging symbols

    lCnt = light - 1;
    
    NaCnkLightEm[lCnt].fR = lr;
    NaCnkLightEm[lCnt].fG = lg;
    NaCnkLightEm[lCnt].fB = lb;
}

// 100% matching!
void    njCnkSetEasyMultiLightVector(Float vx, Float vy, Float vz)
{
    NaCnkLightEm->fWx = -vx;
    NaCnkLightEm->fWy = -vy;
    NaCnkLightEm->fWz = -vz;
    
    NaCnkLightEm->ulMode = 0;
}

// 100% matching!
void    njCnkSetEasyMultiLightPoint(Int light, Float px, Float py, Float pz)
{
    int lCnt; // not from the debugging symbols

    lCnt = light - 1;
    
    NaCnkLightEm[lCnt].fWx = px;
    NaCnkLightEm[lCnt].fWy = py;
    NaCnkLightEm[lCnt].fWz = pz;
    
    NaCnkLightEm[lCnt].ulMode = 1;
}

// 100% matching!
void    njCnkSetEasyMultiLightRange(Int light, Float nrange, Float frange)
{
    int lCnt; // not from the debugging symbols

    lCnt = light - 1;

    NaCnkLightEm[lCnt].fNearRR = nrange * nrange;
    NaCnkLightEm[lCnt].fFarRR = frange * frange;
    
    NaCnkLightEm[lCnt].ulMode = 1;
}

// 100% matching!
void    njCnkSetEasyMultiLightMatrices(void)
{
    int lCnt;  
    
    for (lCnt = 0; lCnt < NaCnkLighting[1].lLightMax; lCnt++) 
    {
        if (NaCnkLightEm[lCnt].ulState != 0) 
        {
            if (NaCnkLightEm[lCnt].ulMode == 0) 
            {
                njPushMatrixEx();
                
                njUnitTransPortion(NULL);
                
                njCalcPoint(NULL, (NJS_POINT3*)&NaCnkLightEm[lCnt].fWx, (NJS_POINT3*)&NaCnkLightEm[lCnt].fCx);
                
                njPopMatrixEx();
            } 
            else 
            {
                njCalcPoint(NULL, (NJS_POINT3*)&NaCnkLightEm[lCnt].fWx, (NJS_POINT3*)&NaCnkLightEm[lCnt].fCx);
            }
        }
    }
}

// 100% matching!
void    njCnkSetSimpleLight( Float x,Float y,Float z )
{
    NaCnkLightSs.fCx = -x;
    NaCnkLightSs.fCy = -y;
    NaCnkLightSs.fCz = -z;
}

// 100% matching!
void    njCnkSetSimpleLightIntensity( Float inten, Float ambient ) 
{
    NaCnkLightSs.fI = inten;
    
    NaCnkAmbientSs.fB = ambient;
    NaCnkAmbientSs.fG = ambient;
    NaCnkAmbientSs.fR = ambient;
}

// 100% matching!
void    njCnkSetSimpleLightColor( Float r, Float g, Float b )
{
    NaCnkLightSs.fR = r;
    NaCnkLightSs.fG = g;
    NaCnkLightSs.fB = b;
}

// 100% matching!
void    njCnkSetSimpleMultiLight(Int num)
{
    NaCnkLighting[3].lLightMax = num;
    
    njCnkSetSimpleMultiLightSwitch(0, 1);
}

// 100% matching!
void    njCnkSetSimpleMultiLightSwitch(Int light, Int flag)
{
    int lCnt; // not from the debugging symbols

    if (light == 0) 
    {
        for (lCnt = 0; lCnt < NaCnkLighting[3].lLightMax; lCnt++) 
        {
            NaCnkLightSm[lCnt].ulState = flag;
        }
    } 
    else 
    {
        NaCnkLightSm[light - 1].ulState = flag;
    }
}

// 100% matching!
void    njCnkSetSimpleMultiAmbient(Float ar, Float ag, Float ab)
{
    NaCnkAmbientFunctionSm.fR = ar;
    NaCnkAmbientFunctionSm.fG = ag;
    NaCnkAmbientFunctionSm.fB = ab;
    
    NaCnkAmbientSm.fR = ar * NaCnkAmbientMaterial.fR;
    NaCnkAmbientSm.fG = ag * NaCnkAmbientMaterial.fG;
    NaCnkAmbientSm.fB = ab * NaCnkAmbientMaterial.fB;
}

// 100% matching!
void    njCnkSetSimpleMultiLightColor(Int light, Float lr, Float lg, Float lb)
{
    int lCnt; // not from the debugging symbols

    lCnt = light - 1;
    
    NaCnkLightSm[lCnt].fR = lr;
    NaCnkLightSm[lCnt].fG = lg;
    NaCnkLightSm[lCnt].fB = lb;
}

// 100% matching!
void    njCnkSetSimpleMultiLightVector(Float vx, Float vy, Float vz)
{
    NaCnkLightSm->fWx = -vx;
    NaCnkLightSm->fWy = -vy;
    NaCnkLightSm->fWz = -vz;
    
    NaCnkLightSm->ulMode = 0;
}

// 100% matching!
void    njCnkSetSimpleMultiLightPoint(Int light, Float px, Float py, Float pz)
{
    int lCnt; // not from the debugging symbols

    lCnt = light - 1;
    
    NaCnkLightSm[lCnt].fWx = px;
    NaCnkLightSm[lCnt].fWy = py;
    NaCnkLightSm[lCnt].fWz = pz;
    
    NaCnkLightSm[lCnt].ulMode = 1;
}

// 100% matching!
void    njCnkSetSimpleMultiLightRange(Int light, Float nrange, Float frange)
{
    int lCnt; // not from the debugging symbols

    lCnt = light - 1;
    
    NaCnkLightSm[lCnt].fNearRR = nrange * nrange;
    NaCnkLightSm[lCnt].fFarRR = frange * frange;
    
    NaCnkLightSm[lCnt].ulMode = 1;
}

// 100% matching!
void    njCnkSetSimpleMultiLightMatrices(void)
{
    int lCnt;

    for (lCnt = 0; lCnt < NaCnkLighting[3].lLightMax; lCnt++) 
    {
        if (NaCnkLightSm[lCnt].ulState != 0) 
        {
            if (NaCnkLightSm[lCnt].ulMode == 0)
            {
                njPushMatrixEx();
                
                njUnitTransPortion(NULL);
                
                njCalcPoint(NULL, (NJS_POINT3*)&NaCnkLightSm[lCnt].fWx, (NJS_POINT3*)&NaCnkLightSm[lCnt].fCx);
                
                njPopMatrixEx();
            } 
            else 
            {
                njCalcPoint(NULL, (NJS_POINT3*)&NaCnkLightSm[lCnt].fWx, (NJS_POINT3*)&NaCnkLightSm[lCnt].fCx);
            }
        }
    }
}

// 100% matching!
void    njCnkEasyDrawModel( NJS_CNK_MODEL *model )
{
    njCnkSetCurrentDrawMode(0);
    
    njCnkDrawModelLocal(model);
}

// 100% matching!
void    njCnkEasyDrawObject( NJS_CNK_OBJECT *model )
{
    unsigned int ulFlags; 
    int lDrawResult;  

    njCnkSetCurrentDrawMode(0);
    
    for ( ; model != NULL; model = model->sibling) 
    {
        ulFlags = model->evalflags;
    
        njPushMatrixEx();
    
        if (!(ulFlags & 0x1)) 
        {
            njTranslateEx((NJS_VECTOR*)&model->pos[0]);
        }
    
        if (!(ulFlags & 0x2)) 
        {
            njRotateEx(model->ang, ulFlags & 0x20);
        }
    
        if (!(ulFlags & 0x4))
        {
            njScaleEx((NJS_VECTOR*)&model->scl[0]);
        }
    
        if ((ulFlags & 0x8)) 
        {
            lDrawResult = 0;
        } 
        else
        {
            lDrawResult = njCnkDrawModelLocal(model->model);
        }
    
        if (!(ulFlags & 0x10)) 
        {
            if ((!(ulFlags & 0x100)) || (lDrawResult != 0)) 
            {
                njCnkEasyDrawObject(model->child);
            }
        }
    
        njPopMatrixEx();
    }
}

// 100% matching!
void    njCnkEasyMultiDrawModel( NJS_CNK_MODEL *model ) 
{
    njCnkSetCurrentDrawMode(1);
    
    njCnkDrawModelLocal(model);
}

// 100% matching!
void    njCnkEasyMultiDrawObject( NJS_CNK_OBJECT *model )
{
    unsigned int ulFlags; 
    int lDrawResult;    

    njCnkSetCurrentDrawMode(1);
    
    for ( ; model != NULL; model = model->sibling) 
    {
        ulFlags = model->evalflags;
    
        njPushMatrixEx();
    
        if (!(ulFlags & 0x1)) 
        {
            njTranslateEx((NJS_VECTOR*)&model->pos[0]);
        }
    
        if (!(ulFlags & 0x2)) 
        {
            njRotateEx(model->ang, ulFlags & 0x20);
        }
    
        if (!(ulFlags & 0x4))
        {
            njScaleEx((NJS_VECTOR*)&model->scl[0]);
        }
    
        if ((ulFlags & 0x8)) 
        {
            lDrawResult = 0;
        } 
        else
        {
            lDrawResult = njCnkDrawModelLocal(model->model);
        }
    
        if (!(ulFlags & 0x10)) 
        {
            if ((!(ulFlags & 0x100)) || (lDrawResult != 0)) 
            {
                njCnkEasyMultiDrawObject(model->child);
            }
        }
    
        njPopMatrixEx();
    }
}

// 100% matching!
void    njCnkSimpleDrawModel( NJS_CNK_MODEL *model ) 
{
    njCnkSetCurrentDrawMode(2);
    
    njCnkDrawModelLocal(model);
}

// 100% matching!
void    njCnkSimpleMultiDrawModel( NJS_CNK_MODEL *model )
{
    njCnkSetCurrentDrawMode(3);
    
    njCnkDrawModelLocal(model);
}

// 100% matching!
void njCnkSetCurrentDrawMode(unsigned int ulMode) 
{
    ulCnkCurrentDrawMode = ulMode;
    
    uspCnkCrntTexColCalcTbl = usCnkCsTexColorCalcFunc[ulMode];
    
    pNaCnkCrntLighting = &NaCnkLighting[ulMode];
}

// 99.55% matching
int njCnkDrawModelLocal(NJS_CNK_MODEL* pModel) 
{
    NJS_POINT3 Center;      
    float fRW, fRH;              
    float fSX, fSY;              
    float fZ;                 
    CHUNK_HEAD* pCnk;           
    unsigned int modelclipflag; 
    float temp, temp2; // not from the debugging symbols
    int profile_scope = pcGameProfileScope;
    double profile_vlist_ms = 0.0;
    double profile_plist_ms = 0.0;
    double profile_t0 = 0.0;
    double profile_chunk_t0 = 0.0;
    unsigned int profile_vlist_type = 0;
    unsigned int profile_plist_type = 0;
    unsigned int profile_plist_chunks = 0;
    int profile_cnk = profile_scope != PC_GAME_PROFILE_SCOPE_NONE;

    modelclipflag = 0;
    
    if (ulNaCnkFlagModelClip != 0) 
    {
        temp = pModel->r;
        
        if (0 < temp) 
        {
            njCalcPoint(NULL, &pModel->center, &Center);
            
            if ((Center.z + temp) < _fNaViwClipNear) 
            {
                return 0;
            }
            
            if (_fNaViwClipFar < (Center.z - temp))
            {
                return 0;
            }
            
            fZ = fabsf(_nj_screen_.dist / Center.z);
            
            temp2 = temp * fZ;
            
            fRW = temp2 * fNaViwAspectW;
            fRH = temp2 * fNaViwAspectH;
            
            fSX = Center.x * fZ;
            
            {
                /* widescreen: fSX is without the aspect, so the visible half width in these units
                 * grows by 1 / pcVideoWideScale() (about 363 instead of 272 at 16:9; the PS2's 320
                 * left some room at 4:3 but culls models still on screen in widescreen) */
                extern float pcVideoWideScale(void);
                float halfw = fNaViwHalfW / pcVideoWideScale();

                if (((fSX + fRW) < -halfw) || (halfw < (fSX - fRW)))
                {
                    return 0;
                }
            }
            
            fSY = Center.y * fZ;
            
            if ((fSY + fRH) < -fNaViwHalfH) 
            {
                return 0;
            }
            
            if (fNaViwHalfH < (fSY - fRH)) 
            {
                return 0;
            }
        }
    }
    
    njPushMatrixEx();
    
    pCnk = (CHUNK_HEAD*)pModel->vlist;
    
    if (pCnk != NULL)
    {
        if (profile_cnk)
        {
            profile_t0 = pcGameProfileNowMs();
            profile_vlist_type = pCnk->ucType;
        }
        if (pCnk->ucType == 51)
        {
            modelclipflag = 1;
            if (pcCnkGeometryOpt())
            {
                static unsigned int trace_cv_vnps2_models;
                if (trace_cv_vnps2_models++ < 32)
                    pcCnkTrace("CNK_GEOMETRY model_vlist type=51 size=%u clip_and=before:%02x",
                               (unsigned)pCnk->usSize, Vu0ClipFlag & 0x3F);
            }
        }
        
        pCnkFuncTbl[pCnk->ucType](pCnk);
        if (profile_cnk)
        {
            profile_vlist_ms = pcGameProfileNowMs() - profile_t0;
            pcGameProfileRecordCnkType(profile_scope, profile_vlist_type, 0, profile_vlist_ms);
        }
    }
    
    njPopMatrixEx();
    
    if ((modelclipflag != 0) && (Vu0ClipFlag != 0)) 
    {
        if (pcCnkGeometryOpt())
        {
            static unsigned int trace_clip_skips;
            if (trace_clip_skips++ < 32)
                pcCnkTrace("CNK_GEOMETRY model_list status=skipped clip_and=%02x",
                           Vu0ClipFlag & 0x3F);
        }
        if (profile_cnk)
            pcGameProfileRecordCnk(profile_scope, profile_vlist_ms, 0.0, 1, 0);
        return 1;  
    } 
    
    if ((Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys(lNaCnkSrcBlendMode, lNaCnkDstBlendMode);
    }
    
    pCnk = (CHUNK_HEAD*)pModel->plist;
    
    if (profile_cnk && pCnk != NULL)
        profile_t0 = pcGameProfileNowMs();
    if (pCnk != NULL) 
    {
        while (pCnk->ucType != 0xFF) 
        {
            if (profile_cnk)
            {
                profile_plist_type = pCnk->ucType;
                profile_chunk_t0 = pcGameProfileNowMs();
            }
            pCnk = pCnkFuncTbl[pCnk->ucType](pCnk);
            if (profile_cnk)
            {
                profile_plist_chunks++;
                pcGameProfileRecordCnkType(profile_scope, profile_plist_type, 1,
                                             pcGameProfileNowMs() - profile_chunk_t0);
            }
        }
    }
    
    if (profile_cnk)
    {
        if (profile_plist_chunks != 0)
            profile_plist_ms = pcGameProfileNowMs() - profile_t0;
        pcGameProfileRecordCnk(profile_scope, profile_vlist_ms, profile_plist_ms,
                               1, profile_plist_chunks);
    }
    return 1;
}

// 99.41% matching
int njCnkDrawModelLocalMod(NJS_CNK_MODEL* pModel)
{
    NJS_POINT3 Center;      
    float fRW, fRH;              
    float fSX, fSY;              
    float fZ;                 
    CHUNK_HEAD* pCnk;           
    float temp, temp2, temp3; // not from the debugging symbols

    if (ulNaCnkFlagModelClip != 0) 
    {
        temp = pModel->r;
        
        if (0 < temp) 
        {
            njCalcPoint(NULL, &pModel->center, &Center);

            temp3 = Center.z;
            
            PC_DEBUG_PRINTF("POS = %f\n", temp3);
            
            if ((temp3 + temp) < _fNaViwClipNear) 
            {
                return 0;
            }
            
            if (_fNaViwClipFar < (temp3 - temp))
            {
                return 0;
            }
            
            fZ = fabsf(_nj_screen_.dist / temp3);
            
            temp2 = temp * fZ;
            
            fRW = temp2 * fNaViwAspectW;
            fRH = temp2 * fNaViwAspectH;
            
            fSX = Center.x * fZ;
            
            {
                /* widescreen: fSX is without the aspect, so the visible half width in these units
                 * grows by 1 / pcVideoWideScale() (about 363 instead of 272 at 16:9; the PS2's 320
                 * left some room at 4:3 but culls models still on screen in widescreen) */
                extern float pcVideoWideScale(void);
                float halfw = fNaViwHalfW / pcVideoWideScale();

                if (((fSX + fRW) < -halfw) || (halfw < (fSX - fRW)))
                {
                    return 0;
                }
            }
            
            fSY = Center.y * fZ;
            
            if ((fSY + fRH) < -fNaViwHalfH) 
            {
                return 0;
            }
            
            if (fNaViwHalfH < (fSY - fRH)) 
            {
                return 0;
            }
        }
    }
    
    njPushMatrixEx();
    
    pCnk = (CHUNK_HEAD*)pModel->vlist;
    
    if (pModel->vlist != NULL)
    {
        njCnkCvVMod((CHUNK_HEAD*)pModel->vlist);
    }

    njPopMatrixEx();
    
    if (pModel->plist != NULL) 
    {
        njCnkCoP3((CHUNK_HEAD*)pModel->plist);
    }
    
    return 1;
}

// 100% matching!
CHUNK_HEAD* njCnkCn(CHUNK_HEAD* pCnk)
{
    return (CHUNK_HEAD*)&pCnk->usSize;
}

// 100% matching!
CHUNK_HEAD* njCnkCbBa(CHUNK_HEAD* pCnk) 
{
    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }
    
    return &pCnk[1];
}

// 100% matching!
CHUNK_HEAD* njCnkCbDa(CHUNK_HEAD* pCnk) 
{
    return &pCnk[1];
}

// 100% matching!
CHUNK_HEAD* njCnkCbExp(CHUNK_HEAD* pCnk)
{
    fNaCnkMaterialSpeE = pCnk->ucHeadBits;

    return &pCnk[1];
}

// 100% matching!
CHUNK_HEAD* njCnkCtTid(CHUNK_HEAD* pCnk) 
{
    if (((pCnk->ucHeadBits >> 6) & 0x3)) 
    {
        PC_DEBUG_PRINTF("'Texture Flip' Exist in 'CNK-DATA' !!\n");
    }

    njSetTextureNumSys(pCnk->usSize & 0xFFF);

    if (!(pCnk->usSize & 0x2000)) 
    {
        njTextureFilterMode((pCnk->usSize / 16384) & 0x3);
    }
    
    return &pCnk[1];
}

// 100% matching!
CHUNK_HEAD* njCnkCmD(CHUNK_HEAD* pCnk) 
{
    unsigned char* ucpPtr;
    
    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }

    ucpPtr = (unsigned char*)&pCnk[1];
    
    NaCnkDiffuseMaterial.fB = ucpPtr[0] / 255.0f;
    NaCnkDiffuseMaterial.fG = ucpPtr[1] / 255.0f;
    NaCnkDiffuseMaterial.fR = ucpPtr[2] / 255.0f;
    
    fNaCnkAlphaMaterial = ucpPtr[3] / 255.0f;
    
    return (CHUNK_HEAD*)&ucpPtr[4];
}

// 100% matching!
CHUNK_HEAD* njCnkCmA(CHUNK_HEAD* pCnk)
{
    unsigned char* ucpPtr;
    
    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }
    
    ucpPtr = (unsigned char*)&pCnk[1];
    
    NaCnkAmbientMaterial.fB = ucpPtr[0] / 255.0f;
    NaCnkAmbientMaterial.fG = ucpPtr[1] / 255.0f;
    NaCnkAmbientMaterial.fR = ucpPtr[2] / 255.0f;
    
    NaCnkAmbientEm.fR = NaCnkAmbientFunctionEm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientEm.fG = NaCnkAmbientFunctionEm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientEm.fB = NaCnkAmbientFunctionEm.fB * NaCnkAmbientMaterial.fB;
    
    NaCnkAmbientSm.fR = NaCnkAmbientFunctionSm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientSm.fG = NaCnkAmbientFunctionSm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientSm.fB = NaCnkAmbientFunctionSm.fB * NaCnkAmbientMaterial.fB;
    
    return (CHUNK_HEAD*)&ucpPtr[4];
}

// 100% matching!
CHUNK_HEAD* njCnkCmDa(CHUNK_HEAD* pCnk)
{
    unsigned char* ucpPtr;

    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }
    
    ucpPtr = (unsigned char*)&pCnk[1];
    
    NaCnkDiffuseMaterial.fB = ucpPtr[0] / 255.0f;
    NaCnkDiffuseMaterial.fG = ucpPtr[1] / 255.0f;
    NaCnkDiffuseMaterial.fR = ucpPtr[2] / 255.0f;
    
    fNaCnkAlphaMaterial = ucpPtr[3] / 255.0f;
    
    NaCnkAmbientMaterial.fB = ucpPtr[4] / 255.0f;
    NaCnkAmbientMaterial.fG = ucpPtr[5] / 255.0f;
    NaCnkAmbientMaterial.fR = ucpPtr[6] / 255.0f;
    
    NaCnkAmbientEm.fR = NaCnkAmbientFunctionEm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientEm.fG = NaCnkAmbientFunctionEm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientEm.fB = NaCnkAmbientFunctionEm.fB * NaCnkAmbientMaterial.fB;
    
    NaCnkAmbientSm.fR = NaCnkAmbientFunctionSm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientSm.fG = NaCnkAmbientFunctionSm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientSm.fB = NaCnkAmbientFunctionSm.fB * NaCnkAmbientMaterial.fB;
    
    return (CHUNK_HEAD*)&ucpPtr[8];
}

// 100% matching!
CHUNK_HEAD* njCnkCmS(CHUNK_HEAD* pCnk)
{
    unsigned char* ucpPtr;

    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }
    
    ucpPtr = (unsigned char*)&pCnk[1];
    
    NaCnkSpeculaMaterial.fB = ucpPtr[0] / 255.0f;
    NaCnkSpeculaMaterial.fG = ucpPtr[1] / 255.0f;
    NaCnkSpeculaMaterial.fR = ucpPtr[2] / 255.0f;
    
    fNaCnkMaterialSpeE = ucpPtr[3];
    
    return (CHUNK_HEAD*)&ucpPtr[4];
}

// 100% matching!
CHUNK_HEAD* njCnkCmDs(CHUNK_HEAD* pCnk)
{
    unsigned char* ucpPtr;

    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }
    
    ucpPtr = (unsigned char*)&pCnk[1];
    
    NaCnkDiffuseMaterial.fB = ucpPtr[0] / 255.0f;
    NaCnkDiffuseMaterial.fG = ucpPtr[1] / 255.0f;
    NaCnkDiffuseMaterial.fR = ucpPtr[2] / 255.0f;
    
    fNaCnkAlphaMaterial = ucpPtr[3] / 255.0f;
    
    NaCnkSpeculaMaterial.fB = ucpPtr[4] / 255.0f;
    NaCnkSpeculaMaterial.fG = ucpPtr[5] / 255.0f;
    NaCnkSpeculaMaterial.fR = ucpPtr[6] / 255.0f;
    
    fNaCnkMaterialSpeE = ucpPtr[7];
    
    return (CHUNK_HEAD*)&ucpPtr[8];
}

// 100% matching!
CHUNK_HEAD* njCnkCmAs(CHUNK_HEAD* pCnk)
{
    unsigned char* ucpPtr;

    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }
    
    ucpPtr = (unsigned char*)&pCnk[1];
    
    NaCnkAmbientMaterial.fB = ucpPtr[0] / 255.0f;
    NaCnkAmbientMaterial.fG = ucpPtr[1] / 255.0f;
    NaCnkAmbientMaterial.fR = ucpPtr[2] / 255.0f;
    
    NaCnkAmbientEm.fR = NaCnkAmbientFunctionEm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientEm.fG = NaCnkAmbientFunctionEm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientEm.fB = NaCnkAmbientFunctionEm.fB * NaCnkAmbientMaterial.fB;
    
    NaCnkAmbientSm.fR = NaCnkAmbientFunctionSm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientSm.fG = NaCnkAmbientFunctionSm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientSm.fB = NaCnkAmbientFunctionSm.fB * NaCnkAmbientMaterial.fB;
    
    NaCnkSpeculaMaterial.fB = ucpPtr[4] / 255.0f;
    NaCnkSpeculaMaterial.fG = ucpPtr[5] / 255.0f;
    NaCnkSpeculaMaterial.fR = ucpPtr[6] / 255.0f;
    
    fNaCnkMaterialSpeE = ucpPtr[7];
    
    return (CHUNK_HEAD*)&ucpPtr[8];
}

// 100% matching!
CHUNK_HEAD* njCnkCmDas(CHUNK_HEAD* pCnk)
{
    unsigned char* ucpPtr;

    if (!(Ps2_njControl3D_flag & 0x8000)) 
    {
        njColorBlendingModeSys((int)lNaCnkSrcAlphaMode[(pCnk->ucHeadBits >> 3) & 0x7], lNaCnkDstAlphaMode[pCnk->ucHeadBits & 0x7]);
    }
    
    ucpPtr = (unsigned char*)&pCnk[1];
    
    NaCnkDiffuseMaterial.fB = ucpPtr[0] / 255.0f;
    NaCnkDiffuseMaterial.fG = ucpPtr[1] / 255.0f;
    NaCnkDiffuseMaterial.fR = ucpPtr[2] / 255.0f;
    
    fNaCnkAlphaMaterial = ucpPtr[3] / 255.0f;
    
    NaCnkAmbientMaterial.fB = ucpPtr[4] / 255.0f;
    NaCnkAmbientMaterial.fG = ucpPtr[5] / 255.0f;
    NaCnkAmbientMaterial.fR = ucpPtr[6] / 255.0f;

    NaCnkAmbientEm.fR = NaCnkAmbientFunctionEm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientEm.fG = NaCnkAmbientFunctionEm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientEm.fB = NaCnkAmbientFunctionEm.fB * NaCnkAmbientMaterial.fB;
    
    NaCnkAmbientSm.fR = NaCnkAmbientFunctionSm.fR * NaCnkAmbientMaterial.fR;
    NaCnkAmbientSm.fG = NaCnkAmbientFunctionSm.fG * NaCnkAmbientMaterial.fG;
    NaCnkAmbientSm.fB = NaCnkAmbientFunctionSm.fB * NaCnkAmbientMaterial.fB;
    
    NaCnkSpeculaMaterial.fB = ucpPtr[8] / 255.0f;
    NaCnkSpeculaMaterial.fG = ucpPtr[9] / 255.0f;
    NaCnkSpeculaMaterial.fR = ucpPtr[10] / 255.0f;
    
    fNaCnkMaterialSpeE = ucpPtr[11];
    
    return (CHUNK_HEAD*)&ucpPtr[12];
}

// 100% matching!
CHUNK_HEAD* njCnkCoP4(CHUNK_HEAD* pCnk)
{
    return (CHUNK_HEAD*)((char*)&pCnk[1] + (pCnk->usSize * 2));
}

// 100% matching!
CHUNK_HEAD* njCnkCoSt(CHUNK_HEAD* pCnk)
{
    return (CHUNK_HEAD*)((char*)&pCnk[1] + (pCnk->usSize * 2));
}

/* SSE2 fast path for the common CNK vertex-list case where all active lights
 * are directional. The old scalar implementation remains the reference path
 * for point lights and for small tails. */
static int pcCnkCvVnDirectionalOnly(const CNK_LIGHT* lights, int lightCount)
{
    int i;
    for (i = 0; i < lightCount; i++)
    {
        if (lights[i].ulState != 0 && lights[i].ulMode != 0)
        {
            return 0;
        }
    }
    return 1;
}

static unsigned int pcCnkCvVnDirectionalBatch(
    const float* src, VU1_STRIP_BUF* dst, unsigned int count,
    const float* matrix, float dist, float aspectW, float aspectH,
    const CNK_LIGHT* lights, int lightCount)
{
    const unsigned int processed = count & ~3u;
    const __m128 r00 = _mm_set1_ps(matrix[0]);
    const __m128 r01 = _mm_set1_ps(matrix[1]);
    const __m128 r02 = _mm_set1_ps(matrix[2]);
    const __m128 r10 = _mm_set1_ps(matrix[4]);
    const __m128 r11 = _mm_set1_ps(matrix[5]);
    const __m128 r12 = _mm_set1_ps(matrix[6]);
    const __m128 r20 = _mm_set1_ps(matrix[8]);
    const __m128 r21 = _mm_set1_ps(matrix[9]);
    const __m128 r22 = _mm_set1_ps(matrix[10]);
    const __m128 trx = _mm_set1_ps(matrix[12]);
    const __m128 try_ = _mm_set1_ps(matrix[13]);
    const __m128 trz = _mm_set1_ps(matrix[14]);
    const __m128 vdist = _mm_set1_ps(dist);
    const __m128 vaspW = _mm_set1_ps(aspectW);
    const __m128 vaspH = _mm_set1_ps(aspectH);
    const __m128 zero = _mm_setzero_ps();
    const __m128 one = _mm_set1_ps(1.0f);
    unsigned int base;

    for (base = 0; base < processed; base += 4, src += 24, dst += 4)
    {
        /* Input is interleaved as position.xyz, normal.xyz per vertex.
         * Gather four vertices into SoA lanes for SSE2 arithmetic. */
        const __m128 x = _mm_set_ps(src[18], src[12], src[6], src[0]);
        const __m128 y = _mm_set_ps(src[19], src[13], src[7], src[1]);
        const __m128 z = _mm_set_ps(src[20], src[14], src[8], src[2]);
        const __m128 nx = _mm_set_ps(src[21], src[15], src[9], src[3]);
        const __m128 ny = _mm_set_ps(src[22], src[16], src[10], src[4]);
        const __m128 nz = _mm_set_ps(src[23], src[17], src[11], src[5]);

        /* Preserve the scalar expression's left-to-right arithmetic order. */
        const __m128 vsx = _mm_add_ps(_mm_add_ps(_mm_add_ps(trx, _mm_mul_ps(r00, x)), _mm_mul_ps(r10, y)), _mm_mul_ps(r20, z));
        const __m128 vsy = _mm_add_ps(_mm_add_ps(_mm_add_ps(try_, _mm_mul_ps(r01, x)), _mm_mul_ps(r11, y)), _mm_mul_ps(r21, z));
        const __m128 vsz = _mm_add_ps(_mm_add_ps(_mm_add_ps(trz, _mm_mul_ps(r02, x)), _mm_mul_ps(r12, y)), _mm_mul_ps(r22, z));
        const __m128 normalX = _mm_add_ps(_mm_add_ps(_mm_mul_ps(r00, nx), _mm_mul_ps(r10, ny)), _mm_mul_ps(r20, nz));
        const __m128 normalY = _mm_add_ps(_mm_add_ps(_mm_mul_ps(r01, nx), _mm_mul_ps(r11, ny)), _mm_mul_ps(r21, nz));
        const __m128 normalZ = _mm_add_ps(_mm_add_ps(_mm_mul_ps(r02, nx), _mm_mul_ps(r12, ny)), _mm_mul_ps(r22, nz));
        const __m128 iz = _mm_div_ps(one, vsz);
        const __m128 projection = _mm_mul_ps(vdist, iz);
        const __m128 sx = _mm_mul_ps(vaspW, _mm_mul_ps(vsx, projection));
        const __m128 sy = _mm_mul_ps(vaspH, _mm_mul_ps(vsy, projection));
        __m128 red = zero, green = zero, blue = zero;
        float outX[4], outY[4], outZ[4], outIZ[4], outSX[4], outSY[4], outNZ[4];
        float outR[4], outG[4], outB[4];
        int light;

        for (light = 0; light < lightCount; light++)
        {
            const CNK_LIGHT* lp = &lights[light];
            __m128 dot, lit, mask;
            if (lp->ulState == 0)
            {
                continue;
            }

            dot = _mm_add_ps(
                _mm_add_ps(_mm_mul_ps(normalX, _mm_set1_ps(lp->fCx)),
                           _mm_mul_ps(normalY, _mm_set1_ps(lp->fCy))),
                _mm_mul_ps(normalZ, _mm_set1_ps(lp->fCz)));
            mask = _mm_cmpgt_ps(dot, zero);
            lit = _mm_and_ps(_mm_mul_ps(dot, _mm_set1_ps(lp->fI)), mask);
            red = _mm_add_ps(red, _mm_and_ps(_mm_mul_ps(lit, _mm_set1_ps(lp->fR)), mask));
            green = _mm_add_ps(green, _mm_and_ps(_mm_mul_ps(lit, _mm_set1_ps(lp->fG)), mask));
            blue = _mm_add_ps(blue, _mm_and_ps(_mm_mul_ps(lit, _mm_set1_ps(lp->fB)), mask));
        }

        _mm_storeu_ps(outX, vsx);
        _mm_storeu_ps(outY, vsy);
        _mm_storeu_ps(outZ, vsz);
        _mm_storeu_ps(outIZ, iz);
        _mm_storeu_ps(outSX, sx);
        _mm_storeu_ps(outSY, sy);
        _mm_storeu_ps(outNZ, normalZ);
        _mm_storeu_ps(outR, red);
        _mm_storeu_ps(outG, green);
        _mm_storeu_ps(outB, blue);

        for (light = 0; light < 4; light++)
        {
            dst[light].fVx = outX[light];
            dst[light].fVy = outY[light];
            dst[light].fVz = outZ[light];
            dst[light].fFog = njCalcFogPower(outZ[light]);
            dst[light].fSx = outSX[light];
            dst[light].fSy = outSY[light];
            dst[light].fIz = outIZ[light];
            dst[light].fNz = outNZ[light];
            dst[light].fIr = outR[light];
            dst[light].fIg = outG[light];
            dst[light].fIb = outB[light];
        }
    }

    return processed;
}

// 100% matching! 
CHUNK_HEAD* njCnkCvVn(CHUNK_HEAD* pCnk)
{
    // these variables are arranged in an order different from the debugging symbols
    VU1_STRIP_BUF* pBuffer;
    float* fpCnk;         
    unsigned int ulIndex;  
    CNK_LIGHT* pLightPtr;  
    const CNK_LIGHT* pLightTop;
    int lLightMax;
    int lLightCnt;
    unsigned int pcProcessed;
    float fI;             
    float fR;              
    float fG;             
    float fB;             
    float fVSZ;         
    float fVSX;            
    float fVSY;          
    float fL;               
    float fX;             
    float fY;              
    float fZ;              
    float fNSX;           
    float fNSY;            
    float fNSZ;            
    float fR00;            
    float fR01;          
    float fR02;          
    float fR10;            
    float fR11;             
    float fR12;            
    float fR20;           
    float fR21;            
    float fR22;             
    float fTRX;             
    float fTRY;             
    float fTRZ;             
    float f3;            // not from the debugging symbols
    float f25;           // not from the debugging symbols
    float f26, f27, f28; // not from the debugging symbols
    float f29, f30, f31; // not from the debugging symbols

    pBuffer = &pNaCnkVerBufTop[*(unsigned short*)&pCnk[1]];
    
    fpCnk = &((float*)&pCnk[1])[1];
    
    fR00 = pNaMatMatrixStuckPtr[0][0];
    fR01 = pNaMatMatrixStuckPtr[0][1];
    fR02 = pNaMatMatrixStuckPtr[0][2];
    
    fR10 = pNaMatMatrixStuckPtr[0][4];
    fR11 = pNaMatMatrixStuckPtr[0][5];
    fR12 = pNaMatMatrixStuckPtr[0][6];
    
    fR20 = pNaMatMatrixStuckPtr[0][8];
    fR21 = pNaMatMatrixStuckPtr[0][9];
    fR22 = pNaMatMatrixStuckPtr[0][10];
    
    fTRX = pNaMatMatrixStuckPtr[0][12];
    fTRY = pNaMatMatrixStuckPtr[0][13];
    fTRZ = pNaMatMatrixStuckPtr[0][14];
    
    pLightTop = pNaCnkCrntLighting->pLightTop;
    lLightMax = pNaCnkCrntLighting->lLightMax;
    ulIndex = ((unsigned short*)&pCnk[1])[1];
    if (pcCnkGeometryOpt())
    {
        unsigned int i;
        static int logged_opt_cv_vn;
        if (!logged_opt_cv_vn) { logged_opt_cv_vn = 1; pcCnkTrace("CNK_GEOMETRY vertex_route=CvVn status=active frame=%lu", (unsigned long)pcRendererFrameNumber()); }
        if (!pcCnkOptEnsureNormals(iNaCnkVerBufMax))
        {
            pcCnkTrace("CNK_GEOMETRY vertex_route=CvVn status=allocation-failed count=%u", ulIndex);
            return (CHUNK_HEAD*)(fpCnk + (size_t)ulIndex * 6u);
        }
        for (i = 0; i < ulIndex; i++)
        {
            const unsigned int vi = (unsigned int)(pBuffer - pNaCnkVerBufTop) + i;
            const float x = fpCnk[6u * i], y = fpCnk[6u * i + 1u], z = fpCnk[6u * i + 2u];
            const float nx = fpCnk[6u * i + 3u], ny = fpCnk[6u * i + 4u], nz = fpCnk[6u * i + 5u];
            PcNativeVertex* out = &pcCnkOptVertices[vi];
            float lr = 0.0f, lg = 0.0f, lb = 0.0f;
            int light;
            out->x = fTRX + fR00 * x + fR10 * y + fR20 * z;
            out->y = fTRY + fR01 * x + fR11 * y + fR21 * z;
            out->z = fTRZ + fR02 * x + fR12 * y + fR22 * z;
            out->nx = fR00 * nx + fR10 * ny + fR20 * nz;
            out->ny = fR01 * nx + fR11 * ny + fR21 * nz;
            out->nz = fR02 * nx + fR12 * ny + fR22 * nz;
            out->q = 1.0f / out->z;
            out->fog = njCalcFogPower(out->z) / 255.0f;
            out->u = out->v = 0.0f;
            out->a = 1.0f;
            for (light = 0; light < lLightMax; light++)
            {
                const CNK_LIGHT* lp = &pLightTop[light];
                float dot;
                if (lp->ulState == 0) continue;
                if (lp->ulMode == 0)
                {
                    dot = out->nx * lp->fCx + out->ny * lp->fCy + out->nz * lp->fCz;
                    if (dot > 0.0f) dot *= lp->fI; else continue;
                }
                else
                {
                    float dx = lp->fCx - out->x, dy = lp->fCy - out->y, dz = lp->fCz - out->z;
                    float rr = dx * dx + dy * dy + dz * dz;
                    float inv;
                    if (rr >= lp->fFarRR) continue;
                    inv = njInvertSqrt(rr);
                    dot = (out->nx * dx + out->ny * dy + out->nz * dz) * inv;
                    if (dot <= 0.0f) continue;
                    if (lp->fNearRR < rr) dot *= lp->fNearRR / rr;
                    dot *= lp->fI;
                }
                lr += dot * lp->fR; lg += dot * lp->fG; lb += dot * lp->fB;
            }
            out->r = lr; out->g = lg; out->b = lb;
            pcCnkOptNormals[vi][0] = out->nx;
            pcCnkOptNormals[vi][1] = out->ny;
            pcCnkOptNormals[vi][2] = out->nz;
            pcCnkOptNormalValid[vi] = 1;
        }
        return (CHUNK_HEAD*)(fpCnk + (size_t)ulIndex * 6u);
    }
    if (ulIndex >= 8 && pcCnkCvVnDirectionalOnly(pLightTop, lLightMax))
    {
        pcProcessed = pcCnkCvVnDirectionalBatch(fpCnk, pBuffer, ulIndex,
                                                pNaMatMatrixStuckPtr[0], _nj_screen_.dist,
                                                fNaViwAspectW, fNaViwAspectH,
                                                pLightTop, lLightMax);
        fpCnk += pcProcessed * 6;
        pBuffer += pcProcessed;
        ulIndex -= pcProcessed;
    }

    for (; ulIndex != 0; ulIndex--, pBuffer++)
    {
        fX = *fpCnk++;
        fY = *fpCnk++;
        fZ = *fpCnk++;
        
        fVSX = fTRX + (fR00 * fX) + (fR10 * fY) + (fR20 * fZ);
        fVSY = fTRY + (fR01 * fX) + (fR11 * fY) + (fR21 * fZ);
        fVSZ = fTRZ + (fR02 * fX) + (fR12 * fY) + (fR22 * fZ);

        pBuffer->fVx = fVSX;
        pBuffer->fVy = fVSY;
        pBuffer->fVz = fVSZ;

        pBuffer->fFog = njCalcFogPower(fVSZ);

        fI = 1.0f / fVSZ;
        
        f3 = _nj_screen_.dist * fI;
        
        pBuffer->fSx = fNaViwAspectW * (fVSX * f3);
        pBuffer->fSy = fNaViwAspectH * (fVSY * f3);
        pBuffer->fIz = fI;

        fB = 0;
        fG = 0;
        fR = 0;

        fNSX = *fpCnk++;
        fNSY = *fpCnk++;
        fNSZ = *fpCnk++;

        f26 = (fR00 * fNSX) + (fR10 * fNSY) + (fR20 * fNSZ); 
        f27 = (fR01 * fNSX) + (fR11 * fNSY) + (fR21 * fNSZ);
        f28 = (fR02 * fNSX) + (fR12 * fNSY) + (fR22 * fNSZ);

        pBuffer->fNz = f28;
        pLightPtr = (CNK_LIGHT*)pLightTop;
        
        for (lLightCnt = lLightMax; lLightCnt != 0; lLightCnt--, pLightPtr++) 
        {
            if (pLightPtr->ulState != 0)
            {
                if (pLightPtr->ulMode == 0) 
                {
                    f3 = (f26 * pLightPtr->fCx) + (f27 * pLightPtr->fCy) + (f28 * pLightPtr->fCz);
                    
                    if (f3 > 0) 
                    {
                        f3 *= pLightPtr->fI;
                        goto label;
                    }
                }
                else 
                {
                    f29 = pLightPtr->fCx - fVSX;
                    f30 = pLightPtr->fCy - fVSY;
                    f31 = pLightPtr->fCz - fVSZ;
                    
                    f25 = (f29 * f29) + (f30 * f30) + (f31 * f31);
                    
                    if (pLightPtr->fFarRR > f25) 
                    {
                        fL = njInvertSqrt(f25);
                        
                        f29 *= fL;
                        f30 *= fL;
                        f31 *= fL; 
                        
                        f3 = (f26 * f29) + (f27 * f30) + (f28 * f31);
                        
                        if (f3 > 0) 
                        {
                            if (pLightPtr->fNearRR < f25) 
                            {
                                f3 *= pLightPtr->fNearRR / f25;
                            }

                            label:
                            fR += f3 * pLightPtr->fR;
                            fG += f3 * pLightPtr->fG;
                            fB += f3 * pLightPtr->fB;
                        }
                    }
                }
            }
        }
        
        pBuffer->fIr = fR;
        pBuffer->fIg = fG;
        pBuffer->fIb = fB;
    } 
    
    return (CHUNK_HEAD*)fpCnk;
}

// 98.11% matching
CHUNK_HEAD* njCnkCvVnPs2(CHUNK_HEAD* pCnk)
{
    if (pcCnkGeometryOpt())
    {
        static int logged;
        if (!logged) { logged = 1; pcCnkTrace("CNK_GEOMETRY vertex_route=CvVnPs2 status=active frame=%lu", (unsigned long)pcRendererFrameNumber()); }
    }
    VU1_STRIP_BUF* pBuffer;
    unsigned int ulIndex;
    float* fpCnk;
    float v[11][4];
    CNK_LIGHT* lp;
    unsigned int tmp;
    PcCalcPointCtx ctx;
    uint32_t clip = 0;
    int n, i;
    static unsigned int mask[5] = { 0, 0x88, 0xCC, 0xEE, 0xFF };

    lp = pNaCnkCrntLighting->pLightTop;
    
    v[0][0] = lp->fCx;
    v[0][1] = lp[1].fCx;
    v[0][2] = lp[2].fCx;
    v[0][3] = lp[3].fCx;
    
    v[1][0] = lp->fCy;
    v[1][1] = lp[1].fCy;
    v[1][2] = lp[2].fCy;
    v[1][3] = lp[3].fCy;
    
    v[2][0] = lp->fCz;
    v[2][1] = lp[1].fCz;
    v[2][2] = lp[2].fCz;
    v[2][3] = lp[3].fCz;

    tmp = lp[3].ulMode | ((lp[2].ulMode * 2) | ((lp[1].ulMode * 4) | ((lp->ulMode * 8) | ((lp[3].ulState * 16) | ((lp[2].ulState * 32) | ((lp->ulState * 128) | (lp[1].ulState * 64)))))));
    
    tmp &= mask[pNaCnkCrntLighting->lLightMax];
    
    *(int*)&v[3][0] = tmp;
    
    v[4][0] = lp->fNearRR;
    v[4][1] = lp[1].fNearRR;
    v[4][2] = lp[2].fNearRR;
    v[4][3] = lp[3].fNearRR;
    
    v[5][0] = lp->fFarRR;
    v[5][1] = lp[1].fFarRR;
    v[5][2] = lp[2].fFarRR;
    v[5][3] = lp[3].fFarRR;
    
    v[6][0] = lp->fI;
    v[6][1] = lp[1].fI;
    v[6][2] = lp[2].fI;
    v[6][3] = lp[3].fI;
    
    v[7][0] = lp->fR;
    v[7][1] = lp->fG;
    v[7][2] = lp->fB;
    v[7][3] = lp->fI;
    
    v[8][0] = lp[1].fR;
    v[8][1] = lp[1].fG;
    v[8][2] = lp[1].fB;
    v[8][3] = lp[1].fI;
    
    v[9][0] = lp[2].fR;
    v[9][1] = lp[2].fG;
    v[9][2] = lp[2].fB;
    v[9][3] = lp[2].fI;
    
    v[10][0] = lp[3].fR;
    v[10][1] = lp[3].fG;
    v[10][2] = lp[3].fB;
    v[10][3] = lp[3].fI;

    pCnk++;

    ulIndex = pCnk->usSize;
    fpCnk = (float*)&pCnk[1];
    fpCnk += 14;
    pBuffer = &pNaCnkVerBufTop[*(unsigned short*)&pCnk[0]];

    if (pcCnkGeometryOpt())
    {
        const unsigned int first = (unsigned int)(pBuffer - pNaCnkVerBufTop);
        const float* m = pNaMatMatrixStuckPtr[0];
        const float* clip_matrix = pcViewClipMatrix();
        unsigned int clip_and = 0x3F;
        unsigned int i;
        if (!pcCnkOptEnsureNormals(iNaCnkVerBufMax) || first + ulIndex > (unsigned int)iNaCnkVerBufMax)
        {
            pcCnkTrace("CNK_GEOMETRY vertex_route=CvVnPs2 status=invalid-range start=%u count=%u capacity=%d", first, ulIndex, iNaCnkVerBufMax);
            return (CHUNK_HEAD*)(fpCnk + (size_t)8 * ulIndex);
        }
        for (i = 0; i < ulIndex; ++i)
        {
            const float* src = fpCnk + (size_t)8 * i;
            const float x = src[0], y = src[1], z = src[2];
            const float nx = src[4], ny = src[5], nz = src[6];
            const unsigned int vi = first + i;
            PcNativeVertex* out = &pcCnkOptVertices[vi];
            int light;
            float lr = 0.0f, lg = 0.0f, lb = 0.0f;
            out->x = m[12] + m[0] * x + m[4] * y + m[8] * z;
            out->y = m[13] + m[1] * x + m[5] * y + m[9] * z;
            out->z = m[14] + m[2] * x + m[6] * y + m[10] * z;
            clip_and &= pcCnkOptClipFlags(clip_matrix, out->x, out->y, out->z);
            out->nx = m[0] * nx + m[4] * ny + m[8] * nz;
            out->ny = m[1] * nx + m[5] * ny + m[9] * nz;
            out->nz = m[2] * nx + m[6] * ny + m[10] * nz;
            out->q = out->z != 0.0f ? 1.0f / out->z : 0.0f;
            out->fog = njCalcFogPower(out->z) / 255.0f;
            out->u = out->v = 0.0f;
            out->a = 1.0f;
            for (light = 0; light < pNaCnkCrntLighting->lLightMax; ++light)
            {
                const CNK_LIGHT* lp = &pNaCnkCrntLighting->pLightTop[light];
                float dot;
                if (!lp->ulState) continue;
                if (!lp->ulMode)
                    dot = out->nx * lp->fCx + out->ny * lp->fCy + out->nz * lp->fCz;
                else
                {
                    const float dx = lp->fCx - out->x, dy = lp->fCy - out->y, dz = lp->fCz - out->z;
                    const float rr = dx * dx + dy * dy + dz * dz;
                    if (rr >= lp->fFarRR) continue;
                    dot = (out->nx * dx + out->ny * dy + out->nz * dz) * njInvertSqrt(rr);
                    if (dot > 0.0f && lp->fNearRR < rr) dot *= lp->fNearRR / rr;
                }
                if (dot <= 0.0f) continue;
                dot *= lp->fI;
                lr += dot * lp->fR; lg += dot * lp->fG; lb += dot * lp->fB;
            }
            out->r = lr; out->g = lg; out->b = lb;
            pcCnkOptNormals[vi][0] = out->nx; pcCnkOptNormals[vi][1] = out->ny; pcCnkOptNormals[vi][2] = out->nz;
            pcCnkOptNormalValid[vi] = 1;
        }
        if (ulIndex >= 2) Vu0ClipFlag = clip_and;
        {
            static int logged;
            if (!logged) { logged = 1; pcCnkTrace("CNK_GEOMETRY vertex_route=CvVnPs2 status=active frame=%lu count=%u clip_and=0x%02x", (unsigned long)pcRendererFrameNumber(), ulIndex, clip_and); }
        }
        return (CHUNK_HEAD*)(fpCnk + (size_t)8 * ulIndex);
    }

    njSetMatrixCN(pNaMatMatrixStuckPtr);

    n = (int)ulIndex;
    if (n != 0)
    {
        ctx.cn = pcCN;
        ctx.view = pcViewClipMatrix();
        ctx.aspect[0] = fVu1AspectW;
        ctx.aspect[1] = fVu1AspectH;
        ctx.projection = fVu1Projection;
        ctx.light = (const float (*)[4])v;
        pcCalcPoint(&ctx, fpCnk, pBuffer, n, &clip);
        for (i = 0; i < n; i++)
        {
            pBuffer[i].fFog = njCalcFogPowerEx(pBuffer[i].fFog);
        }
        if (n >= 2)
        {
            Vu0ClipFlag = clip;   /* con un solo vertice conserva el valor anterior, igual que el micro */
        }
    }

    return (CHUNK_HEAD*)(fpCnk + 8 * n);
}

// 100% matching! 
CHUNK_HEAD* njCnkCvVMod(CHUNK_HEAD* pCnk)
{
    VU1_STRIP_BUF* pBuffer;
    unsigned int ulIndex;
    float* fpCnk;
    float fI;
    float fVSZ, fVSX, fVSY;
    float fX, fY, fZ;
    float fR00, fR01, fR02;
    float fR10, fR11, fR12;
    float fR20, fR21, fR22;
    float fTRX, fTRY, fTRZ;
    float temp; // not from the debugging symbols

    pBuffer = &pNaCnkVerBufTop[((unsigned short*)&pCnk[1])[0]];
    
    ulIndex = ((unsigned short*)&pCnk[1])[1];
    
    fpCnk = &((float*)&pCnk[1])[1];

    if (pcCnkGeometryOpt())
    {
        const unsigned int first = (unsigned int)(pBuffer - pNaCnkVerBufTop);
        const float* m = pNaMatMatrixStuckPtr[0];
        unsigned int i;
        if (!pcCnkOptEnsureNormals(iNaCnkVerBufMax) || first + ulIndex > (unsigned int)iNaCnkVerBufMax)
            return (CHUNK_HEAD*)fpCnk;
        Ps2_shadow_z = 0;
        for (i = 0; i < ulIndex; ++i)
        {
            const float x = fpCnk[3u * i], y = fpCnk[3u * i + 1u], z = fpCnk[3u * i + 2u];
            const unsigned int vi = first + i;
            PcNativeVertex* out = &pcCnkOptVertices[vi];
            out->x = m[12] + m[0] * x + m[4] * y + m[8] * z;
            out->y = m[13] + m[1] * x + m[5] * y + m[9] * z;
            out->z = m[14] + m[2] * x + m[6] * y + m[10] * z;
            out->q = out->z != 0.0f ? 1.0f / out->z : 0.0f;
            out->fog = njCalcFogPower(out->z) / 255.0f;
            if (out->z < 1.0f) Ps2_shadow_z = 1;
            if (!pcCnkOptNormalValid[vi])
            {
                out->nx = out->ny = out->nz = 0.0f;
                out->r = out->g = out->b = 0.0f;
                out->u = out->v = 0.0f;
                out->a = 1.0f;
                pcCnkOptNormalValid[vi] = 1;
            }
        }
        {
            static int logged;
            if (!logged) { logged = 1; pcCnkTrace("CNK_GEOMETRY vertex_route=CvVMod status=active frame=%lu", (unsigned long)pcRendererFrameNumber()); }
        }
        return (CHUNK_HEAD*)(fpCnk + (size_t)3 * ulIndex);
    }

    fR00 = pNaMatMatrixStuckPtr[0][0];
    fR01 = pNaMatMatrixStuckPtr[0][1];
    fR02 = pNaMatMatrixStuckPtr[0][2];
    
    fR10 = pNaMatMatrixStuckPtr[0][4];
    fR11 = pNaMatMatrixStuckPtr[0][5];
    fR12 = pNaMatMatrixStuckPtr[0][6];
    
    fR20 = pNaMatMatrixStuckPtr[0][8];
    fR21 = pNaMatMatrixStuckPtr[0][9];
    fR22 = pNaMatMatrixStuckPtr[0][10];
    
    fTRX = pNaMatMatrixStuckPtr[0][12];
    fTRY = pNaMatMatrixStuckPtr[0][13];
    fTRZ = pNaMatMatrixStuckPtr[0][14];
    
    Ps2_shadow_z = 0;
    
    for ( ; ulIndex != 0; ulIndex--)
    {
        fX = fpCnk[0];
        fY = fpCnk[1];
        fZ = fpCnk[2];

        fVSX = ((fTRX + (fR00 * fX)) + (fR10 * fY)) + (fR20 * fZ);
        fVSY = ((fTRY + (fR01 * fX)) + (fR11 * fY)) + (fR21 * fZ);
        fVSZ = ((fTRZ + (fR02 * fX)) + (fR12 * fY)) + (fR22 * fZ);

        fpCnk += 3;

        pBuffer->fVx = fVSX;
        pBuffer->fVy = fVSY;
        pBuffer->fVz = fVSZ;
        
        if (fVSZ < 1.0f)
        {
            Ps2_shadow_z = 1;
        }
        
        pBuffer->fFog = njCalcFogPower(fVSZ);
        
        fI = 1.0f / fVSZ;
        
        temp = _nj_screen_.dist * fI;
        
        pBuffer->fSx = fNaViwAspectW * (fVSX * temp);
        pBuffer->fSy = fNaViwAspectH * (fVSY * temp);
        pBuffer->fIz = fI;
        
        pBuffer++;
    } 
    
    return (CHUNK_HEAD*)fpCnk;
}

// 100% matching! 
CHUNK_HEAD* njCnkCoP3(CHUNK_HEAD* pCnk)
{
    unsigned short* uspCnk;
    VU1_STRIP_BUF* pV0;    
    VU1_STRIP_BUF* pV1;     
    VU1_STRIP_BUF* pV2 = NULL; /* stays NULL when the chunk has no polygons */
    CNK_PRIM_BUF* pP;       
    unsigned short usNext;  
    unsigned short usPoly;  
    float fNormal;          
    float fProjectedNormal;
    PcNativeVertex opt_vertices[3];
    void *dp; // not from the debugging symbols

    uspCnk = (unsigned short*)&pCnk[1];
    
    usNext = (*uspCnk >> 14) & 0x3;
    usPoly = *uspCnk & 0x3FFF;

    uspCnk++;

    if (usPoly != 0) 
    {
        do 
        {
            pP = (CNK_PRIM_BUF*)NaCnkStrBufTop;

            pV0 = &pNaCnkVerBufTop[*uspCnk++];
            
            pP->fQ = pV0->fIz;
            
            pP->fR = 32.0f;
            pP->fG = 32.0f;
            pP->fB = 32.0f;
            pP->fA = 128.0f;
            
            pP->fX = fNaViwOffsetX + pV0->fSx;
            pP->fY = fNaViwOffsetY + pV0->fSy;
            pP->fZ = pV0->fVz;
            
            pP->fF = pV0->fFog;

            if (pP->fX < Ps2_shadow_vec[0]) 
            {
                Ps2_shadow_vec[0] = pP->fX;
            }

            if (pP->fY < Ps2_shadow_vec[1]) 
            {
                Ps2_shadow_vec[1] = pP->fY;
            }

            if (pP->fX > Ps2_shadow_vec[2])
            {
                Ps2_shadow_vec[2] = pP->fX;
            }

            if (pP->fY > Ps2_shadow_vec[3])
            {
                Ps2_shadow_vec[3] = pP->fY;
            }

            pV1 = &pNaCnkVerBufTop[*uspCnk++];

            pP++;
            
            pP->fQ = pV1->fIz;
            
            pP->fR = 32.0f;
            pP->fG = 32.0f;
            pP->fB = 32.0f;
            pP->fA = 128.0f;
            
            pP->fX = fNaViwOffsetX + pV1->fSx;
            pP->fY = fNaViwOffsetY + pV1->fSy;
            pP->fZ = pV1->fVz;
            
            pP->fF = pV1->fFog;

            if (pP->fX < Ps2_shadow_vec[0])
            {
                Ps2_shadow_vec[0] = pP->fX;
            }

            if (pP->fY < Ps2_shadow_vec[1]) 
            {
                Ps2_shadow_vec[1] = pP->fY;
            }

            if (pP->fX > Ps2_shadow_vec[2]) 
            {
                Ps2_shadow_vec[2] = pP->fX;
            }

            if (pP->fY > Ps2_shadow_vec[3])
            {
                Ps2_shadow_vec[3] = pP->fY;
            }

            pV2 = &pNaCnkVerBufTop[*uspCnk++];
            
            pP++;
            
            pP->fQ = pV2->fIz;
            
            pP->fR = 32.0f;
            pP->fG = 32.0f;
            pP->fB = 32.0f;
            pP->fA = 128.0f;
            
            pP->fX = fNaViwOffsetX + pV2->fSx;
            pP->fY = fNaViwOffsetY + pV2->fSy;
            pP->fZ = pV2->fVz;
            
            pP->fF = pV2->fFog;

            if (pP->fX < Ps2_shadow_vec[0])
            {
                Ps2_shadow_vec[0] = pP->fX;
            }

            if (pP->fY < Ps2_shadow_vec[1])
            {
                Ps2_shadow_vec[1] = pP->fY;
            }

            if (pP->fX > Ps2_shadow_vec[2])
            {
                Ps2_shadow_vec[2] = pP->fX;
            }

            if (pP->fY > Ps2_shadow_vec[3])
            {
                Ps2_shadow_vec[3] = pP->fY;
            }
            
            fProjectedNormal = ((pV1->fSx - pV2->fSx) * (pV0->fSy - pV2->fSy)) -
                               ((pV0->fSx - pV2->fSx) * (pV1->fSy - pV2->fSy));
            if (pcCnkGeometryOpt())
            {
                const unsigned int i0 = (unsigned int)(pV0 - pNaCnkVerBufTop);
                const unsigned int i1 = (unsigned int)(pV1 - pNaCnkVerBufTop);
                const unsigned int i2 = (unsigned int)(pV2 - pNaCnkVerBufTop);
                if (i0 < (unsigned int)pcCnkOptNormalCapacity && i1 < (unsigned int)pcCnkOptNormalCapacity &&
                    i2 < (unsigned int)pcCnkOptNormalCapacity && pcCnkOptNormalValid[i0] &&
                    pcCnkOptNormalValid[i1] && pcCnkOptNormalValid[i2])
                    fNormal = pcCnkFaceOrientation(pcCnkOptVertices[i0].x, pcCnkOptVertices[i0].y, pcCnkOptVertices[i0].z,
                                                   pcCnkOptVertices[i1].x, pcCnkOptVertices[i1].y, pcCnkOptVertices[i1].z,
                                                   pcCnkOptVertices[i2].x, pcCnkOptVertices[i2].y, pcCnkOptVertices[i2].z);
                else
                    fNormal = 0.0f;
            }
            else fNormal = fProjectedNormal;

            if (lCnkModClipFace != 0)
            {
                if (fNormal < 0)
                {
                    pP->ulKick = 0;
                }
                else 
                {
                    pP->ulKick = 32768;
                }
            } 
            else if (fNormal <= 0) 
            {
                pP->ulKick = 32768;
            } 
            else 
            {
                pP->ulKick = 0;
            }

            /* Separate runtime trace: records the original CNK indices, view-space and projected
             * coordinates, both orientation signs, and the exact kick chosen by the game path. */
            if (pcCnkTraceEnabled())
            {
                static unsigned int trace_count;
                const float sx0 = fNaViwOffsetX + pV0->fSx, sy0 = fNaViwOffsetY + pV0->fSy;
                const float sx1 = fNaViwOffsetX + pV1->fSx, sy1 = fNaViwOffsetY + pV1->fSy;
                const float sx2 = fNaViwOffsetX + pV2->fSx, sy2 = fNaViwOffsetY + pV2->fSy;
                const int outside = sx0 < 0.0f || sx0 > 4096.0f || sy0 < 0.0f || sy0 > 4096.0f ||
                                    sx1 < 0.0f || sx1 > 4096.0f || sy1 < 0.0f || sy1 > 4096.0f ||
                                    sx2 < 0.0f || sx2 > 4096.0f || sy2 < 0.0f || sy2 > 4096.0f;
                const int near_cross = pV0->fVz <= 1.0f || pV1->fVz <= 1.0f || pV2->fVz <= 1.0f;
                const int sign_diff = (fProjectedNormal < 0.0f) != (fNormal < 0.0f);
                if (trace_count < 4000 && (outside || near_cross || sign_diff))
                {
                    trace_count++;
                    pcCnkTrace("frame=%llu CoP3 #%u idx=%u,%u,%u view=(%.5f,%.5f,%.5f)|(%.5f,%.5f,%.5f)|(%.5f,%.5f,%.5f) screen=(%.3f,%.3f)|(%.3f,%.3f)|(%.3f,%.3f) projected=%.9g geometric=%.9g mode=%d kick=%u outside=%d near=%d sign_diff=%d",
                               (unsigned long)pcRendererFrameNumber(), trace_count,
                               (unsigned)(pV0 - pNaCnkVerBufTop), (unsigned)(pV1 - pNaCnkVerBufTop), (unsigned)(pV2 - pNaCnkVerBufTop),
                               pV0->fVx, pV0->fVy, pV0->fVz, pV1->fVx, pV1->fVy, pV1->fVz, pV2->fVx, pV2->fVy, pV2->fVz,
                               sx0, sy0, sx1, sy1, sx2, sy2, fProjectedNormal, fNormal, lCnkModClipFace,
                               (unsigned)pP->ulKick, outside, near_cross, sign_diff);
                }
            }

            if (pcCnkGeometryOpt())
            {
                static int logged_opt_cop3;
                VU1_STRIP_BUF* source_vertex[3] = { pV0, pV1, pV2 };
                unsigned int k;
                const int visible = lCnkModClipFace ? (fNormal < 0.0f) : (fNormal > 0.0f);
                if (!logged_opt_cop3)
                {
                    logged_opt_cop3 = 1;
                    pcCnkTrace("CNK_GEOMETRY route=CoP3 status=active frame=%lu", (unsigned long)pcRendererFrameNumber());
                }
                if (visible)
                {
                    for (k = 0; k < 3; k++)
                    {
                        VU1_STRIP_BUF* source = source_vertex[k];
                        unsigned int vi = (unsigned int)(source - pNaCnkVerBufTop);
                        if (vi >= (unsigned int)pcCnkOptNormalCapacity || !pcCnkOptNormalValid[vi]) break;
                        opt_vertices[k] = pcCnkOptVertices[vi];
                        opt_vertices[k].u = source->fU; opt_vertices[k].v = source->fV;
                        opt_vertices[k].r = 32.0f / 255.0f; opt_vertices[k].g = 32.0f / 255.0f;
                        opt_vertices[k].b = 32.0f / 255.0f; opt_vertices[k].a = 1.0f;
                    }
                    if (k == 3)
                        pcCnkOptDraw(PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE) | PC_PRIM_ABE | PC_PRIM_CTXT,
                                     opt_vertices, 3, 0);
                    else
                    {
                        static unsigned int missing_opt_vertices;
                        if (missing_opt_vertices++ < 16)
                            pcCnkTrace("CNK_GEOMETRY route=CoP3 status=drop reason=missing-source-vertex indices=%u,%u,%u valid=%d,%d,%d capacity=%d",
                                       (unsigned)(source_vertex[0] - pNaCnkVerBufTop),
                                       (unsigned)(source_vertex[1] - pNaCnkVerBufTop),
                                       (unsigned)(source_vertex[2] - pNaCnkVerBufTop),
                                       (unsigned)(source_vertex[0] - pNaCnkVerBufTop) < (unsigned int)pcCnkOptNormalCapacity ? pcCnkOptNormalValid[source_vertex[0] - pNaCnkVerBufTop] : 0,
                                       (unsigned)(source_vertex[1] - pNaCnkVerBufTop) < (unsigned int)pcCnkOptNormalCapacity ? pcCnkOptNormalValid[source_vertex[1] - pNaCnkVerBufTop] : 0,
                                       (unsigned)(source_vertex[2] - pNaCnkVerBufTop) < (unsigned int)pcCnkOptNormalCapacity ? pcCnkOptNormalValid[source_vertex[2] - pNaCnkVerBufTop] : 0,
                                       pcCnkOptNormalCapacity);
                    }
                }
            }
            else
                Ps2AddPrim3DMod(PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE) | PC_PRIM_ABE | PC_PRIM_CTXT, dp = NaCnkStrBufTop, 3);

            uspCnk += usNext;

            usPoly--;
        } while (usPoly != 0);
    }

    if (pV2 != NULL)
    {
        Ps2_shadow_fog = pV2->fFog;
    }

    return (CHUNK_HEAD*)uspCnk;
}

// 100% matching! 
extern void pcLog(const char* fmt, ...);
extern int pcRendererBurstDiag(void);

CHUNK_HEAD* njCnkCs(CHUNK_HEAD* pCnk)
{ 
    VU1_STRIP_BUF* pS;
    VU1_STRIP_BUF* pV;
    unsigned short usNext;
    unsigned short usMax;
    unsigned short usClip;
    unsigned short usColorCalc;
    int ulMode; // not from the debugging symbols
    unsigned long ulType;           
    unsigned short usCnt;
    unsigned short* uspCnk;                                                        
    unsigned short usStrip;                                                      
    unsigned short pcIdx[200]; int pcN;
    unsigned short usColorCalc2; // not from the debugging symbols
    void (*pVu1Func)(unsigned long, VU1_STRIP_BUF*, unsigned short, unsigned short); 

    ulType = 0x12000000000000;

    if (((ulMode = ulNaCnkFlagConstAttr ? ucNaCnkAttr : pCnk->ucHeadBits) & 0x8)) 
    { 
        ulType |= PC_PRIM_ABE;
    }

    if (!(ulMode & 0x20)) 
    {
        ulType |= 0x4000000000000;
    }
    
    if (pcCnkGeometryOpt())
    {
        usColorCalc = ulNaCnkFlagConstMaterial ? 1 : usCnkCsPolColorCalcFunc[ulMode & 0x7];
    }
    else if (ulNaCnkFlagConstMaterial != 0)
    {
        vu1SetDiffuseMaterial(&NaCnkConstantMaterial); 
        vu1SetAlphaRatio(fNaCnkConstantA); 
        
        usColorCalc = 1;
    } 
    else
    {
        vu1SetDiffuseMaterial(&NaCnkDiffuseMaterial);
        vu1SetAmbient(pNaCnkCrntLighting->pAmbient);
        vu1SetAlphaRatio(fNaCnkAlphaMaterial);
        
        usColorCalc = usCnkCsPolColorCalcFunc[ulMode & 0x7];
    }
    
    pVu1Func = pCnkCsVu1FuncTbl[(ulMode & 0x18) | ulCnkCurrentDrawMode]; 
    
    usColorCalc2 = usColorCalc;
    
    uspCnk = (unsigned short*)&pCnk[1];
    
    usNext = (*uspCnk >> 14) & 0x3;
    
    usStrip = *uspCnk & 0x3FFF;
    
    uspCnk++; 
    
    for ( ; usStrip; usStrip--)
    {
        pS = NaCnkStrBufTop;
        
        usClip = *uspCnk & 0x8000; 
        
        usCnt = usMax = usClip ? ~*uspCnk + 1 : *uspCnk; 
        
        uspCnk++;

        if (pcCnkGeometryOpt() && usMax >= 3)
        {
            unsigned short* source_indices;
            PcNativeVertex* opt_vertices;
            unsigned int source_count, opt_count = 0, tri;
            int single = pVu1Func == vu1DrawTriangleStripOpaqueSingle || pVu1Func == vu1DrawTriangleStripTransSingle;
            int have_normals = pcCnkOptEnsureStrip(usMax);
            int consumed = 0;
            source_indices = pcCnkOptIndexScratch;
            opt_vertices = pcCnkOptVertexScratch;
            if (have_normals)
            {
                for (source_count = 0; source_count < usMax; source_count++)
                {
                    source_indices[source_count] = *uspCnk++;
                    if (source_count >= 2) uspCnk += usNext;
                    if (source_indices[source_count] >= (unsigned short)iNaCnkVerBufMax ||
                        source_indices[source_count] >= (unsigned short)pcCnkOptNormalCapacity ||
                        !pcCnkOptNormalValid[source_indices[source_count]]) have_normals = 0;
                }
                consumed = 1;
            }
            if (have_normals)
            {
                static int logged_opt_cs;
                for (tri = 2; tri < usMax; tri++)
                {
                    unsigned int ids[3];
                    PcNativeVertex base[3];
                    unsigned int k;
                    ids[0] = (tri & 1u) ? tri - 1 : tri - 2;
                    ids[1] = (tri & 1u) ? tri - 2 : tri - 1;
                    ids[2] = tri;
                    for (k = 0; k < 3; ++k)
                        base[k] = pcCnkOptVertices[source_indices[ids[k]]];
                    if (single && !pcCnkSingleFaceVisible(pcCnkOptFaceZ(&base[0], &base[1], &base[2]))) continue;
                    for (k = 0; k < 3; k++)
                    {
                        const unsigned int vi = source_indices[ids[k]];
                        opt_vertices[opt_count] = pcCnkOptVertices[vi];
                        pcCnkOptShade(usColorCalc2, &base[k], &opt_vertices[opt_count]);
                        opt_count++;
                    }
                }
                if (!logged_opt_cs)
                {
                    logged_opt_cs = 1;
                    pcCnkTrace("CNK_GEOMETRY route=Cs status=active frame=%lu strip_vertices=%u emitted_vertices=%u",
                               (unsigned long)pcRendererFrameNumber(), (unsigned)usMax, opt_count);
                }
                if (opt_count != 0) pcCnkOptDraw(ulType, opt_vertices, opt_count, 0);
                continue;
            }
            {
                static int logged_opt_cs_fallback;
                if (!logged_opt_cs_fallback)
                {
                    logged_opt_cs_fallback = 1;
                    pcCnkTrace("CNK_GEOMETRY route=Cs status=fallback reason=full source normals unavailable");
                }
            }
            /* An opt draw cannot silently jump back into the VU1 geometry chain. */
            if (consumed) uspCnk -= (unsigned int)usMax * (1u + usNext) - 2u * usNext;
            pcCnkTrace("CNK_GEOMETRY route=Cs status=unsupported reason=source vertex payload missing; draw suppressed");
            continue;
        }
        
        pcN = 0; pcIdx[pcN++] = *uspCnk;
        pV = &pNaCnkVerBufTop[*uspCnk];

        uspCnk++;
        
        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 
        
        pS++;
        
        pcIdx[pcN++] = *uspCnk;
        pV = &pNaCnkVerBufTop[*uspCnk];

        uspCnk++;
        
        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 

        pS++;
        
        for (usCnt = usMax - 2; usCnt; usCnt--) 
        {
            if (pcN < 200) pcIdx[pcN++] = *uspCnk;
            pV = &pNaCnkVerBufTop[*uspCnk];

            uspCnk++;
            
            *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
            *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
            *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 
            
            pS++; 
            
            uspCnk += usNext;
        }
        
        if (pcRendererBurstDiag() && usMax == 15)
        {
            /* diagnostico (F8): lo que recibe la funcion de tira; fNz decide el kick de caras traseras */
            static int pcCsLogged;
            if (pcCsLogged < 10)
            {
                int k;
                pcCsLogged++;
                pcLog("njCnkCs: modo=%d usNext=%d usClip=0x%x colorcalc=%d ulType=0x%x%08x single_op=%d single_tr=%d",
                      (int)((ulMode & 0x18) | ulCnkCurrentDrawMode), (int)usNext, (unsigned)usClip, (int)usColorCalc2,
                      (unsigned)(ulType >> 32), (unsigned)ulType,
                      pVu1Func == vu1DrawTriangleStripOpaqueSingle, pVu1Func == vu1DrawTriangleStripTransSingle);
                for (k = 0; k < 15; k++)
                    pcLog("      c%d: idx=%u v=(%.2f,%.2f,%.2f) s=(%.1f,%.1f) iz=%.5f nz=%.4f uv=(%.2f,%.2f) rgb=(%.2f,%.2f,%.2f)",
                          k, (unsigned)pcIdx[k], NaCnkStrBufTop[k].fVx, NaCnkStrBufTop[k].fVy, NaCnkStrBufTop[k].fVz,
                          NaCnkStrBufTop[k].fSx, NaCnkStrBufTop[k].fSy, NaCnkStrBufTop[k].fIz, NaCnkStrBufTop[k].fNz,
                          NaCnkStrBufTop[k].fU, NaCnkStrBufTop[k].fV, NaCnkStrBufTop[k].fIr, NaCnkStrBufTop[k].fIg, NaCnkStrBufTop[k].fIb);
            }
        }

        /* Runtime memory hook for candidate CNK strip faces anywhere in the active scene.
         * Log the original source data before the VU1 draw path applies its kick. */
        if (pcCnkTraceEnabled())
        {
            static unsigned int trace_triangles;
            const char* route = pVu1Func == vu1DrawTriangleStripOpaqueSingle ? "opaque-single" :
                                pVu1Func == vu1DrawTriangleStripOpaqueDouble ? "opaque-double" :
                                pVu1Func == vu1DrawTriangleStripTransSingle ? "trans-single" : "other";
            unsigned int tri;
            for (tri = 2; tri < usMax && trace_triangles < 8000; tri++)
            {
                unsigned int a, b, c;
                VU1_STRIP_BUF* t0;
                VU1_STRIP_BUF* t1;
                VU1_STRIP_BUF* t2;
                float x0, y0, x1, y1, x2, y2;
                float projected, geometric;
                int outside, near_cross, sign_diff;
                pcCnkStripTriangleIndices(tri, &a, &b, &c);
                if (c >= (unsigned int)pcN || a >= (unsigned int)pcN || b >= (unsigned int)pcN)
                    continue;
                t0 = &NaCnkStrBufTop[a]; t1 = &NaCnkStrBufTop[b]; t2 = &NaCnkStrBufTop[c];
                x0 = fNaViwOffsetX + t0->fSx; y0 = fNaViwOffsetY + t0->fSy;
                x1 = fNaViwOffsetX + t1->fSx; y1 = fNaViwOffsetY + t1->fSy;
                x2 = fNaViwOffsetX + t2->fSx; y2 = fNaViwOffsetY + t2->fSy;
                projected = ((t1->fSx - t2->fSx) * (t0->fSy - t2->fSy)) -
                            ((t0->fSx - t2->fSx) * (t1->fSy - t2->fSy));
                geometric = pcCnkFaceOrientation(t0->fVx, t0->fVy, t0->fVz,
                                                 t1->fVx, t1->fVy, t1->fVz,
                                                 t2->fVx, t2->fVy, t2->fVz);
                outside = x0 < 0.0f || x0 > 4096.0f || y0 < 0.0f || y0 > 4096.0f ||
                          x1 < 0.0f || x1 > 4096.0f || y1 < 0.0f || y1 > 4096.0f ||
                          x2 < 0.0f || x2 > 4096.0f || y2 < 0.0f || y2 > 4096.0f;
                near_cross = t0->fVz <= 1.0f || t1->fVz <= 1.0f || t2->fVz <= 1.0f;
                sign_diff = (projected < 0.0f) != (geometric < 0.0f);
                if (outside || near_cross || sign_diff || usClip != 0)
                {
                    trace_triangles++;
                    pcCnkTrace("frame=%llu Cs #%u route=%s mode=%d usClip=0x%x tri_end=%u source_order=%u,%u,%u view=(%.5f,%.5f,%.5f)|(%.5f,%.5f,%.5f)|(%.5f,%.5f,%.5f) screen=(%.3f,%.3f)|(%.3f,%.3f)|(%.3f,%.3f) projected=%.9g geometric=%.9g iz=%.7f,%.7f,%.7f nz=%.7f,%.7f,%.7f uv=(%.5f,%.5f)|(%.5f,%.5f)|(%.5f,%.5f) outside=%d near=%d sign_diff=%d",
                               (unsigned long)pcRendererFrameNumber(), trace_triangles, route,
                               (int)((ulMode & 0x18) | ulCnkCurrentDrawMode), (unsigned)usClip, tri,
                               (unsigned)pcIdx[a], (unsigned)pcIdx[b], (unsigned)pcIdx[c],
                               t0->fVx, t0->fVy, t0->fVz, t1->fVx, t1->fVy, t1->fVz, t2->fVx, t2->fVy, t2->fVz,
                               x0, y0, x1, y1, x2, y2, projected, geometric,
                               t0->fIz, t1->fIz, t2->fIz, t0->fNz, t1->fNz, t2->fNz,
                               t0->fU, t0->fV, t1->fU, t1->fV, t2->fU, t2->fV);
                }
            }
        }
        pVu1Func(ulType, NaCnkStrBufTop, usMax, usClip | usColorCalc2);
    }
    
    return (CHUNK_HEAD*)uspCnk;
}

// 100% matching!
int _CVV(float* v0)
{
    register int ret;
    
    {
        /* Nativo: mismo calculo (x*M0 + y*M1) + z*M2 + M3 con el redondeo de la VU y los 6 bits de recorte de
         * la GS, sin el historial de banderas de la VU0 (aqui solo se leen los 6 bits bajos). */
        const float* const m = pcViewClipMatrix();
        const float x = v0[0], y = v0[1], z = v0[2];
        float r[4];
        float aw;
        unsigned int f = 0;
        int k_;

        for (k_ = 0; k_ < 4; k_++)
        {
            r[k_] = vu_f(vu_f(vu_f(m[k_] * x + m[4 + k_] * y) + m[8 + k_] * z) + m[12 + k_]);
        }

        aw = fabsf(r[3]);
        if (r[0] > aw)  f |= 0x01;
        if (r[0] < -aw) f |= 0x02;
        if (r[1] > aw)  f |= 0x04;
        if (r[1] < -aw) f |= 0x08;
        if (r[2] > aw)  f |= 0x10;
        if (r[2] < -aw) f |= 0x20;

        pcClipFlagsSet((pcClipFlagsGet() << 6) | f);
        return (int)pcClipFlagsGet();
    }
}

// 99.22% matching
CHUNK_HEAD* njCnkCsUvh(CHUNK_HEAD* pCnk)
{
    if (pcCnkGeometryOpt())
    {
        static int logged;
        if (!logged) { logged = 1; pcCnkTrace("CNK_GEOMETRY route=CsUvh status=entered frame=%lu", (unsigned long)pcRendererFrameNumber()); }
    }
    unsigned char ucFlag;                                                           
    unsigned long ulType, ulType2;                                     
    unsigned short* uspCnk;                                                       
    VU1_STRIP_BUF* pV, *pS, *pSorg; // pSorg needs use                                                          
    unsigned short usNext; // needs use                                                    
    unsigned short usStrip;                                                   
    unsigned short usCnt;                                                         
    unsigned short usMax;                                                       
    unsigned short usNum;                                                 
    unsigned short usClip;                                                          
    unsigned short usColorCalc;                                                     
    void (*pVu1Func)(unsigned long, VU1_STRIP_BUF*, unsigned short, unsigned short); 
    int sExit;                                                                    
    unsigned long* ulpP;                                                          
    unsigned long ulVuflag; // needs use                                                  
    unsigned long vu1func_tag;                                                                                                                 
    unsigned long* p; // not from DWARF 

    ulType  = PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE_STRIP) | PC_PRIM_TME | PC_PRIM_FGE;
    ulType2 = PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE_FAN) | PC_PRIM_TME | PC_PRIM_FGE;
    
    if (ulNaCnkFlagConstAttr != 0) 
    { 
        ucFlag = ucNaCnkAttr;
    }
    else 
    { 
        ucFlag = pCnk->ucHeadBits;
    }
    
    if ((ucFlag & 0x8)) 
    {
        ulType  |= PC_PRIM_ABE;
        ulType2 |= PC_PRIM_ABE;
    }
   
    if (!(ucFlag & 0x20)) 
    {
        ulType  |= PC_PRIM_IIP;
        ulType2 |= PC_PRIM_IIP;
    }
    
    if (pcCnkGeometryOpt())
    {
        usColorCalc = ulNaCnkFlagConstMaterial ? 1 : uspCnkCrntTexColCalcTbl[ucFlag & 0x7];
    }
    else if (ulNaCnkFlagConstMaterial != 0)
    {
        vu1SetDiffuseMaterial(&NaCnkConstantMaterial);
        vu1SetAlphaRatio(fNaCnkConstantA);    
        
        usColorCalc = 1;
    } 
    else
    {
        vu1SetDiffuseMaterial(pNaCnkCrntLighting->pDiffuse);
        vu1SetSpeculaMaterial(pNaCnkCrntLighting->pSpecula);
        vu1SetAmbient(pNaCnkCrntLighting->pAmbient);
        vu1SetAlphaRatio(fNaCnkAlphaMaterial);
        
        usColorCalc = uspCnkCrntTexColCalcTbl[ucFlag & 0x7];
    }
    
    pVu1Func = pCnkCsVu1FuncTbl[(ucFlag & 0x18) | ulCnkCurrentDrawMode];

    uspCnk = (unsigned short*)&pCnk[1];
    
    usStrip = *uspCnk++ & 0x3FFF;
    
    {
        for (; usStrip; usStrip--)
        {
            pS = NaCnkStrBufTop;
        
            usClip = *uspCnk & 0x8000; 
            
            usNum = (usClip != 0) ? ~*uspCnk + 1 : *uspCnk; 
            
            uspCnk++;

            if (pcCnkGeometryOpt())
            {
                static int logged_opt_uvh;
                const int single = pVu1Func == vu1DrawTriangleStripOpaqueSingle ||
                                   pVu1Func == vu1DrawTriangleStripTransSingle;
                if (!logged_opt_uvh) { logged_opt_uvh = 1; pcCnkTrace("CNK_GEOMETRY route=CsUvh status=active frame=%lu", (unsigned long)pcRendererFrameNumber()); }
                pcCnkOptEmitUvStrip(uspCnk, usNum, 0.0009775171f, usColorCalc, single, ulType);
                uspCnk += (unsigned int)usNum * 3u;
                /* A CNK chunk can contain multiple strips. Continue the outer usStrip loop so the
                 * parser consumes every payload before returning the next chunk pointer. */
                continue;
            }
            
            sExit = 0;
            
            while (TRUE) 
            {
                unsigned int cflag;

                cflag = 0x3F;
                
                ulpP = (unsigned long*)pS;
                
                if ((usMax = usNum) > 60) 
                {
                    usNum -= 58;
                    
                    usMax = 60;
                }
                else 
                {
                    sExit = 1;
                }
                
                {
                    /* VU: truncar hacia cero SOLO mientras corre la matematica de la VU (_CVV, U/V); el envio a la GPU
                     * (pVu1Func -> Ps2AddPrim3DEx -> driver de GL) queda con el redondeo normal del host. */
                    const unsigned int pc_csr = pcVuRoundEnter();
                    for (usCnt = usMax; usCnt; usCnt--, pS++) 
                    {
                        pV = &pNaCnkVerBufTop[*uspCnk++];
                    
                        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx;
                        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx;
                        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr;
                    
                        pS->fU = 0.0009775171f * *uspCnk++;
                        pS->fV = 0.0009775171f * *uspCnk++;
                    
                        cflag &= _CVV(&pV->fVx);
                    }
                    pcVuRoundLeave(pc_csr);
                }
             
                PC_CNK_COUNT(usMax, cflag != 0);
                if (cflag == 0) 
                {
                    pVu1Func(ulType, (VU1_STRIP_BUF*)ulpP, usMax, usClip | usColorCalc);
                }
               
                if (sExit == 0) 
                {
                    uspCnk -= 6; 
                } 
                else 
                {
                    break;
                }
            }
        }
    }
    
    return (CHUNK_HEAD*)uspCnk;
}

// 99.22% matching
CHUNK_HEAD* njCnkCsUvn(CHUNK_HEAD* pCnk)
{
    if (pcCnkGeometryOpt())
    {
        static int logged;
        if (!logged) { logged = 1; pcCnkTrace("CNK_GEOMETRY route=CsUvn status=entered frame=%lu", (unsigned long)pcRendererFrameNumber()); }
    }
    unsigned char ucFlag;                                                           
    unsigned long ulType, ulType2;                                     
    unsigned short* uspCnk;                                                       
    VU1_STRIP_BUF* pV, *pS, *pSorg; // pSorg needs use                                                             
    unsigned short usNext; // needs use                                                    
    unsigned short usStrip;                                                   
    unsigned short usCnt;                                                         
    unsigned short usMax;                                                       
    unsigned short usNum;                                                 
    unsigned short usClip;                                                          
    unsigned short usColorCalc;                                                     
    void (*pVu1Func)(unsigned long, VU1_STRIP_BUF*, unsigned short, unsigned short); 
    int sExit;                                                                    
    unsigned long* ulpP;                                                          
    unsigned long ulVuflag; // needs use                                                        
    unsigned long vu1func_tag;                                                                                                                 
    unsigned long* p; // not from DWARF 

    ulType  = PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE_STRIP) | PC_PRIM_TME | PC_PRIM_FGE;
    ulType2 = PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE_FAN) | PC_PRIM_TME | PC_PRIM_FGE;
    
    if (ulNaCnkFlagConstAttr != 0) 
    { 
        ucFlag = ucNaCnkAttr;
    }
    else 
    { 
        ucFlag = pCnk->ucHeadBits;
    }
    
    if ((ucFlag & 0x8)) 
    {
        ulType  |= PC_PRIM_ABE;
        ulType2 |= PC_PRIM_ABE;
    }
   
    if (!(ucFlag & 0x20)) 
    {
        ulType  |= PC_PRIM_IIP;
        ulType2 |= PC_PRIM_IIP;
    }
    
    if (pcCnkGeometryOpt())
    {
        usColorCalc = ulNaCnkFlagConstMaterial ? 1 : uspCnkCrntTexColCalcTbl[ucFlag & 0x7];
    }
    else if (ulNaCnkFlagConstMaterial != 0)
    {
        vu1SetDiffuseMaterial(&NaCnkConstantMaterial);
        vu1SetAlphaRatio(fNaCnkConstantA);    
        
        usColorCalc = 1;
    } 
    else
    {
        vu1SetDiffuseMaterial(pNaCnkCrntLighting->pDiffuse);
        vu1SetSpeculaMaterial(pNaCnkCrntLighting->pSpecula);
        vu1SetAmbient(pNaCnkCrntLighting->pAmbient);
        vu1SetAlphaRatio(fNaCnkAlphaMaterial);
        
        usColorCalc = uspCnkCrntTexColCalcTbl[ucFlag & 0x7];
    }
    
    pVu1Func = pCnkCsVu1FuncTbl[(ucFlag & 0x18) | ulCnkCurrentDrawMode];

    uspCnk = (unsigned short*)&pCnk[1];
    
    usStrip = *uspCnk++ & 0x3FFF;
    
    {
        for (; usStrip; usStrip--)
        {
            pS = NaCnkStrBufTop;
        
            usClip = *uspCnk & 0x8000; 
            
            usNum = (usClip != 0) ? ~*uspCnk + 1 : *uspCnk; 
            
            uspCnk++;

            if (pcCnkGeometryOpt())
            {
                static int logged_opt_uvn;
                const int single = pVu1Func == vu1DrawTriangleStripOpaqueSingle ||
                                   pVu1Func == vu1DrawTriangleStripTransSingle;
                if (!logged_opt_uvn) { logged_opt_uvn = 1; pcCnkTrace("CNK_GEOMETRY route=CsUvn status=active frame=%lu", (unsigned long)pcRendererFrameNumber()); }
                pcCnkOptEmitUvStrip(uspCnk, usNum, 0.003921569f, usColorCalc, single, ulType);
                uspCnk += (unsigned int)usNum * 3u;
                /* Consume all strips in this chunk before yielding the next chunk pointer. */
                continue;
            }
            
            sExit = 0;
            
            while (TRUE) 
            {
                unsigned int cflag;

                cflag = 0x3F;
                
                ulpP = (unsigned long*)pS;
                
                if ((usMax = usNum) > 60) 
                {
                    usNum -= 58;
                    
                    usMax = 60;
                }
                else 
                {
                    sExit = 1;
                }
                
                {
                    /* VU: truncar hacia cero SOLO mientras corre la matematica de la VU (_CVV, U/V); el envio a la GPU
                     * (pVu1Func -> Ps2AddPrim3DEx -> driver de GL) queda con el redondeo normal del host. */
                    const unsigned int pc_csr = pcVuRoundEnter();
                    for (usCnt = usMax; usCnt; usCnt--, pS++) 
                    {
                        pV = &pNaCnkVerBufTop[*uspCnk++];
                    
                        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx;
                        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx;
                        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr;
                    
                        pS->fU = 0.003921569f * *uspCnk++;
                        pS->fV = 0.003921569f * *uspCnk++;
                    
                        cflag &= _CVV(&pV->fVx);
                    }
                    pcVuRoundLeave(pc_csr);
                }
             
                PC_CNK_COUNT(usMax, cflag != 0);
                if (cflag == 0) 
                {
                    pVu1Func(ulType, (VU1_STRIP_BUF*)ulpP, usMax, usClip | usColorCalc);
                }
               
                if (sExit == 0) 
                {
                    uspCnk -= 6; 
                } 
                else 
                {
                    break;
                }
            }
        }
    }
    
    return (CHUNK_HEAD*)uspCnk;
}

// 100% matching!
CHUNK_HEAD* njCnkDefaultLong(CHUNK_HEAD* pCnk)
{ 
    return (CHUNK_HEAD*)&((unsigned int*)(pCnk + 1))[pCnk->usSize]; 
}

// 100% matching!
CHUNK_HEAD* njCnkDefaultShort(CHUNK_HEAD* pCnk) 
{ 
    return (CHUNK_HEAD*)&((unsigned short*)(pCnk + 1))[pCnk->usSize]; 
}

// 100% matching!
void njCnkEasyMultiDrawObjectI(NJS_CNK_OBJECT* pObject)
{
    unsigned int ulFlags; 
    int lDrawResult;    

    njCnkSetCurrentDrawMode(1);
    
    ulCnkCurrentDrawMode |= 0x4;
    
    for ( ; pObject != NULL; pObject = pObject->sibling) 
    {
        ulFlags = pObject->evalflags;
    
        njPushMatrixEx();
    
        if (!(ulFlags & 0x1)) 
        {
            njTranslateEx((NJS_VECTOR*)&pObject->pos[0]);
        }
    
        if (!(ulFlags & 0x2)) 
        {
            njRotateEx(pObject->ang, ulFlags & 0x20);
        }
    
        if (!(ulFlags & 0x4))
        {
            njScaleEx((NJS_VECTOR*)&pObject->scl[0]);
        }
    
        if ((ulFlags & 0x8)) 
        {
            lDrawResult = 0;
        } 
        else
        {
            lDrawResult = njCnkDrawModelLocal(pObject->model);
        }
    
        if (!(ulFlags & 0x10)) 
        {
            if ((!(ulFlags & 0x100)) || (lDrawResult != 0)) 
            {
                njCnkEasyMultiDrawObjectI(pObject->child);
            }
        }
    
        njPopMatrixEx();
    }
}
