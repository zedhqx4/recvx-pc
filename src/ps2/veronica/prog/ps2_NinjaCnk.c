#include <inttypes.h>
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
#include <emmintrin.h>
#include <stdlib.h>
#include <stdint.h>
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

/* --------------------------------------------------------------------------------------
 * Standalone CNK model trace. This code is strictly observational: it never changes
 * chunk bytes, indices, normals, kick flags, strip topology, or render state.
 * F6 opens one capture; pcRendererPresent closes it after native queues are submitted.
 */
static uint64_t pc_cnk_diag_model_sequence;
static uint64_t pc_cnk_diag_current_model;
static uint64_t pc_cnk_diag_buffer_generation;

/* Forward declarations for model metadata read by the diagnostic helpers below. */
static VU1_STRIP_BUF* pNaCnkVerBufTop;
static int iNaCnkVerBufMax;
extern unsigned int ulCnkCurrentDrawMode;
extern unsigned int ulNaCnkFlagModelClip;
extern unsigned int ulNaCnkFlagConstAttr;
extern unsigned int ulNaCnkFlagConstMaterial;
static uint64_t pc_cnk_diag_object_sequence;

static void pcCnkDiagObject(const char* traversal, const NJS_CNK_OBJECT* object)
{
    const unsigned char* angle_bytes;
    size_t angle_size, offset;
    uint64_t object_id;
    if (!pcCnkLogActive() || object == NULL) return;
    object_id = ++pc_cnk_diag_object_sequence;
    angle_bytes = (const unsigned char*)&object->ang;
    angle_size = sizeof(object->ang);
    pcCnkLog("OBJECT_BEGIN id=%" PRIu64 " traversal=%s ptr=%p evalflags=0x%08X "
             "pos=(%.9g,%.9g,%.9g) scale=(%.9g,%.9g,%.9g) model=%p child=%p sibling=%p angle_bytes=%zu",
             (uint64_t)object_id, traversal, (const void*)object, (unsigned)object->evalflags,
             object->pos[0], object->pos[1], object->pos[2],
             object->scl[0], object->scl[1], object->scl[2],
             (void*)object->model, (void*)object->child, (void*)object->sibling, angle_size);
    for (offset = 0; offset < angle_size; offset += 16) {
        char hex[16 * 3 + 1];
        size_t k, count = angle_size - offset;
        if (count > 16) count = 16;
        for (k = 0; k < count; k++)
            snprintf(hex + k * 3, sizeof(hex) - k * 3, "%02X ", angle_bytes[offset + k]);
        if (count != 0) hex[count * 3 - 1] = 0; else hex[0] = 0;
        pcCnkLog("OBJECT_ANGLE_RAW id=%" PRIu64 " offset=%zu bytes=%s",
                 (uint64_t)object_id, offset, hex);
    }
}


static const char* pcCnkDiagChunkName(unsigned int type)
{
    switch (type) {
    case 0x00: return "CN";
    case 0x08: return "CT_TID";
    case 0x20: return "CV_SH";
    case 0x21: return "CV_VN_SH";
    case 0x22: return "CV";
    case 0x23: return "CV_D8";
    case 0x28: return "CV_IN";
    case 0x29: return "CV_VN";
    case 0x2A: return "CV_VN_D8";
    case 0x33: return "CV_VN_PS2";
    case 0x38: return "CO_P3";
    case 0x39: return "CO_P4";
    case 0x3A: return "CO_ST";
    case 0x40: return "CS";
    case 0x41: return "CS_UVN";
    case 0x42: return "CS_UVH";
    case 0xFF: return "END";
    default: return "OTHER";
    }
}

static const char* pcCnkDiagHandlerName(unsigned int type)
{
    switch (type) {
    case 0x00: return "njCnkCn";
    case 0x01: return "njCnkCbBa";
    case 0x02: return "njCnkCbDa";
    case 0x03: return "njCnkCbExp";
    case 0x08: return "njCnkCtTid";
    case 0x11: return "njCnkCmD";
    case 0x12: return "njCnkCmA";
    case 0x13: return "njCnkCmDa";
    case 0x14: return "njCnkCmS";
    case 0x15: return "njCnkCmDs";
    case 0x16: return "njCnkCmAs";
    case 0x17: return "njCnkCmDas";
    case 0x29: return "njCnkCvVn";
    case 0x33: return "njCnkCvVnPs2";
    case 0x38: return "njCnkCoP3";
    case 0x39: return "njCnkCoP4";
    case 0x3A: return "njCnkCoSt";
    case 0x40: return "njCnkCs";
    case 0x41: return "njCnkCsUvn";
    case 0x42: return "njCnkCsUvh";
    default:
        if (type <= 0x4B) {
            if ((type >= 0x20 && type <= 0x28) ||
                (type >= 0x2A && type <= 0x32) ||
                (type >= 0x34 && type <= 0x37))
                return "njCnkDefaultLong";
            return "njCnkDefaultShort";
        }
        return "OUT_OF_TABLE";
    }
}

static void pcCnkDiagDumpChunk(const char* list, unsigned int chunk_index,
                               const CHUNK_HEAD* start, const CHUNK_HEAD* end)
{
    const unsigned char* bytes = (const unsigned char*)start;
    size_t size, offset;
    if (!pcCnkLogActive() || start == NULL || end == NULL || (uintptr_t)end < (uintptr_t)start)
        return;
    size = (size_t)((uintptr_t)end - (uintptr_t)start);
    pcCnkLog("CHUNK list=%s model=%" PRIu64 " chunk=%u type=0x%02X name=%s handler=%s headbits=0x%02X size16=%u begin=%p end=%p consumed=%zu",
             list, (uint64_t)pc_cnk_diag_current_model, chunk_index,
             start->ucType, pcCnkDiagChunkName(start->ucType), pcCnkDiagHandlerName(start->ucType), start->ucHeadBits,
             (unsigned)start->usSize, (const void*)start, (const void*)end, size);
    for (offset = 0; offset < size; offset += 16) {
        char hex[16 * 3 + 1];
        size_t k, count = size - offset;
        if (count > 16) count = 16;
        for (k = 0; k < count; k++)
            snprintf(hex + k * 3, sizeof(hex) - k * 3, "%02X ", bytes[offset + k]);
        if (count == 0) hex[0] = 0;
        else hex[count * 3 - 1] = 0;
        pcCnkLog("CHUNK_RAW list=%s model=%" PRIu64 " chunk=%u offset=0x%zx bytes=%s",
                 list, (uint64_t)pc_cnk_diag_current_model, chunk_index, offset, hex);
    }
}

