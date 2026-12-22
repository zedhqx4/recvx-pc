#include <string.h>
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
/* PC: numero del modelo que se esta dibujando (sube en cada njCnkDrawModelLocal/Mod). cnk_back_push_scope=1 lo usa para saber si una tira de espaldas
 * pertenece a un modelo que ya dibujo caras delanteras (cara interior de una pieza de doble capa) o es una lamina suelta (puerta vista por detras). */
static unsigned int pcCnkModelSerial;

int njCnkDrawModelLocal(NJS_CNK_MODEL* pModel) 
{
    pcCnkModelSerial++;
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
    pcCnkModelSerial++;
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

/* PC diag (F8): todas las tiras (las de 4 vertices con sus normales: cuadros de rejillas, barras, etc.). Dice que funcion dibuja la tira (Single = con culling por
 * normal en el VU1, Double = las dos caras), el modo de dibujo global y la bandera 0x10 de la cabecera, mas las coordenadas GS del
 * primer vertice para cruzarlas con "native draw #N: ... v0=(x,y)". No cambia nada de lo que se dibuja. */
extern float fVu1OffsetX, fVu1OffsetY;
/* PC opt-in (INI cnk_backcull=N, defecto 0): N=1: las tiras opacas SIN la bandera 0x10 (doble cara) del modelo se dibujan con la variante Single aunque el modo
 * de dibujo global pida Double (njCnkEasy*DrawModel/Object, modos 0 y 1, que usan casi todos los cuartos). Single es la misma funcion del
 * juego: descarta un triangulo cuando fNz > 0 en sus tres vertices (bit ADC), igual que haria con los modos 2 y 3. La PS2 y la Dreamcast
 * dibujan esas caras traseras (el modo de culling del juego es "ninguno"), asi que esto es una desviacion deliberada: quita la cara trasera
 * de piezas como la rejilla del submarino (cuadro #176, nz = +0.67 en sus 4 vertices, que con z_quant=1 empata con la delantera y deja
 * una linea clara). Las translucidas no se tocan, y con N=1 tampoco las que traen la bandera 0x10.
 * N=2 (prueba): ademas las opacas CON la bandera 0x10. Esas el modelo las declara de doble cara, asi que una lamina fina vista solo por detras
 * (cortina, rejilla de un solo plano) dejaria de verse; es solo para comprobar si los puntos claros del borde de piezas como la pantalla de
 * una lampara vienen de sus caras traseras (la cara interior brillante asomando por la silueta o por una grieta entre triangulos). */
typedef void (*PcCnkStripFn)(unsigned long, VU1_STRIP_BUF*, unsigned short, unsigned short);
static PcCnkStripFn pcCnkBackCull(PcCnkStripFn f, unsigned head)
{
    extern int pcIniGetInt(const char* key, int def);
    static int enabled = -1;
    static unsigned int swapped;
    if (enabled < 0) {
        enabled = pcIniGetInt("cnk_backcull", 0);
        if (enabled < 0) enabled = 0;
        if (enabled > 5) enabled = 5;
        if (enabled == 1) pcLog("cnk_backcull=1: tiras opacas sin bandera de doble cara usan Single (descartan caras traseras por normal)");
        if (enabled == 2) pcLog("cnk_backcull=2: TODAS las tiras opacas usan Single (tambien las de doble cara 0x10; descartan caras traseras por normal)");
        if (enabled == 3) pcLog("cnk_backcull=3: como 1, y las tiras de doble cara 0x10 solo si miran de espaldas por completo Y tienen una gemela delantera");
    }
    if (enabled && enabled <= 3 && f == vu1DrawTriangleStripOpaqueDouble && (enabled >= 2 || !(head & 0x10))) {
        if (++swapped <= 3 || (swapped % 100000) == 0) pcLog("cnk_backcull: tira opaca Double -> Single (head=0x%02x, total %u)", head, swapped);
        return vu1DrawTriangleStripOpaqueSingle;
    }
    return f;
}

/* Rectangulo (en coordenadas de pantalla GS, sin el offset) que cubren todos los vertices de la tira. Devuelve 0 si algun vertice no es
 * finito o cae muy fuera de pantalla (tiras recortadas por el volumen de vista), para no decidir nada con ellas. */
static int pcCnkStripBBox(const VU1_STRIP_BUF* s, int n, float* b)
{
    int i;
    b[0] = b[1] = 1e30f;
    b[2] = b[3] = -1e30f;
    for (i = 0; i < n; i++) {
        float x = s[i].fSx, y = s[i].fSy;
        if (!(x > -4000.0f && x < 4000.0f && y > -4000.0f && y < 4000.0f)) return 0;
        if (x < b[0]) b[0] = x;
        if (y < b[1]) b[1] = y;
        if (x > b[2]) b[2] = x;
        if (y > b[3]) b[3] = y;
    }
    return 1;
}

/* Cuenta los triangulos de la tira con el criterio de Single: "trasero" = fNz > 0 en los tres vertices, "delantero" = fNz <= 0 en los tres. */
static void pcCnkStripFacing(const VU1_STRIP_BUF* s, int n, int* back, int* front)
{
    int t;
    *back = *front = 0;
    for (t = 0; t + 2 < n; t++) {
        int nb = (s[t].fNz > 0.0f) + (s[t + 1].fNz > 0.0f) + (s[t + 2].fNz > 0.0f);
        if (nb == 3) (*back)++;
        else if (nb == 0) (*front)++;
    }
}

/* Interseccion sobre union de dos rectangulos [x0,y0,x1,y1]. */
static float pcCnkBoxIoU(const float* a, const float* b)
{
    float ix = (a[2] < b[2] ? a[2] : b[2]) - (a[0] > b[0] ? a[0] : b[0]);
    float iy = (a[3] < b[3] ? a[3] : b[3]) - (a[1] > b[1] ? a[1] : b[1]);
    float inter, uni;
    if (ix <= 0.0f || iy <= 0.0f) return 0.0f;
    inter = ix * iy;
    uni = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter;
    return uni > 0.0f ? inter / uni : 0.0f;
}

/* PC opt-in (INI cnk_backcull=3). Las tiras opacas CON la bandera 0x10 (doble cara) se decidian a ciegas: con N=1 se dibujaban siempre por las
 * dos caras (quedan los puntos claros de la silueta de piezas como la pantalla de la lampara) y con N=2 se descartaban siempre que miraran de
 * espaldas (quedan huecos en laminas de una sola capa vistas por detras). Aqui se mira cada tira: si TODOS sus triangulos miran de espaldas
 * y entre las 8 tiras anteriores hay una "gemela" (mayormente delantera, con un rectangulo en pantalla casi igual, IoU >= 0.6), la tira es la
 * cara interior de una pieza de doble capa y se dibuja con Single (se descarta). Sin gemela se deja como esta (Double). La gemela tiene que
 * dibujarse antes; si se dibuja despues no se detecta y la tira se dibuja como siempre. Devuelve la funcion con la que dibujar ESTA tira. */
static PcCnkStripFn pcCnkTwinCull(PcCnkStripFn f, unsigned head, const VU1_STRIP_BUF* s, int n)
{
    extern int pcIniGetInt(const char* key, int def);
    enum { RING = 8 };
    static int level = -1;
    static struct { float bb[4]; int tris, front; } ring[RING];
    static int ring_pos, ring_cnt;
    static unsigned int culled, kept;
    float bb[4];
    int back, front, valid, k, twin = -1;
    float best = 0.0f;

    if (level < 0) level = pcIniGetInt("cnk_backcull", 0);
    if (level != 3 || n < 3) return f;
    if (f != vu1DrawTriangleStripOpaqueDouble && f != vu1DrawTriangleStripOpaqueSingle) return f;   /* solo opacas */
    valid = pcCnkStripBBox(s, n, bb);
    pcCnkStripFacing(s, n, &back, &front);
    if (valid && (head & 0x10) && back == n - 2) {                      /* doble cara declarada y 100% de espaldas */
        for (k = 0; k < ring_cnt; k++) {
            float iou = pcCnkBoxIoU(bb, ring[k].bb);
            if (ring[k].tris > 0 && ring[k].front * 2 >= ring[k].tris && iou >= 0.6f && iou > best) { best = iou; twin = k; }
        }
        if (twin >= 0) {
            if (++culled <= 3 || pcRendererBurstDiag()) {
                static int logged;
                if (logged < 400) { logged++; pcLog("cnk_backcull=3: tira trasera 0x%02x n=%d bb=(%.0f,%.0f,%.0f,%.0f) con gemela delantera IoU=%.2f -> Single (total %u)", head, n, bb[0], bb[1], bb[2], bb[3], best, culled); }
            }
            f = vu1DrawTriangleStripOpaqueSingle;
        } else if (pcRendererBurstDiag()) {
            static int logged;
            if (logged < 400) { logged++; pcLog("cnk_backcull=3: tira trasera 0x%02x n=%d bb=(%.0f,%.0f,%.0f,%.0f) SIN gemela -> Double (total %u)", head, n, bb[0], bb[1], bb[2], bb[3], ++kept); }
        }
    }
    if (valid) {                                                        /* esta tira entra en el anillo para las siguientes */
        ring[ring_pos].bb[0] = bb[0]; ring[ring_pos].bb[1] = bb[1]; ring[ring_pos].bb[2] = bb[2]; ring[ring_pos].bb[3] = bb[3];
        ring[ring_pos].tris = n - 2;
        ring[ring_pos].front = front;
        ring_pos = (ring_pos + 1) % RING;
        if (ring_cnt < RING) ring_cnt++;
    }
    return f;
}

/* PC opt-in (INI cnk_backcull=4 o 5): culling por ORIENTACION hecho por OpenGL, como el hardware de la Dreamcast, en vez de descartar triangulos
 * por la normal de sus vertices (lo que hace Single, el sustituto por software que la PS2 necesita porque no tiene culling de hardware).
 * La tira llega ENTERA al renderizador (funcion Double, sin ADC por normales) y la GPU descarta los triangulos cuyo giro en pantalla es el "trasero".
 *   4: solo tiras opacas SIN la bandera 0x10 (las que el modelo no declara de doble cara).
 *   5: todas las tiras opacas (equivale a descartar siempre las traseras; puede dejar huecos en laminas de una capa).
 * Que giro es el "trasero" no se supone: se APRENDE. Por cada triangulo con las tres normales claramente de frente (nz < -0.2) o de espaldas
 * (nz > 0.2) se compara con su orientacion en pantalla (corregida por la paridad de la tira); cuando hay suficientes triangulos decisivos y el
 * acuerdo es >= 85 % se fija la convencion y desde entonces se activa el culling. Se aprende por separado para las tiras con el bit de signo
 * de la longitud (usClip = giro invertido en Ninja) y sin el. Mientras no haya convencion firme la tira se dibuja con su funcion original. */
extern int pcCnkCullMode;    /* definidas en ps2_dummy.c */
extern int pcCnkCullCount;
extern int pcCnkDepthPush;

/* Plan de dibujo de la tira actual (lo rellena pcCnkHwCull, lo ejecuta pcCnkDrawStrip): hasta dos pasadas, cada una con su modo de culling y su
 * desplazamiento de profundidad. npass = 0: dibujar como siempre. */
static int pcCnkPlanN, pcCnkPlanMode[2], pcCnkPlanPush[2];

static PcCnkStripFn pcCnkHwCull(PcCnkStripFn f, unsigned head, unsigned rev, const VU1_STRIP_BUF* s, int n)
{
    extern int pcIniGetInt(const char* key, int def);
    static int level = -1, push = 0, scope = 0, exact = 0;
    static unsigned int vtx_hash[8192], vtx_stamp[8192];   /* vertices (posicion en vista) de las caras delanteras del modelo actual */
    static unsigned int front_serial;           /* ultimo modelo en el que se dibujo una tira con triangulos delanteros */
    static int conv[2];                         /* 0 = sin decidir, +1 / -1 = convencion firme, 2 = no concluyente */
    static unsigned int total[2];               /* triangulos decisivos acumulados */
    static long score[2];                       /* +1 por triangulo cuyo giro coincide con "area>0 = delantero", -1 si no */
    static unsigned int culled_strips;
    int t, r = rev ? 1 : 0;
    const unsigned need[2] = { 3000u, 300u };

    pcCnkPlanN = 0;
    if (level < 0) {
        level = pcIniGetInt("cnk_backcull", 0);
        push = pcIniGetInt("cnk_back_push", 0);
        if (push < 0) push = 0;
        scope = pcIniGetInt("cnk_back_push_scope", 0);
        exact = pcIniGetInt("cnk_back_exact", 0) != 0;
        if (level >= 4) pcLog("cnk_backcull=%d: culling por orientacion (GL) %s; la convencion de giro se aprende de las normales", level,
                              level == 4 ? "en tiras opacas sin bandera 0x10" : "en todas las tiras opacas");
        if (push > 0 && level < 4 && !exact) pcLog("cnk_back_push=%d: los triangulos de espaldas (por giro, convencion aprendida de las normales) se alejan %.2f pasos de Z16; sin culling (scope=%d)", push, push / 100.0f, scope);
        if (exact && level < 4) pcLog("cnk_back_exact=1: los triangulos de espaldas (por giro, convencion aprendida de las normales) escriben la profundidad SIN cuantizar a Z16; sin culling (scope=%d)", scope);
    }
    if ((level < 4 && push <= 0 && !exact) || n < 3) return f;
    if (f != vu1DrawTriangleStripOpaqueSingle && f != vu1DrawTriangleStripOpaqueDouble) return f;

    /* aprendizaje (con todas las tiras opacas, tambien las de doble cara: la relacion normal <-> giro es la misma) */
    if (conv[r] == 0) {
        for (t = 0; t + 2 < n; t++) {
            float x0 = s[t].fSx, y0 = s[t].fSy, x1 = s[t + 1].fSx, y1 = s[t + 1].fSy, x2 = s[t + 2].fSx, y2 = s[t + 2].fSy;
            float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
            int front = s[t].fNz < -0.2f && s[t + 1].fNz < -0.2f && s[t + 2].fNz < -0.2f;
            int back = s[t].fNz > 0.2f && s[t + 1].fNz > 0.2f && s[t + 2].fNz > 0.2f;
            if (!(front || back) || area == 0.0f || !(area > -1e7f && area < 1e7f)) continue;
            if (t & 1) area = -area;            /* paridad de la tira */
            score[r] += ((area > 0.0f) == (front != 0)) ? 1 : -1;
            total[r]++;
        }
        if (total[r] >= need[r]) {
            float agree = 0.5f + 0.5f * (float)(score[r] < 0 ? -score[r] : score[r]) / (float)total[r];
            conv[r] = agree >= 0.85f ? (score[r] >= 0 ? 1 : -1) : 2;
            pcLog("cnk_backcull: convencion de giro (bit de signo=%d): %s, %u triangulos decisivos, acuerdo %.1f %% (%s)", r,
                  conv[r] == 2 ? "NO concluyente, sin culling" : (conv[r] > 0 ? "area>0 = delantero" : "area<0 = delantero"),
                  total[r], 100.0f * agree, conv[r] == 2 ? "se dejan las tiras como estan" : "convencion activa");
        }
    }
    if (conv[r] != 1 && conv[r] != -1) return f;                  /* sin convencion firme: funcion original */
    if (level == 4 && (head & 0x10)) return f;     /* tira de doble cara declarada por el modelo */

    /* Area>0 = delantero => las traseras tienen area<0 en coordenadas del juego. El eje Y de GL esta invertido, asi que esas son las de giro
     * antihorario en GL (las que GL considera "delanteras"): hay que descartar GL_FRONT (modo 2). Con la convencion contraria, GL_BACK (modo 1). */
    if (level < 4) {
        /* cnk_back_push: sin culling. Se cuentan los triangulos por giro (paridad corregida) y, si hay de espaldas, se dibujan aparte con la
         * profundidad desplazada; la pasada de los delanteros va sin desplazar. Una tira sin ninguno de espaldas se dibuja como siempre. */
        int nb = 0, nf = 0, paired = 0, pv = exact ? -1 : push;
        static unsigned char cls[4096];                 /* 1 = delantero, 2 = de espaldas, 0 = degenerado, por triangulo */
        const int track = n - 2 <= 4096;
        for (t = 0; t + 2 < n; t++) {
            float x0 = s[t].fSx, y0 = s[t].fSy, x1 = s[t + 1].fSx, y1 = s[t + 1].fSy, x2 = s[t + 2].fSx, y2 = s[t + 2].fSy;
            float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
            int c = 0;
            if (area != 0.0f && area > -1e7f && area < 1e7f) {
                if (t & 1) area = -area;
                c = ((area > 0.0f) == (conv[r] > 0)) ? 1 : 2;
                if (c == 1) nf++; else nb++;
            }
            if (track) cls[t] = (unsigned char)c;
        }
        if (nf > 0) front_serial = pcCnkModelSerial;
        if (scope == 2 && track) {
            /* vertices compartidos: los vertices (posicion en vista, bits exactos) de las caras delanteras de este modelo van a una tabla; una cara de
             * espaldas esta "emparejada" si alguno de los suyos ya esta en ella (borde comun con una cara delantera: la cara interior de una pieza de
             * doble capa). Una lamina suelta no comparte vertices con las delanteras de su modelo. */
            int k;
            for (t = 0; t + 2 < n; t++) if (cls[t] == 1) for (k = 0; k < 3; k++) {
                unsigned int a, b, c2, h;
                memcpy(&a, &s[t + k].fVx, 4); memcpy(&b, &s[t + k].fVy, 4); memcpy(&c2, &s[t + k].fVz, 4);
                h = (a * 2654435761u) ^ (b * 2246822519u) ^ (c2 * 3266489917u); h ^= h >> 15; if (h == 0) h = 1;
                vtx_hash[h & 8191] = h; vtx_stamp[h & 8191] = pcCnkModelSerial;
            }
            for (t = 0; t + 2 < n && !paired; t++) if (cls[t] == 2) for (k = 0; k < 3; k++) {
                unsigned int a, b, c2, h;
                memcpy(&a, &s[t + k].fVx, 4); memcpy(&b, &s[t + k].fVy, 4); memcpy(&c2, &s[t + k].fVz, 4);
                h = (a * 2654435761u) ^ (b * 2246822519u) ^ (c2 * 3266489917u); h ^= h >> 15; if (h == 0) h = 1;
                if (vtx_stamp[h & 8191] == pcCnkModelSerial && vtx_hash[h & 8191] == h) { paired = 1; break; }
            }
        }
        if (nb == 0) return f;
        if (scope == 1 && front_serial != pcCnkModelSerial) return f;     /* lamina suelta: sin delanteras en este modelo, no hay empate que perder */
        if (scope == 2 && !paired) return f;                              /* sin vertices comunes con una cara delantera del modelo */
        pcCnkCullCount = n;
        if (nf == 0) { pcCnkPlanN = 1; pcCnkPlanMode[0] = 0; pcCnkPlanPush[0] = pv; }
        else {
            pcCnkPlanN = 2;
            pcCnkPlanMode[0] = conv[r] > 0 ? 2 : 1; pcCnkPlanPush[0] = 0;       /* delanteros: se descartan los de espaldas */
            pcCnkPlanMode[1] = conv[r] > 0 ? 1 : 2; pcCnkPlanPush[1] = pv;      /* de espaldas: se descartan los delanteros */
        }
        if (++culled_strips <= 3 || (culled_strips % 200000) == 0) pcLog("cnk_back_push: tira n=%d delanteros=%d de_espaldas=%d (head=0x%02x, bit de signo=%d, total %u)", n, nf, nb, head, r, culled_strips);
        return vu1DrawTriangleStripOpaqueDouble;
    }
    pcCnkPlanN = 1; pcCnkPlanMode[0] = conv[r] > 0 ? 2 : 1; pcCnkPlanPush[0] = 0;
    pcCnkCullMode = pcCnkPlanMode[0];
    pcCnkCullCount = n;
    if (++culled_strips <= 3 || (culled_strips % 200000) == 0) pcLog("cnk_backcull: tira con culling GL modo %d (head=0x%02x, bit de signo=%d, total %u)", pcCnkCullMode, head, r, culled_strips);
    return vu1DrawTriangleStripOpaqueDouble;
}

/* Dibuja una tira: aplica la regla de gemela (nivel 3) o el culling por orientacion (niveles 4/5) y restablece el estado despues. */
static void pcCnkDrawStrip(PcCnkStripFn f, unsigned head, unsigned rev, VU1_STRIP_BUF* s, unsigned short n, unsigned long ulType, unsigned short mode)
{
    f = pcCnkTwinCull(f, head, s, n);
    f = pcCnkHwCull(f, head, rev, s, n);
    if (pcCnkPlanN > 0) {
        int k;
        for (k = 0; k < pcCnkPlanN; k++) {
            pcCnkCullMode = pcCnkPlanMode[k];
            pcCnkDepthPush = pcCnkPlanPush[k];
            f(ulType, s, n, mode);
        }
    } else
        f(ulType, s, n, mode);
    pcCnkPlanN = 0;
    pcCnkCullMode = 0;
    pcCnkCullCount = 0;
    pcCnkDepthPush = 0;
}

/* Giro de los triangulos de una tira contra sus normales (para saber POR QUE el giro y las normales no coinciden siempre). Area con signo en
 * pantalla, corregida por la paridad de la tira (el triangulo impar de una tira tiene el giro invertido por construccion):
 *   p/m  = triangulos con area > 0 / < 0 (todos, sin mirar normales): si la tira tiene giro uniforme, uno de los dos es 0.
 *   fp/fm = triangulos "delanteros" por normal (nz < -0.2 en los tres) con area > 0 / < 0.
 *   bp/bm = triangulos "traseros" por normal (nz > 0.2 en los tres) con area > 0 / < 0.
 * Con un modelo coherente solo estan llenos fp+bm o fm+bp (segun el bit de signo). Los otros dos son el desacuerdo. */
static void pcCnkWindingCounts(const VU1_STRIP_BUF* s, int n, int* c)
{
    int t;
    for (t = 0; t < 6; t++) c[t] = 0;
    for (t = 0; t + 2 < n; t++) {
        float x0 = s[t].fSx, y0 = s[t].fSy, x1 = s[t + 1].fSx, y1 = s[t + 1].fSy, x2 = s[t + 2].fSx, y2 = s[t + 2].fSy;
        float a = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        int fr = s[t].fNz < -0.2f && s[t + 1].fNz < -0.2f && s[t + 2].fNz < -0.2f;
        int bk = s[t].fNz > 0.2f && s[t + 1].fNz > 0.2f && s[t + 2].fNz > 0.2f;
        if (a == 0.0f || !(a > -1e7f && a < 1e7f)) continue;
        if (t & 1) a = -a;
        c[a > 0.0f ? 0 : 1]++;
        if (fr) c[a > 0.0f ? 2 : 3]++;
        if (bk) c[a > 0.0f ? 4 : 5]++;
    }
}

/* Diagnostico de "caras que desaparecen": para cada tira cuenta los triangulos traseros segun la
 * convencion de la especificacion (bit 15 = 0 -> delantero con area<0; bit 15 = 1 -> area>0) y,
 * entre ellos, cuantos tienen algun vertice fuera de la ventana de render (768x672 del port) o con
 * profundidad inversa/cero. Si el culling por giro quitara caras "por un vertice fuera de pantalla",
 * esas tiras aparecerian aqui con off>0 o behind>0. Solo se escribe cuando hay algo que mirar. */
static void pcCnkCullDiag(const char* fn, unsigned head, unsigned rev, const VU1_STRIP_BUF* s, int n)
{
    static int logged;
    int t, back = 0, back_off = 0, back_behind = 0, front = 0;
    float izmin = 1e30f, izmax = -1e30f, vzmin = 1e30f, vzmax = -1e30f;
    if (n < 3 || logged >= 3000) return;
    for (t = 0; t + 2 < n; t++) {
        float x0 = s[t].fSx, y0 = s[t].fSy, x1 = s[t + 1].fSx, y1 = s[t + 1].fSy, x2 = s[t + 2].fSx, y2 = s[t + 2].fSy;
        float a = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        int k, off = 0, behind = 0, isback;
        if (a == 0.0f || !(a > -1e7f && a < 1e7f)) continue;
        if (t & 1) a = -a;
        isback = rev ? (a < 0.0f) : (a > 0.0f);
        if (!isback) { front++; continue; }
        back++;
        for (k = 0; k < 3; k++) {
            float gx = fVu1OffsetX + s[t + k].fSx, gy = fVu1OffsetY + s[t + k].fSy;
            if (gx < 1664.0f || gx > 2432.0f || gy < 1712.0f || gy > 2384.0f) off = 1;
            if (!(s[t + k].fIz > 0.0f)) behind = 1;
        }
        back_off += off;
        back_behind += behind;
    }
    for (t = 0; t < n; t++) {
        if (s[t].fIz < izmin) izmin = s[t].fIz;
        if (s[t].fIz > izmax) izmax = s[t].fIz;
        if (s[t].fVz < vzmin) vzmin = s[t].fVz;
        if (s[t].fVz > vzmax) vzmax = s[t].fVz;
    }
    if (back == 0 || (back_off == 0 && back_behind == 0)) return;
    logged++;
    pcLog("cnkc %s: n=%d head=0x%02x db=%d rev=%u back=%d front=%d back_off=%d back_behind=%d iz=[%.5g,%.5g] vz=[%.5g,%.5g] s0=(%.1f,%.1f)",
          fn, n, head, (head & 0x10) != 0, rev, back, front, back_off, back_behind, izmin, izmax, vzmin, vzmax,
          fVu1OffsetX + s[0].fSx, fVu1OffsetY + s[0].fSy);
}

static void pcCnkStrDiag(const char* fn, unsigned head, unsigned rev, int single_op, int single_tr, int trans_double, const VU1_STRIP_BUF* s, int n)
{
    int wc[6];
    pcCnkWindingCounts(s, n, wc);
    static int logged4, loggedn;
    if (n < 3 || !pcRendererBurstDiag()) return;
    pcCnkCullDiag(fn, head, rev, s, n);
    if (n == 4) {
        if (logged4 >= 4000) return;
        logged4++;
        float bb4[4];
        if (!pcCnkStripBBox(s, 4, bb4)) bb4[0] = bb4[1] = bb4[2] = bb4[3] = 0.0f;
        pcLog("cnk4 %s: modo=%d head=0x%02x db=%d single_op=%d single_tr=%d trans_double=%d s0=(%.1f,%.1f) nz=(%.3f,%.3f,%.3f,%.3f) sN=(%.1f,%.1f) bb=(%.0f,%.0f,%.0f,%.0f) rev=%u wnd=p%d,m%d,fp%d,fm%d,bp%d,bm%d",
              fn, (int)ulCnkCurrentDrawMode, head, (head & 0x10) != 0, single_op, single_tr, trans_double,
              fVu1OffsetX + s[0].fSx, fVu1OffsetY + s[0].fSy, s[0].fNz, s[1].fNz, s[2].fNz, s[3].fNz,
              fVu1OffsetX + s[3].fSx, fVu1OffsetY + s[3].fSy, bb4[0], bb4[1], bb4[2], bb4[3],
              rev, wc[0], wc[1], wc[2], wc[3], wc[4], wc[5]);
    } else {
        /* Resto de tiras: sin las normales una a una, solo cuantos triangulos son "traseros" (fNz > 0 en sus tres vertices, el criterio de
         * Single) y cuantos "delanteros" (fNz <= 0 en los tres); el resto son mixtos. s0/sN sirven para cruzar con "native draw #N". */
        int back, front;
        float bbn[4];
        if (loggedn >= 16000) return;
        loggedn++;
        pcCnkStripFacing(s, n, &back, &front);
        if (!pcCnkStripBBox(s, n, bbn)) bbn[0] = bbn[1] = bbn[2] = bbn[3] = 0.0f;
        pcLog("cnks %s: n=%d tris=%d traseros=%d delanteros=%d modo=%d head=0x%02x db=%d single_op=%d single_tr=%d trans_double=%d s0=(%.1f,%.1f) sN=(%.1f,%.1f) bb=(%.0f,%.0f,%.0f,%.0f) rev=%u wnd=p%d,m%d,fp%d,fm%d,bp%d,bm%d",
              fn, n, n - 2, back, front, (int)ulCnkCurrentDrawMode, head, (head & 0x10) != 0, single_op, single_tr, trans_double,
              fVu1OffsetX + s[0].fSx, fVu1OffsetY + s[0].fSy, fVu1OffsetX + s[n - 1].fSx, fVu1OffsetY + s[n - 1].fSy,
              bbn[0], bbn[1], bbn[2], bbn[3], rev, wc[0], wc[1], wc[2], wc[3], wc[4], wc[5]);
    }
}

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
    pVu1Func = pcCnkBackCull(pVu1Func, (unsigned)ulMode);
    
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
            if (pcN < 64) pcIdx[pcN++] = *uspCnk;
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
        pcCnkStrDiag("Cs", (unsigned)ulMode, usClip != 0, pVu1Func == vu1DrawTriangleStripOpaqueSingle, pVu1Func == vu1DrawTriangleStripTransSingle,
                     pVu1Func == vu1DrawTriangleStripTransDouble, NaCnkStrBufTop, usMax);
        pcCnkDrawStrip(pVu1Func, (unsigned)ulMode, usClip != 0, NaCnkStrBufTop, usMax, ulType, usClip | usColorCalc2);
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
    pVu1Func = pcCnkBackCull(pVu1Func, (unsigned)ucFlag);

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
                    pcCnkStrDiag("CsUV", (unsigned)ucFlag, usClip != 0, pVu1Func == vu1DrawTriangleStripOpaqueSingle, pVu1Func == vu1DrawTriangleStripTransSingle,
                                 pVu1Func == vu1DrawTriangleStripTransDouble, (const VU1_STRIP_BUF*)ulpP, usMax);
                    pcCnkDrawStrip(pVu1Func, (unsigned)ucFlag, usClip != 0, (VU1_STRIP_BUF*)ulpP, usMax, ulType, usClip | usColorCalc);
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
    pVu1Func = pcCnkBackCull(pVu1Func, (unsigned)ucFlag);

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
                    pcCnkStrDiag("CsUV", (unsigned)ucFlag, usClip != 0, pVu1Func == vu1DrawTriangleStripOpaqueSingle, pVu1Func == vu1DrawTriangleStripTransSingle,
                                 pVu1Func == vu1DrawTriangleStripTransDouble, (const VU1_STRIP_BUF*)ulpP, usMax);
                    pcCnkDrawStrip(pVu1Func, (unsigned)ucFlag, usClip != 0, (VU1_STRIP_BUF*)ulpP, usMax, ulType, usClip | usColorCalc);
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
