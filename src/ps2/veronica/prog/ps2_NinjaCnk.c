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

typedef struct { float x,y,z,nx,ny,nz; unsigned int generation; unsigned char cpu_lighting_pending; } PcCnkSourceVertex;
static PcCnkSourceVertex* pc_cnk_source_vertices;
static int pc_cnk_source_capacity;
static unsigned int pc_cnk_generation;
static int pc_cnk_raw_supported;
static int pc_cnk_native_mode=-1;
static int pc_cnk_gpu_lighting=-1;
extern void (*pColorCalcFuncTbl[11])(VU1_STRIP_BUF*,VU1_PRIM_BUF*);
extern int pcIniGetInt(const char* key,int def);
extern void pcLog(const char* fmt,...);
extern CNK_LIGHTING* pNaCnkCrntLighting;
static int pcCnkGpuLightingEnabled(void)
{
    if(pc_cnk_gpu_lighting<0) {
        pc_cnk_gpu_lighting=pcIniGetInt("cnk_gpu_lighting",1)!=0;
        pcLog("CNK renderer: GPU VU1 lighting=%d",pc_cnk_gpu_lighting);
    }
    return pc_cnk_gpu_lighting;
}
static int pcCnkNativeEnabled(void)
{
    if(pc_cnk_native_mode<0) {
        pc_cnk_native_mode=pcIniGetInt("cnk_native_renderer",1)!=0;
        pcLog("CNK renderer: geometry-first OpenGL path=%d",pc_cnk_native_mode);
    }
    return pc_cnk_native_mode;
}
static int pcCnkSubmitNativeStrip(const VU1_STRIP_BUF* lit,const unsigned short* indices,const float (*uv)[2],
                                  unsigned int count,unsigned int color_mode,unsigned long prim,
                                  void (*draw_fn)(unsigned long,VU1_STRIP_BUF*,unsigned short,unsigned short))
{
    PcModelVertex source_vertices[200];
    PcModelVertex triangles[594];
    PcModelDrawState state;
    unsigned int i,triangle_count=0,cm=color_mode&0xFu;
    const int single_sided=(draw_fn==vu1DrawTriangleStripOpaqueSingle ||
                            draw_fn==vu1DrawTriangleStripTransSingle);
    if(!pcCnkNativeEnabled()||!pc_cnk_raw_supported||!pc_cnk_source_vertices||!lit||!indices||
       count<3||count>200||!pNaMatMatrixStuckPtr||!pNaCnkCrntLighting||cm>10) return 0;

    /* The legacy submission path inserts ABE draws into the GS order-table queue. This first
     * geometry path has no equivalent model queue yet, so keep transparent and per-triangle-OT
     * strips on the compatibility renderer instead of drawing them in the wrong order. */
    if((prim&PC_PRIM_ABE) || draw_fn==vu1DrawTriangleStripTransDoubleI) return 0;

    /* Keep source positions/normals in model-local space. With cnk_gpu_lighting=1 the
     * model vertex shader evaluates the active CNK lights and VU1 color mode; with it disabled,
     * the verified CPU color function remains available for A/B comparison.
     * The original Single path does NOT cull by winding: it kicks a triangle only when all three
     * transformed normal-Z values are positive. Reproduce that per-triangle rule before OpenGL. */
    memset(&state,0,sizeof(state));
    state.lighting_enabled=pcCnkGpuLightingEnabled();
    state.color_mode=(int)cm;
    state.diffuse[0]=vu1Diffuse.fR; state.diffuse[1]=vu1Diffuse.fG; state.diffuse[2]=vu1Diffuse.fB;
    state.ambient[0]=vu1Ambient.fR; state.ambient[1]=vu1Ambient.fG; state.ambient[2]=vu1Ambient.fB;
    state.specular[0]=vu1Specula.fR; state.specular[1]=vu1Specula.fG; state.specular[2]=vu1Specula.fB;
    state.alpha_ratio=fVu1AlphaRatio;
    state.light_count=pNaCnkCrntLighting->lLightMax;
    if(state.light_count<0) state.light_count=0;
    if(state.light_count>PC_MODEL_MAX_LIGHTS) state.light_count=PC_MODEL_MAX_LIGHTS;
    if(!pNaCnkCrntLighting->pLightTop) state.light_count=0;
    for(i=0;i<(unsigned int)state.light_count;i++) {
        const CNK_LIGHT* light=&pNaCnkCrntLighting->pLightTop[i];
        PcModelLight* dst=&state.lights[i];
        dst->position_mode[0]=light->fCx; dst->position_mode[1]=light->fCy;
        dst->position_mode[2]=light->fCz; dst->position_mode[3]=(float)light->ulMode;
        dst->color_intensity[0]=light->fR; dst->color_intensity[1]=light->fG;
        dst->color_intensity[2]=light->fB; dst->color_intensity[3]=light->fI;
        dst->range_enabled[0]=light->fNearRR; dst->range_enabled[1]=light->fFarRR;
        dst->range_enabled[2]=light->ulState!=0?1.0f:0.0f; dst->range_enabled[3]=0.0f;
    }

    for(i=0;i<count;i++) {
        const unsigned int index=indices[i];
        const PcCnkSourceVertex* source;
        if(index>=(unsigned int)pc_cnk_source_capacity) return 0;
        source=&pc_cnk_source_vertices[index];
        if(source->generation!=pc_cnk_generation) return 0;
        source_vertices[i].x=source->x; source_vertices[i].y=source->y; source_vertices[i].z=source->z;
        source_vertices[i].nx=source->nx; source_vertices[i].ny=source->ny; source_vertices[i].nz=source->nz;
        source_vertices[i].u=uv?uv[i][0]:0.0f; source_vertices[i].v=uv?uv[i][1]:0.0f;
        if(state.lighting_enabled) {
            source_vertices[i].r=source_vertices[i].g=source_vertices[i].b=1.0f;
            source_vertices[i].a=1.0f;
        } else {
            VU1_PRIM_BUF color;
            memset(&color,0,sizeof(color));
            if(pColorCalcFuncTbl[cm]) pColorCalcFuncTbl[cm]((VU1_STRIP_BUF*)&lit[i],&color);
            source_vertices[i].r=fminf(fmaxf(color.fR/255.0f,0.0f),1.0f);
            source_vertices[i].g=fminf(fmaxf(color.fG/255.0f,0.0f),1.0f);
            source_vertices[i].b=fminf(fmaxf(color.fB/255.0f,0.0f),1.0f);
            source_vertices[i].a=fminf(fmaxf(color.fA/128.0f,0.0f),1.0f);
        }
        source_vertices[i].fog=fminf(fmaxf(lit[i].fFog/255.0f,0.0f),1.0f);
        source_vertices[i].source_alpha=lit[i].fA;
    }

    /* Expand the alternating strip into a triangle list. This also preserves the exact Single
     * normal test and means the OpenGL rasterizer never applies a second, unrelated culling rule. */
    for(i=2;i<count;i++) {
        if(single_sided && lit[i-2].fNz>0.0f && lit[i-1].fNz>0.0f && lit[i].fNz>0.0f)
            continue;
        if(i&1u) {
            triangles[triangle_count++]=source_vertices[i-1];
            triangles[triangle_count++]=source_vertices[i-2];
        } else {
            triangles[triangle_count++]=source_vertices[i-2];
            triangles[triangle_count++]=source_vertices[i-1];
        }
        triangles[triangle_count++]=source_vertices[i];
    }
    if(triangle_count==0) return 1;

    state.texture=pcRendererCurrentTexture();
    state.textured=(prim&PC_PRIM_TME)!=0;
    if(state.textured && state.texture==0) return 0;
    pcRendererCurrentTextureCombine(&state.texture_function,&state.texture_alpha);
    state.blend=(prim&PC_PRIM_ABE)!=0;
    state.fog=(prim&PC_PRIM_FGE)!=0;
    state.triangles=1;
    pcRendererDrawModelStrip(triangles,(int)triangle_count,(const float*)pNaMatMatrixStuckPtr[0],&state);
    return 1;
}