static void pcCnkDiagModelBegin(NJS_CNK_MODEL* model)
{
    int row;
    if (!pcCnkLogActive() || model == NULL)
        return;
    pc_cnk_diag_current_model = ++pc_cnk_diag_model_sequence;
    {
        const float* m = pNaMatMatrixStuckPtr[0];
        const float* view = pcViewClipMatrix();
        const float det3 =
            m[0] * (m[5] * m[10] - m[9] * m[6]) -
            m[4] * (m[1] * m[10] - m[9] * m[2]) +
            m[8] * (m[1] * m[6] - m[5] * m[2]);
        pcCnkLog("MODEL_BEGIN id=%" PRIu64 " ptr=%p center=(%.9g,%.9g,%.9g) radius=%.9g vlist=%p plist=%p "
                 "buffer_generation=%" PRIu64 " vertex_buffer=%p vertex_capacity=%d draw_mode=%u model_clip=%u const_attr=%u const_material=%u clip_face=%d",
                 (uint64_t)pc_cnk_diag_current_model, (void*)model,
                 model->center.x, model->center.y, model->center.z, model->r,
                 model->vlist, model->plist, (uint64_t)pc_cnk_diag_buffer_generation,
                 (void*)pNaCnkVerBufTop, iNaCnkVerBufMax, ulCnkCurrentDrawMode,
                 ulNaCnkFlagModelClip, ulNaCnkFlagConstAttr, ulNaCnkFlagConstMaterial, lCnkModClipFace);
        pcCnkLog("MODEL_TRANSFORM determinant3x3=%.9g screen_dist=%.9g aspect=(%.9g,%.9g) vu1_projection=%.9g vu1_aspect=(%.9g,%.9g) "
                 "clip_near_far=(%.9g,%.9g)",
                 det3, _nj_screen_.dist, fNaViwAspectW, fNaViwAspectH, fVu1Projection,
                 fVu1AspectW, fVu1AspectH, _fNaViwClipNear, _fNaViwClipFar);
        for (row = 0; row < 4; row++) {
            pcCnkLog("MODEL_MATRIX id=%" PRIu64 " row=%d values=(%.9g,%.9g,%.9g,%.9g)",
                     (uint64_t)pc_cnk_diag_current_model, row,
                     m[row], m[4 + row], m[8 + row], m[12 + row]);
            pcCnkLog("MODEL_VIEW_MATRIX id=%" PRIu64 " row=%d values=(%.9g,%.9g,%.9g,%.9g)",
                     (uint64_t)pc_cnk_diag_current_model, row,
                     view[row], view[4 + row], view[8 + row], view[12 + row]);
        }
    }
}

static void pcCnkDiagModelEnd(const char* result)
{
    if (pcCnkLogActive())
        pcCnkLog("MODEL_END id=%" PRIu64 " result=%s", (uint64_t)pc_cnk_diag_current_model, result);
    pc_cnk_diag_current_model = 0;
}

uint64_t pcCnkDiagCurrentModelId(void)
{
    return (uint64_t)pc_cnk_diag_current_model;
}

static void pcCnkDiagLogVuVertex(const char* stage, unsigned int strip, unsigned int pass,
                                 unsigned int stream_index, unsigned int source_index,
                                 unsigned int raw_u, unsigned int raw_v, const VU1_STRIP_BUF* v)
{
    if (!pcCnkLogActive() || v == NULL) return;
    pcCnkLog("CNK_VERTEX stage=%s model=%" PRIu64 " strip=%u pass=%u stream=%u source_index=%u raw_uv=(0x%04X,0x%04X) "
             "uv=(%.9g,%.9g) pad=(%.9g,%.9g) rgba_i=(%.9g,%.9g,%.9g,%.9g) pos=(%.9g,%.9g,%.9g) fog=%.9g "
             "screen=(%.9g,%.9g) iz=%.9g nz=%.9g",
             stage, (uint64_t)pc_cnk_diag_current_model, strip, pass, stream_index, source_index,
             raw_u & 0xFFFFu, raw_v & 0xFFFFu, v->fU, v->fV,
             v->fPad0, v->fPad1, v->fIr, v->fIg, v->fIb, v->fA, v->fVx, v->fVy, v->fVz, v->fFog,
             v->fSx, v->fSy, v->fIz, v->fNz);
}

static void pcCnkDiagLogTriangle(const char* stage, unsigned int strip, unsigned int tri,
                                 unsigned int ia, unsigned int ib, unsigned int ic,
                                 const VU1_STRIP_BUF* a, const VU1_STRIP_BUF* b, const VU1_STRIP_BUF* c)
{
    float e1x, e1y, e1z, e2x, e2y, e2z, nx, ny, nz, area2;
    if (!pcCnkLogActive() || a == NULL || b == NULL || c == NULL) return;
    e1x = b->fVx - a->fVx; e1y = b->fVy - a->fVy; e1z = b->fVz - a->fVz;
    e2x = c->fVx - a->fVx; e2y = c->fVy - a->fVy; e2z = c->fVz - a->fVz;
    nx = e1y * e2z - e1z * e2y;
    ny = e1z * e2x - e1x * e2z;
    nz = e1x * e2y - e1y * e2x;
    area2 = (b->fSx - a->fSx) * (c->fSy - a->fSy) - (b->fSy - a->fSy) * (c->fSx - a->fSx);
    pcCnkLog("CNK_TRIANGLE stage=%s model=%" PRIu64 " strip=%u tri=%u order=(%u,%u,%u) "
             "face_normal=(%.9g,%.9g,%.9g) projected_signed_area2=%.9g "
             "A=(%.9g,%.9g,%.9g) B=(%.9g,%.9g,%.9g) C=(%.9g,%.9g,%.9g)",
             stage, (uint64_t)pc_cnk_diag_current_model, strip, tri, ia, ib, ic,
             nx, ny, nz, area2, a->fVx, a->fVy, a->fVz, b->fVx, b->fVy, b->fVz, c->fVx, c->fVy, c->fVz);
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
static void pcCnkDiagLogColor(const char* name, const VU1_COLOR* c)
{
    if (pcCnkLogActive() && c != NULL)
        pcCnkLog("CNK_COLOR name=%s rgba=(%.9g,%.9g,%.9g,%.9g) ptr=%p",
                 name, c->fR, c->fG, c->fB, c->fA, (const void*)c);
}

static void pcCnkDiagLogRenderState(const char* phase, unsigned int chunk_index, const CHUNK_HEAD* chunk)
{
    CNK_LIGHTING* lighting;
    NJS_TEXMEMLIST* texture;
    int i, light_count;
    if (!pcCnkLogActive()) return;
    lighting = pNaCnkCrntLighting;
    texture = Ps2_now_tex;
    pcCnkLog("CNK_RENDER_STATE phase=%s model=%" PRIu64 " chunk=%u type=0x%02X headbits=0x%02X size16=%u "
             "draw_mode=%u current_attr=0x%02X const_attr=%u const_material=%u "
             "clip_face=%d blend_control=0x%08X blend_src=%d blend_dst=%d alpha_material=%.9g constant_rgba=(%.9g,%.9g,%.9g,%.9g) material_specular_exp=%.9g "
             "texture_ptr=%p texture_global_index=%u texture_load_tp_cancel=%u",
             phase, (uint64_t)pc_cnk_diag_current_model, chunk_index,
             chunk ? chunk->ucType : 0xFFu, chunk ? chunk->ucHeadBits : 0u, chunk ? (unsigned)chunk->usSize : 0u,
             ulCnkCurrentDrawMode, (unsigned)ucNaCnkAttr, ulNaCnkFlagConstAttr, ulNaCnkFlagConstMaterial,
             lCnkModClipFace, Ps2_njControl3D_flag, lNaCnkSrcBlendMode, lNaCnkDstBlendMode,
             fNaCnkAlphaMaterial, fNaCnkConstantR, fNaCnkConstantG, fNaCnkConstantB, fNaCnkConstantA, fNaCnkMaterialSpeE,
             (void*)texture, texture ? texture->globalIndex : 0u, Ps2_tex_load_tp_cancel);
    pcCnkDiagLogColor("constant", &NaCnkConstantMaterial);
    pcCnkDiagLogColor("diffuse_material", &NaCnkDiffuseMaterial);
    pcCnkDiagLogColor("specular_material", &NaCnkSpeculaMaterial);
    pcCnkDiagLogColor("ambient_material", &NaCnkAmbientMaterial);
    pcCnkDiagLogColor("ambient_function_em", &NaCnkAmbientFunctionEm);
    pcCnkDiagLogColor("ambient_function_sm", &NaCnkAmbientFunctionSm);
    if (lighting == NULL) {
        pcCnkLog("CNK_LIGHTING phase=%s missing=1", phase);
        return;
    }
    pcCnkLog("CNK_LIGHTING phase=%s ptr=%p max=%d light_top=%p diffuse_ptr=%p specular_ptr=%p ambient_ptr=%p",
             phase, (void*)lighting, lighting->lLightMax, (void*)lighting->pLightTop,
             (void*)lighting->pDiffuse, (void*)lighting->pSpecula, (void*)lighting->pAmbient);
    pcCnkDiagLogColor("lighting_diffuse", lighting->pDiffuse);
    pcCnkDiagLogColor("lighting_specular", lighting->pSpecula);
    pcCnkDiagLogColor("lighting_ambient", lighting->pAmbient);
    light_count = lighting->lLightMax;
    if (light_count < 0) light_count = 0;
    if (light_count > 6) light_count = 6; /* backing arrays in this PS2 CNK implementation contain at most six lights */
    for (i = 0; i < light_count && lighting->pLightTop != NULL; i++) {
        const CNK_LIGHT* light = &lighting->pLightTop[i];
        pcCnkLog("CNK_LIGHT phase=%s index=%d state=0x%08X mode=%u "
                 "world=(%.9g,%.9g,%.9g) transformed=(%.9g,%.9g,%.9g) "
                 "color=(%.9g,%.9g,%.9g) intensity=%.9g near_rr=%.9g far_rr=%.9g",
                 phase, i, light->ulState, light->ulMode,
                 light->fWx, light->fWy, light->fWz, light->fCx, light->fCy, light->fCz,
                 light->fR, light->fG, light->fB, light->fI, light->fNearRR, light->fFarRR);
    }
    if (lighting->lLightMax > 6)
        pcCnkLog("CNK_LIGHT_WARNING phase=%s requested_count=%d logged_count=6 backing_array_max=6",
                 phase, lighting->lLightMax);
}

/*unsigned int njCnkConvTest; - unused*/
extern void VU0_CALCPOINT() __attribute__((section(".vutext")));
extern void VU0_CALCPOINT_END() __attribute__((section(".vutext")));
extern void VU0_CALCPOINT_INIT() __attribute__((section(".vutext")));

// 100% matching!
void	njInit3D( NJS_VERTEX_BUF *vbuf, Int vn )
{
    pNaCnkVerBufTop = (VU1_STRIP_BUF*)vbuf; 
    
    iNaCnkVerBufMax = vn; 
    pc_cnk_diag_buffer_generation++;
    if (pcCnkLogActive())
        pcCnkLog("VLIST_BUFFER generation=%" PRIu64 " ptr=%p capacity_vertices=%d stride=%zu total_bytes=%zu",
                 (uint64_t)pc_cnk_diag_buffer_generation, (void*)pNaCnkVerBufTop,
                 iNaCnkVerBufMax, sizeof(VU1_STRIP_BUF), (size_t)(vn > 0 ? vn : 0) * sizeof(VU1_STRIP_BUF));
    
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
        pcCnkDiagObject("EASY_DRAW", model);
    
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
        pcCnkDiagObject("EASY_MULTI_DRAW", model);
    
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
    CHUNK_HEAD* pc_chunk_start;
    CHUNK_HEAD* pc_chunk_next;
    unsigned int pc_chunk_index;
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
    if (pcCnkLogActive()) pcCnkDiagModelBegin(pModel);
    
    if (ulNaCnkFlagModelClip != 0) 
    {
        temp = pModel->r;
        
        if (0 < temp) 
        {
            njCalcPoint(NULL, &pModel->center, &Center);
            
            if ((Center.z + temp) < _fNaViwClipNear) 
            {
                pcCnkDiagModelEnd("model_frustum_near");
                return 0;
            }
            
            if (_fNaViwClipFar < (Center.z - temp))
            {
                pcCnkDiagModelEnd("model_frustum_far");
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
                    pcCnkDiagModelEnd("model_frustum_horizontal");
                    return 0;
                }
            }
            
            fSY = Center.y * fZ;
            
            if ((fSY + fRH) < -fNaViwHalfH) 
            {
                pcCnkDiagModelEnd("model_frustum_bottom");
                return 0;
            }
            
            if (fNaViwHalfH < (fSY - fRH)) 
            {
                pcCnkDiagModelEnd("model_frustum_top");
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
        }
        
        pc_chunk_start = pCnk;
        pcCnkDiagLogRenderState("VLIST_BEFORE", 0, pc_chunk_start);
        pc_chunk_next = pCnkFuncTbl[pCnk->ucType](pCnk);
        pcCnkDiagDumpChunk("VLIST", 0, pc_chunk_start, pc_chunk_next);
        pcCnkDiagLogRenderState("VLIST_AFTER", 0, pc_chunk_start);
        if (profile_cnk)
        {
            profile_vlist_ms = pcGameProfileNowMs() - profile_t0;
            pcGameProfileRecordCnkType(profile_scope, profile_vlist_type, 0, profile_vlist_ms);
        }
    }
    
    njPopMatrixEx();
    
    if ((modelclipflag != 0) && (Vu0ClipFlag != 0)) 
    {
        if (profile_cnk)
            pcGameProfileRecordCnk(profile_scope, profile_vlist_ms, 0.0, 1, 0);
        pcCnkDiagModelEnd("model_clip_vu0_reject");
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
        pc_chunk_index = 0;
        while (pCnk->ucType != 0xFF) 
        {
            if (profile_cnk)
            {
                profile_plist_type = pCnk->ucType;
                profile_chunk_t0 = pcGameProfileNowMs();
            }
            pc_chunk_start = pCnk;
            pcCnkDiagLogRenderState("PLIST_BEFORE", pc_chunk_index, pc_chunk_start);
            pc_chunk_next = pCnkFuncTbl[pCnk->ucType](pCnk);
            pcCnkDiagDumpChunk("PLIST", pc_chunk_index, pc_chunk_start, pc_chunk_next);
            pcCnkDiagLogRenderState("PLIST_AFTER", pc_chunk_index, pc_chunk_start);
            pCnk = pc_chunk_next;
            pc_chunk_index++;
            if (profile_cnk)
            {
                profile_plist_chunks++;
                pcGameProfileRecordCnkType(profile_scope, profile_plist_type, 1,
                                             pcGameProfileNowMs() - profile_chunk_t0);
            }
        }
    }
    
    if (pcCnkLogActive() && pModel->plist != NULL)
        pcCnkLog("PLIST_END model=%" PRIu64 " chunks=%u marker_type=0x%02X marker_bits=0x%02X marker_size16=%u",
                 (uint64_t)pc_cnk_diag_current_model, pc_chunk_index,
                 pCnk->ucType, pCnk->ucHeadBits, (unsigned)pCnk->usSize);
    if (profile_cnk)
    {
        if (profile_plist_chunks != 0)
            profile_plist_ms = pcGameProfileNowMs() - profile_t0;
        pcGameProfileRecordCnk(profile_scope, profile_vlist_ms, profile_plist_ms,
                               1, profile_plist_chunks);
    }
    pcCnkDiagModelEnd("drawn");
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
    CHUNK_HEAD* pc_chunk_start;
    CHUNK_HEAD* pc_chunk_next;
    float temp, temp2, temp3; // not from the debugging symbols

    if (pcCnkLogActive()) pcCnkDiagModelBegin(pModel);
    if (ulNaCnkFlagModelClip != 0) 
    {
        temp = pModel->r;
        
        if (0 < temp) 
        {
            njCalcPoint(NULL, &pModel->center, &Center);

            temp3 = Center.z;
            
            printf("POS = %f\n", temp3);
            
            if ((temp3 + temp) < _fNaViwClipNear) 
            {
                pcCnkDiagModelEnd("mod_model_frustum_near");
                return 0;
            }
            
            if (_fNaViwClipFar < (temp3 - temp))
            {
                pcCnkDiagModelEnd("mod_model_frustum_far");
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
                    pcCnkDiagModelEnd("mod_model_frustum_horizontal");
                    return 0;
                }
            }
            
            fSY = Center.y * fZ;
            
            if ((fSY + fRH) < -fNaViwHalfH) 
            {
                pcCnkDiagModelEnd("mod_model_frustum_bottom");
                return 0;
            }
            
            if (fNaViwHalfH < (fSY - fRH)) 
            {
                pcCnkDiagModelEnd("mod_model_frustum_top");
                return 0;
            }
        }
    }
    
    njPushMatrixEx();
    
    pCnk = (CHUNK_HEAD*)pModel->vlist;
    
    if (pModel->vlist != NULL)
    {
        pc_chunk_start = (CHUNK_HEAD*)pModel->vlist;
        pcCnkDiagLogRenderState("MOD_VLIST_BEFORE", 0, pc_chunk_start);
        pc_chunk_next = njCnkCvVMod(pc_chunk_start);
        pcCnkDiagDumpChunk("MOD_VLIST", 0, pc_chunk_start, pc_chunk_next);
        pcCnkDiagLogRenderState("MOD_VLIST_AFTER", 0, pc_chunk_start);
    }

    njPopMatrixEx();
    
    if (pModel->plist != NULL) 
    {
        pc_chunk_start = (CHUNK_HEAD*)pModel->plist;
        pcCnkDiagLogRenderState("MOD_PLIST_BEFORE", 0, pc_chunk_start);
        pc_chunk_next = njCnkCoP3(pc_chunk_start);
        pcCnkDiagDumpChunk("MOD_PLIST", 0, pc_chunk_start, pc_chunk_next);
        pcCnkDiagLogRenderState("MOD_PLIST_AFTER", 0, pc_chunk_start);
    }
    
    pcCnkDiagModelEnd("mod_drawn");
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
        printf("'Texture Flip' Exist in 'CNK-DATA' !!\n");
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
    const float* pcDiagInput;
    VU1_STRIP_BUF* pcDiagOutput;
    unsigned int pcDiagCount, pcDiagStart;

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
    pcDiagInput = fpCnk;
    pcDiagOutput = pBuffer;
    pcDiagCount = ulIndex;
    pcDiagStart = *(unsigned short*)&pCnk[1];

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

    if (pcCnkLogActive()) {
        unsigned int diag_i;
        for (diag_i = 0; diag_i < pcDiagCount; diag_i++) {
            const float* src = pcDiagInput + diag_i * 6u;
            const VU1_STRIP_BUF* dst = &pcDiagOutput[diag_i];
            const float nx = (fR00 * src[3]) + (fR10 * src[4]) + (fR20 * src[5]);
            const float ny = (fR01 * src[3]) + (fR11 * src[4]) + (fR21 * src[5]);
            const float nz = (fR02 * src[3]) + (fR12 * src[4]) + (fR22 * src[5]);
            pcCnkLog("VLIST_VERTEX model=%" PRIu64 " format=CV_VN chunk_vertex=%u vbuf_index=%u local_pos=(%.9g,%.9g,%.9g) local_normal=(%.9g,%.9g,%.9g) "
                     "transformed_pos=(%.9g,%.9g,%.9g) transformed_normal_replay=(%.9g,%.9g,%.9g) native_fNz=%.9g "
                     "screen=(%.9g,%.9g) iz=%.9g fog=%.9g lighting=(%.9g,%.9g,%.9g) pre_plist_u_v=(%.9g,%.9g) [not-written-by-CV_VN]",
                     (uint64_t)pc_cnk_diag_current_model, diag_i, pcDiagStart + diag_i,
                     src[0], src[1], src[2], src[3], src[4], src[5],
                     dst->fVx, dst->fVy, dst->fVz, nx, ny, nz, dst->fNz,
                     dst->fSx, dst->fSy, dst->fIz, dst->fFog, dst->fIr, dst->fIg, dst->fIb,
                     dst->fU, dst->fV);
        }
    }

    return (CHUNK_HEAD*)fpCnk;
}