/* Restore legacy CPU lighting only when a strip cannot use the geometry-first GPU path.
 * Standard Vn vertices are cached in model-local space, so fallback can reproduce njCnkCvVn's
 * view-space light accumulation without paying that cost for native GPU-lit strips. */
static void pcCnkEnsureCpuLightingForFallback(VU1_STRIP_BUF* lit,const unsigned short* indices,unsigned int count)
{
    const float* m;
    unsigned int i;
    int light_count;
    const CNK_LIGHT* lights;
    if(!pcCnkGpuLightingEnabled()||!lit||!indices||!pc_cnk_source_vertices||
       !pNaCnkVerBufTop||!pNaMatMatrixStuckPtr||!pNaCnkCrntLighting) return;
    m=pNaMatMatrixStuckPtr[0];
    lights=pNaCnkCrntLighting->pLightTop;
    light_count=pNaCnkCrntLighting->lLightMax;
    for(i=0;i<count;i++) {
        const unsigned int index=indices[i];
        PcCnkSourceVertex* source;
        float vsx,vsy,vsz,nx,ny,nz,r=0.0f,g=0.0f,b=0.0f;
        int light;
        if(index>=(unsigned int)pc_cnk_source_capacity) continue;
        source=&pc_cnk_source_vertices[index];
        if(source->generation!=pc_cnk_generation) continue;

        if(source->cpu_lighting_pending) {
            vsx=m[12]+(m[0]*source->x)+(m[4]*source->y)+(m[8]*source->z);
            vsy=m[13]+(m[1]*source->x)+(m[5]*source->y)+(m[9]*source->z);
            vsz=m[14]+(m[2]*source->x)+(m[6]*source->y)+(m[10]*source->z);
            nx=(m[0]*source->nx)+(m[4]*source->ny)+(m[8]*source->nz);
            ny=(m[1]*source->nx)+(m[5]*source->ny)+(m[9]*source->nz);
            nz=(m[2]*source->nx)+(m[6]*source->ny)+(m[10]*source->nz);

            if(lights) for(light=0;light<light_count;light++) {
                const CNK_LIGHT* lp=&lights[light];
                float d;
                if(lp->ulState==0) continue;
                if(lp->ulMode==0) {
                    d=(nx*lp->fCx)+(ny*lp->fCy)+(nz*lp->fCz);
                    if(d<=0.0f) continue;
                    d*=lp->fI;
                } else {
                    float dx=lp->fCx-vsx,dy=lp->fCy-vsy,dz=lp->fCz-vsz;
                    float d2=(dx*dx)+(dy*dy)+(dz*dz);
                    float inv;
                    if(!(lp->fFarRR>d2)) continue;
                    inv=njInvertSqrt(d2);
                    dx*=inv; dy*=inv; dz*=inv;
                    d=(nx*dx)+(ny*dy)+(nz*dz);
                    if(d<=0.0f) continue;
                    if(lp->fNearRR<d2) d*=lp->fNearRR/d2;
                }
                r+=d*lp->fR;
                g+=d*lp->fG;
                b+=d*lp->fB;
            }

            /* Cache the recovered result in the vertex buffer so later fallback strips reuse it. */
            pNaCnkVerBufTop[index].fIr=r;
            pNaCnkVerBufTop[index].fIg=g;
            pNaCnkVerBufTop[index].fIb=b;
            source->cpu_lighting_pending=0;
        }

        /* Copy even when another occurrence of this index already restored its pending lighting.
         * Triangle strips can reuse an index multiple times within the same submission. */
        lit[i].fIr=pNaCnkVerBufTop[index].fIr;
        lit[i].fIg=pNaCnkVerBufTop[index].fIg;
        lit[i].fIb=pNaCnkVerBufTop[index].fIb;
    }
}