// 98.11% matching
CHUNK_HEAD* njCnkCvVnPs2(CHUNK_HEAD* pCnk)
{
    VU1_STRIP_BUF* pBuffer;
    unsigned int ulIndex;
    float* fpCnk;
    float v[11][4];
    CNK_LIGHT* lp;
    unsigned int tmp;
    PcCalcPointCtx ctx;
    uint32_t clip = 0;
    int n, i;
    const float* pcDiagInput;
    VU1_STRIP_BUF* pcDiagOutput;
    unsigned int pcDiagStart;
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
    pcDiagInput = fpCnk;
    pcDiagOutput = pBuffer;
    pcDiagStart = *(unsigned short*)&pCnk[0];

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
        if (pcCnkLogActive()) {
            for (i = 0; i < n; i++) {
                const float* src = pcDiagInput + i * 8;
                const VU1_STRIP_BUF* dst = &pcDiagOutput[i];
                pcCnkLog("VLIST_VERTEX model=%" PRIu64 " format=CV_VN_PS2 chunk_vertex=%d vbuf_index=%u raw_position4=(%.9g,%.9g,%.9g,%.9g) raw_normal4=(%.9g,%.9g,%.9g,%.9g) "
                         "vu1_pos=(%.9g,%.9g,%.9g) fog=%.9g screen=(%.9g,%.9g) iz=%.9g native_fNz=%.9g lighting=(%.9g,%.9g,%.9g)",
                         (uint64_t)pc_cnk_diag_current_model, i, pcDiagStart + (unsigned)i,
                         src[0], src[1], src[2], src[3], src[4], src[5], src[6], src[7],
                         dst->fVx, dst->fVy, dst->fVz, dst->fFog, dst->fSx, dst->fSy, dst->fIz, dst->fNz,
                         dst->fIr, dst->fIg, dst->fIb);
            }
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
    const float* pcDiagInput;
    VU1_STRIP_BUF* pcDiagOutput;
    unsigned int pcDiagCount, pcDiagStart;

    pBuffer = &pNaCnkVerBufTop[((unsigned short*)&pCnk[1])[0]];
    
    ulIndex = ((unsigned short*)&pCnk[1])[1];
    
    fpCnk = &((float*)&pCnk[1])[1];
    pcDiagInput = fpCnk;
    pcDiagOutput = pBuffer;
    pcDiagCount = ulIndex;
    pcDiagStart = ((unsigned short*)&pCnk[1])[0];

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

    if (pcCnkLogActive()) {
        unsigned int diag_i;
        for (diag_i = 0; diag_i < pcDiagCount; diag_i++) {
            const float* src = pcDiagInput + diag_i * 3u;
            const VU1_STRIP_BUF* dst = &pcDiagOutput[diag_i];
            pcCnkLog("VLIST_VERTEX model=%" PRIu64 " format=CV_VMOD chunk_vertex=%u vbuf_index=%u local_pos=(%.9g,%.9g,%.9g) "
                     "transformed_pos=(%.9g,%.9g,%.9g) screen=(%.9g,%.9g) iz=%.9g fog=%.9g shadow_z=%u normals=NOT_PROVIDED",
                     (uint64_t)pc_cnk_diag_current_model, diag_i, pcDiagStart + diag_i,
                     src[0], src[1], src[2], dst->fVx, dst->fVy, dst->fVz,
                     dst->fSx, dst->fSy, dst->fIz, dst->fFog, (unsigned)Ps2_shadow_z);
        }
    }
    return (CHUNK_HEAD*)fpCnk;
}

// 100% matching! 
CHUNK_HEAD* njCnkCoP3(CHUNK_HEAD* pCnk)
{
    unsigned short* uspCnk;
    VU1_STRIP_BUF* pV0;    
    VU1_STRIP_BUF* pV1;     
    VU1_STRIP_BUF* pV2;     
    CNK_PRIM_BUF* pP;       
    unsigned short usNext;  
    unsigned short usPoly;  
    float fNormal;          
    unsigned int pcPolyIndex;
    unsigned short pcIndex0, pcIndex1, pcIndex2;
    unsigned short pcExtra0, pcExtra1, pcExtra2;
    void *dp; // not from the debugging symbols

    uspCnk = (unsigned short*)&pCnk[1];
    
    usNext = (*uspCnk >> 14) & 0x3;
    usPoly = *uspCnk & 0x3FFF;
    pcPolyIndex = 0;
    if (pcCnkLogActive())
        pcCnkLog("POLYLIST_BEGIN model=%" PRIu64 " stage=CO_P3 primitive_count=%u usNext=%u raw_header=0x%04X clip_face=%d",
                 (uint64_t)pc_cnk_diag_current_model, (unsigned)usPoly, (unsigned)usNext,
                 (unsigned)*uspCnk, lCnkModClipFace);

    uspCnk++;

    if (usPoly != 0) 
    {
        do 
        {
            pP = (CNK_PRIM_BUF*)NaCnkStrBufTop;

            pcIndex0 = *uspCnk++;
            pV0 = &pNaCnkVerBufTop[pcIndex0];
            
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

            pcIndex1 = *uspCnk++;
            pV1 = &pNaCnkVerBufTop[pcIndex1];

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

            pcIndex2 = *uspCnk++;
            pV2 = &pNaCnkVerBufTop[pcIndex2];
            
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
            
            fNormal = ((pV1->fSx - pV2->fSx) * (pV0->fSy - pV2->fSy)) - ((pV0->fSx - pV2->fSx) * (pV1->fSy - pV2->fSy));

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

            if (pcCnkLogActive()) {
                pcCnkDiagLogTriangle("CO_P3", 0, pcPolyIndex, pcIndex0, pcIndex1, pcIndex2, pV0, pV1, pV2);
                pcExtra0 = (usNext > 0) ? uspCnk[0] : 0;
                pcExtra1 = (usNext > 1) ? uspCnk[1] : 0;
                pcExtra2 = (usNext > 2) ? uspCnk[2] : 0;
                pcCnkLog("CNK_FACE_LIST model=%" PRIu64 " stage=CO_P3 polygon=%u indices=(%u,%u,%u) raw_area_expression=%.9g clip_face=%d kick=%u "
                         "screen=(%.9g,%.9g)(%.9g,%.9g)(%.9g,%.9g) "
                         "prim2_q=%.9g prim2_rgba=(%.9g,%.9g,%.9g,%.9g) prim2_xyzf=(%.9g,%.9g,%.9g,%.9g) "
                         "skip_count=%u skip_words=(0x%04X,0x%04X,0x%04X)",
                         (uint64_t)pc_cnk_diag_current_model, pcPolyIndex, pcIndex0, pcIndex1, pcIndex2,
                         fNormal, lCnkModClipFace, pP[-1].ulKick,
                         pV0->fSx, pV0->fSy, pV1->fSx, pV1->fSy, pV2->fSx, pV2->fSy,
                         pP[-1].fQ, pP[-1].fR, pP[-1].fG, pP[-1].fB, pP[-1].fA,
                         pP[-1].fX, pP[-1].fY, pP[-1].fZ, pP[-1].fF,
                         (unsigned)usNext, pcExtra0, pcExtra1, pcExtra2);
            }
            pcPolyIndex++;
            uspCnk += usNext;

            Ps2AddPrim3DMod(PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE) | PC_PRIM_ABE | PC_PRIM_CTXT, dp = NaCnkStrBufTop, 3);

            usPoly--;
        } while (usPoly != 0);
    }

    Ps2_shadow_fog = pV2->fFog;
    if (pcCnkLogActive())
        pcCnkLog("POLYLIST_END model=%" PRIu64 " stage=CO_P3 polygons=%u next_offset=%td",
                 (uint64_t)pc_cnk_diag_current_model, pcPolyIndex,
                 (const unsigned char*)uspCnk - (const unsigned char*)pCnk);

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
    unsigned short pcIdx[64]; int pcN;
    unsigned short pcRawLen, pcSourceIndex, pcPrev0, pcPrev1;
    unsigned int pcStripNo, pcStreamIndex;
    unsigned short pcExtra0, pcExtra1, pcExtra2;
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
    
    if (ulNaCnkFlagConstMaterial != 0) 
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
    pcStripNo = 0;
    
    usNext = (*uspCnk >> 14) & 0x3;
    
    usStrip = *uspCnk & 0x3FFF;
    
    uspCnk++; 
    
    for ( ; usStrip; usStrip--, pcStripNo++)
    {
        pS = NaCnkStrBufTop;
        pcRawLen = *uspCnk;
        usClip = pcRawLen & 0x8000; 
        
        usCnt = usMax = usClip ? ~pcRawLen + 1 : pcRawLen;
        pcStreamIndex = 0;
        if (pcCnkLogActive())
            pcCnkLog("STRIP_BEGIN model=%" PRIu64 " stage=CS strip=%u raw_length_word=0x%04X signed_raw_length=%d bit15=%u decoded_vertex_count=%u usNext=%u chunk_headbits=0x%02X draw_mode=%d colorcalc=%u ulType=0x%" PRIx64 " single_route=%d trans_single_route=%d",
                     (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcRawLen, (int)(int16_t)pcRawLen, (unsigned)(pcRawLen >> 15),
                     (unsigned)usMax, (unsigned)usNext, (unsigned)pCnk->ucHeadBits,
                     (int)((ulMode & 0x18) | ulCnkCurrentDrawMode), (unsigned)usColorCalc2, (uint64_t)ulType,
                     pVu1Func == vu1DrawTriangleStripOpaqueSingle, pVu1Func == vu1DrawTriangleStripTransSingle);
        
        uspCnk++;
        
        pcN = 0;
        pcSourceIndex = *uspCnk;
        pcIdx[pcN++] = pcSourceIndex;
        pV = &pNaCnkVerBufTop[pcSourceIndex];

        uspCnk++;
        
        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 
        if (pcCnkLogActive()) pcCnkDiagLogVuVertex("CS", pcStripNo, 0, pcStreamIndex, pcSourceIndex, 0, 0, pS);
        pcStreamIndex++;
        pcPrev0 = pcSourceIndex;
        pS++;
        
        pcSourceIndex = *uspCnk;
        pcIdx[pcN++] = pcSourceIndex;
        pV = &pNaCnkVerBufTop[pcSourceIndex];

        uspCnk++;
        
        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 
        if (pcCnkLogActive()) pcCnkDiagLogVuVertex("CS", pcStripNo, 0, pcStreamIndex, pcSourceIndex, 0, 0, pS);
        pcStreamIndex++;
        pcPrev1 = pcSourceIndex;
        pS++;
        
        for (usCnt = usMax - 2; usCnt; usCnt--) 
        {
            pcSourceIndex = *uspCnk;
            if (pcN < 64) pcIdx[pcN++] = pcSourceIndex;
            pV = &pNaCnkVerBufTop[pcSourceIndex];

            uspCnk++;
            
            *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
            *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
            *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 
            if (pcCnkLogActive()) {
                pcExtra0 = (usNext > 0) ? uspCnk[0] : 0;
                pcExtra1 = (usNext > 1) ? uspCnk[1] : 0;
                pcExtra2 = (usNext > 2) ? uspCnk[2] : 0;
                pcCnkLog("STRIP_INDEX model=%" PRIu64 " stage=CS strip=%u stream=%u source_index=%u skip_count=%u skip_words=(0x%04X,0x%04X,0x%04X)",
                         (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcStreamIndex,
                         pcSourceIndex, (unsigned)usNext, pcExtra0, pcExtra1, pcExtra2);
                pcCnkDiagLogVuVertex("CS", pcStripNo, 0, pcStreamIndex, pcSourceIndex, 0, 0, pS);
                if (pcStreamIndex & 1u)
                    pcCnkDiagLogTriangle("CS", pcStripNo, pcStreamIndex - 2u, pcPrev1, pcPrev0, pcSourceIndex,
                                         &NaCnkStrBufTop[pcStreamIndex - 1u], &NaCnkStrBufTop[pcStreamIndex - 2u], &NaCnkStrBufTop[pcStreamIndex]);
                else
                    pcCnkDiagLogTriangle("CS", pcStripNo, pcStreamIndex - 2u, pcPrev0, pcPrev1, pcSourceIndex,
                                         &NaCnkStrBufTop[pcStreamIndex - 2u], &NaCnkStrBufTop[pcStreamIndex - 1u], &NaCnkStrBufTop[pcStreamIndex]);
            }
            pcPrev0 = pcPrev1;
            pcPrev1 = pcSourceIndex;
            pcStreamIndex++;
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
        if (pcCnkLogActive())
            pcCnkLog("STRIP_END model=%" PRIu64 " stage=CS strip=%u emitted_vertices=%u triangles=%u raw_length_word=0x%04X signed_raw_length=%d bit15=%u usNext=%u",
                     (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcStreamIndex,
                     pcStreamIndex >= 2 ? pcStreamIndex - 2u : 0u, pcRawLen, (int)(int16_t)pcRawLen, (unsigned)(pcRawLen >> 15), (unsigned)usNext);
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
    unsigned int pcStripNo, pcPassNo, pcPassVertex, pcPassBase;
    unsigned short pcRawLen, pcSourceIndex, pcRawU, pcRawV;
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
    
    if (ulNaCnkFlagConstMaterial != 0)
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
    pcStripNo = 0;
    
    usStrip = *uspCnk++ & 0x3FFF;
    
    {
        for (; usStrip; usStrip--, pcStripNo++)
        {
            pS = NaCnkStrBufTop;
            pcRawLen = *uspCnk;
            usClip = pcRawLen & 0x8000; 
            
            usNum = (usClip != 0) ? ~pcRawLen + 1 : pcRawLen;
            pcPassNo = 0;
            if (pcCnkLogActive())
                pcCnkLog("STRIP_BEGIN model=%" PRIu64 " stage=CS_UVH strip=%u raw_length_word=0x%04X signed_raw_length=%d bit15=%u decoded_vertex_count=%u flags=0x%02X ulType=0x%" PRIx64 " colorcalc=%u",
                         (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcRawLen,
                         (int)(int16_t)pcRawLen, (unsigned)(pcRawLen >> 15), (unsigned)usNum, (unsigned)ucFlag, (uint64_t)ulType, (unsigned)usColorCalc);
            
            uspCnk++;
            
            sExit = 0;
            
            while (TRUE) 
            {
                unsigned int cflag;
                pcPassBase = pcPassNo * 58u;
                pcPassVertex = 0;
                pcPassNo++;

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
                        pcSourceIndex = *uspCnk++;
                        pcRawU = *uspCnk++;
                        pcRawV = *uspCnk++;
                        pV = &pNaCnkVerBufTop[pcSourceIndex];
                    
                        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx;
                        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx;
                        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr;
                    
                        pS->fU = 0.0009775171f * pcRawU;
                        pS->fV = 0.0009775171f * pcRawV;
                        if (pcCnkLogActive()) {
                            pcCnkLog("STRIP_INDEX model=%" PRIu64 " stage=CS_UVH strip=%u pass=%u local=%u logical_stream=%u source_index=%u raw_uv=(0x%04X,0x%04X) decoded_uv=(%.9g,%.9g)",
                                     (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo - 1u,
                                     pcPassVertex, pcPassBase + pcPassVertex, pcSourceIndex, pcRawU, pcRawV, pS->fU, pS->fV);
                            pcCnkDiagLogVuVertex("CS_UVH", pcStripNo, pcPassNo - 1u,
                                                 pcPassBase + pcPassVertex, pcSourceIndex, pcRawU, pcRawV, pS);
                        }
                        pcPassVertex++;
                    
                        cflag &= _CVV(&pV->fVx);
                    }
                    pcVuRoundLeave(pc_csr);
                }
                if (pcCnkLogActive())
                    pcCnkLog("STRIP_PASS model=%" PRIu64 " stage=CS_UVH strip=%u pass=%u pass_base=%u pass_vertices=%u overlap_prefix=%u submitted=%d remaining_after_pass=%u",
                             (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo - 1u,
                             pcPassBase, pcPassVertex, pcPassNo > 1u ? 2u : 0u, cflag == 0, (unsigned)usNum);
             
                PC_CNK_COUNT(usMax, cflag != 0);
                if (cflag == 0)
                {
                    unsigned short pcSubmitMode = (unsigned short)(usClip | usColorCalc);
                    /* Experimento acotado a CS_UVH enviado por la ruta opaca doble. */
                    if (pVu1Func == vu1DrawTriangleStripOpaqueDouble)
                        pcSubmitMode |= PC_VU1_MODE_CNK_UVH_CULL_TEST;
                    if (pcCnkLogActive() && (pcSubmitMode & PC_VU1_MODE_CNK_UVH_CULL_TEST))
                        pcCnkLog("STRIP_BACKEND model=%" PRIu64 " stage=CS_UVH strip=%u pass=%u winding_test=1 winding_reverse=%u decoded_vertices=%u",
                                 (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo - 1u,
                                 (unsigned)((pcSubmitMode >> 15) & 1u), (unsigned)usMax);
                    pVu1Func(ulType, (VU1_STRIP_BUF*)ulpP, usMax, pcSubmitMode);
                }
               
                if (sExit == 0) 
                {
                    if (pcCnkLogActive()) pcCnkLog("STRIP_CONTINUE model=%" PRIu64 " stage=CS_UVH strip=%u next_pass=%u rewind_words=6 (two UV vertices repeated)", (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo);
                    uspCnk -= 6; 
                } 
                else 
                {
                    break;
                }
            }
            if (pcCnkLogActive())
                pcCnkLog("STRIP_END model=%" PRIu64 " stage=CS_UVH strip=%u passes=%u decoded_vertices=%u raw_length_word=0x%04X signed_raw_length=%d bit15=%u",
                         (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo,
                         pcPassBase + pcPassVertex, pcRawLen, (int)(int16_t)pcRawLen, (unsigned)(pcRawLen >> 15));
        }
    }
    
    return (CHUNK_HEAD*)uspCnk;
}

// 99.22% matching
CHUNK_HEAD* njCnkCsUvn(CHUNK_HEAD* pCnk)
{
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
    unsigned int pcStripNo, pcPassNo, pcPassVertex, pcPassBase;
    unsigned short pcRawLen, pcSourceIndex, pcRawU, pcRawV;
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
    
    if (ulNaCnkFlagConstMaterial != 0)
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
    pcStripNo = 0;
    
    usStrip = *uspCnk++ & 0x3FFF;
    
    {
        for (; usStrip; usStrip--, pcStripNo++)
        {
            pS = NaCnkStrBufTop;
            pcRawLen = *uspCnk;
            usClip = pcRawLen & 0x8000; 
            
            usNum = (usClip != 0) ? ~pcRawLen + 1 : pcRawLen;
            pcPassNo = 0;
            if (pcCnkLogActive())
                pcCnkLog("STRIP_BEGIN model=%" PRIu64 " stage=CS_UVN strip=%u raw_length_word=0x%04X signed_raw_length=%d bit15=%u decoded_vertex_count=%u flags=0x%02X ulType=0x%" PRIx64 " colorcalc=%u",
                         (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcRawLen,
                         (int)(int16_t)pcRawLen, (unsigned)(pcRawLen >> 15), (unsigned)usNum, (unsigned)ucFlag, (uint64_t)ulType, (unsigned)usColorCalc);
            
            uspCnk++;
            
            sExit = 0;
            
            while (TRUE) 
            {
                unsigned int cflag;
                pcPassBase = pcPassNo * 58u;
                pcPassVertex = 0;
                pcPassNo++;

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
                        pcSourceIndex = *uspCnk++;
                        pcRawU = *uspCnk++;
                        pcRawV = *uspCnk++;
                        pV = &pNaCnkVerBufTop[pcSourceIndex];
                    
                        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx;
                        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx;
                        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr;
                    
                        pS->fU = 0.003921569f * pcRawU;
                        pS->fV = 0.003921569f * pcRawV;
                        if (pcCnkLogActive()) {
                            pcCnkLog("STRIP_INDEX model=%" PRIu64 " stage=CS_UVN strip=%u pass=%u local=%u logical_stream=%u source_index=%u raw_uv=(0x%04X,0x%04X) decoded_uv=(%.9g,%.9g)",
                                     (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo - 1u,
                                     pcPassVertex, pcPassBase + pcPassVertex, pcSourceIndex, pcRawU, pcRawV, pS->fU, pS->fV);
                            pcCnkDiagLogVuVertex("CS_UVN", pcStripNo, pcPassNo - 1u,
                                                 pcPassBase + pcPassVertex, pcSourceIndex, pcRawU, pcRawV, pS);
                        }
                        pcPassVertex++;
                    
                        cflag &= _CVV(&pV->fVx);
                    }
                    pcVuRoundLeave(pc_csr);
                }
                if (pcCnkLogActive())
                    pcCnkLog("STRIP_PASS model=%" PRIu64 " stage=CS_UVN strip=%u pass=%u pass_base=%u pass_vertices=%u overlap_prefix=%u submitted=%d remaining_after_pass=%u",
                             (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo - 1u,
                             pcPassBase, pcPassVertex, pcPassNo > 1u ? 2u : 0u, cflag == 0, (unsigned)usNum);
             
                PC_CNK_COUNT(usMax, cflag != 0);
                if (cflag == 0) 
                {
                    pVu1Func(ulType, (VU1_STRIP_BUF*)ulpP, usMax, usClip | usColorCalc);
                }
               
                if (sExit == 0) 
                {
                    if (pcCnkLogActive()) pcCnkLog("STRIP_CONTINUE model=%" PRIu64 " stage=CS_UVN strip=%u next_pass=%u rewind_words=6 (two UV vertices repeated)", (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo);
                    uspCnk -= 6; 
                } 
                else 
                {
                    break;
                }
            }
            if (pcCnkLogActive())
                pcCnkLog("STRIP_END model=%" PRIu64 " stage=CS_UVN strip=%u passes=%u decoded_vertices=%u raw_length_word=0x%04X signed_raw_length=%d bit15=%u",
                         (uint64_t)pc_cnk_diag_current_model, pcStripNo, pcPassNo,
                         pcPassBase + pcPassVertex, pcRawLen, (int)(int16_t)pcRawLen, (unsigned)(pcRawLen >> 15));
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
        pcCnkDiagObject("EASY_MULTI_DRAW_I", pObject);
    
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