/* A different vertex decoder may overwrite a range of pNaCnkVerBufTop. Do not apply a
 * pending standard-Vn fallback calculation to vertices produced by that other decoder. */
static void pcCnkInvalidatePendingLighting(unsigned int base,unsigned int count)
{
    unsigned int i;
    if(!pc_cnk_source_vertices||base>=(unsigned int)pc_cnk_source_capacity) return;
    if(count>(unsigned int)pc_cnk_source_capacity-base) count=(unsigned int)pc_cnk_source_capacity-base;
    for(i=0;i<count;i++)
        pc_cnk_source_vertices[base+i].cpu_lighting_pending=0;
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
    if(vn>0 && pc_cnk_source_capacity!=vn) {
        PcCnkSourceVertex* grown=(PcCnkSourceVertex*)realloc(pc_cnk_source_vertices,(size_t)vn*sizeof(*grown));
        if(grown) { pc_cnk_source_vertices=grown; pc_cnk_source_capacity=vn; memset(grown,0,(size_t)vn*sizeof(*grown)); pc_cnk_generation=0; }
        else { pc_cnk_source_capacity=0; pc_cnk_raw_supported=0; }
    }
    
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
    
    if(++pc_cnk_generation==0) {
        if(pc_cnk_source_vertices && pc_cnk_source_capacity>0)
            memset(pc_cnk_source_vertices,0,(size_t)pc_cnk_source_capacity*sizeof(*pc_cnk_source_vertices));
        pc_cnk_generation=1;
    }
    pc_cnk_raw_supported=1;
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
            
            printf("POS = %f\n", temp3);
            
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

/* SSE2 transform/projection path for CNK vertex lists. With active lights it is
 * used only for directional-light sets; with lightCount=0 it also serves GPU-lit
 * geometry, preserving position/fog/normal-Z work without accumulating CPU lights. */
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

static unsigned int pcCnkCvVnTransformBatch(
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
    int skip_cpu_lighting = 0;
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

    /* Cache source-space geometry before the legacy VU working buffer transforms it. */
    if(pc_cnk_source_vertices && pc_cnk_source_capacity>0) {
        const unsigned short* header=(const unsigned short*)&pCnk[1];
        const unsigned int base=header[0], source_count=header[1];
        const float* source=&((const float*)&pCnk[1])[1];
        unsigned int k;
        if(base<=(unsigned int)pc_cnk_source_capacity && source_count<=(unsigned int)pc_cnk_source_capacity-base) {
            skip_cpu_lighting=pcCnkNativeEnabled()&&pcCnkGpuLightingEnabled();
            for(k=0;k<source_count;k++,source+=6) {
                PcCnkSourceVertex* dst=&pc_cnk_source_vertices[base+k];
                dst->x=source[0]; dst->y=source[1]; dst->z=source[2];
                dst->nx=source[3]; dst->ny=source[4]; dst->nz=source[5];
                dst->generation=pc_cnk_generation;
                dst->cpu_lighting_pending=(unsigned char)(skip_cpu_lighting!=0);
            }
        }
    }

    /* SIMD still fills position, projection, fog and normal-Z. Passing no lights avoids
     * the old CPU accumulation while preserving data used by clipping and Single culling. */
    if (ulIndex >= 8 && (skip_cpu_lighting || pcCnkCvVnDirectionalOnly(pLightTop, lLightMax)))
    {
        pcProcessed = pcCnkCvVnTransformBatch(fpCnk, pBuffer, ulIndex,
                                                pNaMatMatrixStuckPtr[0], _nj_screen_.dist,
                                                fNaViwAspectW, fNaViwAspectH,
                                                skip_cpu_lighting ? NULL : pLightTop,
                                                skip_cpu_lighting ? 0 : lLightMax);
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

        if (!skip_cpu_lighting) {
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
    pc_cnk_raw_supported=0; /* compressed VNX stream is not supported by this prototype */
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
    pcCnkInvalidatePendingLighting((unsigned int)(pBuffer-pNaCnkVerBufTop),ulIndex);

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
    pc_cnk_raw_supported=0; /* modifier/shadow geometry stays on the legacy path */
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
    pcCnkInvalidatePendingLighting((unsigned int)(pBuffer-pNaCnkVerBufTop),ulIndex);
    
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
    VU1_STRIP_BUF* pV2;     
    CNK_PRIM_BUF* pP;       
    unsigned short usNext;  
    unsigned short usPoly;  
    float fNormal;          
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

            uspCnk += usNext;

            Ps2AddPrim3DMod(PC_PRIM_SET_TOPOLOGY(PC_PRIM_TRIANGLE) | PC_PRIM_ABE | PC_PRIM_CTXT, dp = NaCnkStrBufTop, 3);

            usPoly--;
        } while (usPoly != 0);
    }

    Ps2_shadow_fog = pV2->fFog;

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
    unsigned short native_indices[200];
    unsigned int native_index_count;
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
    
    usNext = (*uspCnk >> 14) & 0x3;
    
    usStrip = *uspCnk & 0x3FFF;
    
    uspCnk++; 
    
    for ( ; usStrip; usStrip--)
    {
        pS = NaCnkStrBufTop;
        native_index_count = 0;
        
        usClip = *uspCnk & 0x8000; 
        
        usCnt = usMax = usClip ? ~*uspCnk + 1 : *uspCnk; 
        
        uspCnk++;
        
        pcN = 0; pcIdx[pcN++] = *uspCnk;
        native_indices[native_index_count++] = *uspCnk;
        pV = &pNaCnkVerBufTop[*uspCnk];

        uspCnk++;
        
        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 
        
        pS++;
        
        pcIdx[pcN++] = *uspCnk;
        native_indices[native_index_count++] = *uspCnk;
        pV = &pNaCnkVerBufTop[*uspCnk];

        uspCnk++;
        
        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx; 
        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx; 
        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr; 

        pS++;
        
        for (usCnt = usMax - 2; usCnt; usCnt--) 
        {
            if (pcN < 64) pcIdx[pcN++] = *uspCnk;
            native_indices[native_index_count++] = *uspCnk;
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
        if (!pcCnkSubmitNativeStrip(NaCnkStrBufTop,native_indices,NULL,usMax,usColorCalc2,ulType,pVu1Func)) {
            pcCnkEnsureCpuLightingForFallback(NaCnkStrBufTop,native_indices,usMax);
            pVu1Func(ulType,NaCnkStrBufTop,usMax,usClip|usColorCalc2);
        }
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
    unsigned short native_indices[60];
    float native_uv[60][2];
    unsigned int native_n;                                                                    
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
    
    usStrip = *uspCnk++ & 0x3FFF;
    
    {
        for (; usStrip; usStrip--)
        {
            pS = NaCnkStrBufTop;
        
            usClip = *uspCnk & 0x8000; 
            
            usNum = (usClip != 0) ? ~*uspCnk + 1 : *uspCnk; 
            
            uspCnk++;
            
            sExit = 0;
            
            while (TRUE) 
            {
                unsigned int cflag;

                cflag = 0x3F;
                native_n = 0;
                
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
                        {
                            unsigned short source_index=*uspCnk++;
                            pV=&pNaCnkVerBufTop[source_index];
                            native_indices[native_n]=source_index;
                        }
                    
                        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx;
                        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx;
                        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr;
                    
                        pS->fU = 0.0009775171f * *uspCnk++;
                        pS->fV = 0.0009775171f * *uspCnk++;
                        native_uv[native_n][0]=pS->fU;
                        native_uv[native_n][1]=pS->fV;
                        native_n++;
                    
                        cflag &= _CVV(&pV->fVx);
                    }
                    pcVuRoundLeave(pc_csr);
                }
             
                PC_CNK_COUNT(usMax, cflag != 0);
                if (!pcCnkSubmitNativeStrip(NaCnkStrBufTop,native_indices,native_uv,usMax,usColorCalc,ulType,pVu1Func)) {
                    if (cflag == 0) {
                        pcCnkEnsureCpuLightingForFallback(NaCnkStrBufTop,native_indices,usMax);
                        pVu1Func(ulType,(VU1_STRIP_BUF*)ulpP,usMax,usClip|usColorCalc);
                    }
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
    unsigned short native_indices[60];
    float native_uv[60][2];
    unsigned int native_n;                                                                    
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
    
    usStrip = *uspCnk++ & 0x3FFF;
    
    {
        for (; usStrip; usStrip--)
        {
            pS = NaCnkStrBufTop;
        
            usClip = *uspCnk & 0x8000; 
            
            usNum = (usClip != 0) ? ~*uspCnk + 1 : *uspCnk; 
            
            uspCnk++;
            
            sExit = 0;
            
            while (TRUE) 
            {
                unsigned int cflag;

                cflag = 0x3F;
                native_n = 0;
                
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
                        {
                            unsigned short source_index=*uspCnk++;
                            pV=&pNaCnkVerBufTop[source_index];
                            native_indices[native_n]=source_index;
                        }
                    
                        *(u_long128*)&pS->fVx = *(u_long128*)&pV->fVx;
                        *(u_long128*)&pS->fSx = *(u_long128*)&pV->fSx;
                        *(u_long128*)&pS->fIr = *(u_long128*)&pV->fIr;
                    
                        pS->fU = 0.003921569f * *uspCnk++;
                        pS->fV = 0.003921569f * *uspCnk++;
                        native_uv[native_n][0]=pS->fU;
                        native_uv[native_n][1]=pS->fV;
                        native_n++;
                    
                        cflag &= _CVV(&pV->fVx);
                    }
                    pcVuRoundLeave(pc_csr);
                }
             
                PC_CNK_COUNT(usMax, cflag != 0);
                if (!pcCnkSubmitNativeStrip(NaCnkStrBufTop,native_indices,native_uv,usMax,usColorCalc,ulType,pVu1Func)) {
                    if (cflag == 0) {
                        pcCnkEnsureCpuLightingForFallback(NaCnkStrBufTop,native_indices,usMax);
                        pVu1Func(ulType,(VU1_STRIP_BUF*)ulpP,usMax,usClip|usColorCalc);
                    }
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
