#include "../../../ps2/veronica/prog/binfunc.h"

#if defined(PC_ABI_LP64)

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * The PS2 resource files contain 32-bit relative addresses. They are not
 * native pointers on an LP64 host, and the SDK structs containing them have
 * different sizes on x86-64. Keep explicit wire layouts here and build native
 * runtime views for the structures consumed by Katana/the game.
 */
typedef struct
{
    uint32_t evalflags;
    uint32_t model;
    float pos[3];
    Angle ang[3];
    float scl[3];
    uint32_t child;
    uint32_t sibling;
} PcNjsCnkObject32;

typedef struct
{
    uint32_t vlist;
    uint32_t plist;
    NJS_POINT3 center;
    Float r;
} PcNjsCnkModel32;

typedef struct
{
    uint32_t points;
    uint32_t normals;
    int32_t nbPoint;
    uint32_t meshsets;
    uint32_t mats;
    uint16_t nbMeshset;
    uint16_t nbMat;
    NJS_POINT3 center;
    Float r;
} PcNjsModel32;

typedef struct
{
    uint16_t type_matId;
    uint16_t nbMesh;
    uint32_t meshes;
    uint32_t attrs;
    uint32_t normals;
    uint32_t vertcolor;
    uint32_t vertuv;
} PcNjsMeshset32;

typedef struct
{
    uint32_t textures;
    uint32_t nbTexture;
} PcNjsTexlist32;

typedef struct
{
    uint32_t filename;
    uint32_t attr;
    uint32_t texaddr;
} PcNjsTexname32;

typedef struct
{
    uint32_t mdata;
    uint32_t nbFrame;
    uint16_t type;
    uint16_t inp_fn;
} PcNjsMotion32;

typedef struct
{
    uint32_t p[2];
} PcNjsMdata2Mod32;

_Static_assert(sizeof(Angle) == 4, "Katana Angle must remain 32-bit");
_Static_assert(sizeof(NJS_POINT3) == 12, "Katana point layout changed");
_Static_assert(sizeof(NJS_MATERIAL) == 20, "NJS_MATERIAL must be pointer-free");
_Static_assert(sizeof(PcNjsCnkObject32) == 52, "Unexpected CNK object wire size");
_Static_assert(sizeof(PcNjsCnkModel32) == 24, "Unexpected CNK model wire size");
_Static_assert(sizeof(PcNjsModel32) == 40, "Unexpected BSC model wire size");
_Static_assert(sizeof(PcNjsMeshset32) == 24, "Unexpected meshset wire size");
_Static_assert(sizeof(PcNjsTexlist32) == 8, "Unexpected texture-list wire size");
_Static_assert(sizeof(PcNjsTexname32) == 12, "Unexpected texture-name wire size");
_Static_assert(sizeof(PcNjsMotion32) == 12, "Unexpected motion wire size");
_Static_assert(sizeof(PcNjsMdata2Mod32) == 8, "Unexpected motion-data wire size");

typedef struct PcBinAllocation
{
    void* ptr;
    struct PcBinAllocation* next;
} PcBinAllocation;

typedef struct PcBinOwner
{
    void* raw_base;
    PcBinAllocation* allocations;
    struct PcBinOwner* next;
} PcBinOwner;

typedef struct
{
    uint32_t offset;
    void* native_ptr;
} PcBinModelRef;

static PcBinOwner* pc_bin_owners;

static uint16_t pc_read_u16(const void* p)
{
    uint16_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static uint32_t pc_read_u32(const void* p)
{
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static PcBinOwner* pc_bin_owner_find(void* raw_base)
{
    PcBinOwner* owner;
    for (owner = pc_bin_owners; owner != NULL; owner = owner->next)
    {
        if (owner->raw_base == raw_base)
            return owner;
    }
    return NULL;
}

static PcBinOwner* pc_bin_owner_create(void* raw_base)
{
    PcBinOwner* owner = pc_bin_owner_find(raw_base);

    /* One raw file block may be referenced by several runtime work records. */
    if (owner != NULL)
        return owner;

    owner = (PcBinOwner*)calloc(1, sizeof(*owner));
    if (owner == NULL)
        return NULL;

    owner->raw_base = raw_base;
    owner->next = pc_bin_owners;
    pc_bin_owners = owner;
    return owner;
}

static void* pc_bin_alloc(PcBinOwner* owner, size_t size)
{
    PcBinAllocation* node;
    void* ptr;

    if (owner == NULL || size == 0)
        return NULL;

    ptr = calloc(1, size);
    if (ptr == NULL)
        return NULL;

    node = (PcBinAllocation*)malloc(sizeof(*node));
    if (node == NULL)
    {
        free(ptr);
        return NULL;
    }

    node->ptr = ptr;
    node->next = owner->allocations;
    owner->allocations = node;
    return ptr;
}

static void pc_bin_owner_destroy(PcBinOwner* owner)
{
    PcBinAllocation* allocation;
    PcBinAllocation* next;

    if (owner == NULL)
        return;

    allocation = owner->allocations;
    while (allocation != NULL)
    {
        next = allocation->next;
        free(allocation->ptr);
        free(allocation);
        allocation = next;
    }
    free(owner);
}

void bhBinfuncRelease(void* raw_base)
{
    PcBinOwner** link = &pc_bin_owners;

    while (*link != NULL)
    {
        PcBinOwner* owner = *link;
        if (owner->raw_base == raw_base)
        {
            *link = owner->next;
            pc_bin_owner_destroy(owner);
            return;
        }
        link = &owner->next;
    }
}

void bhBinfuncReleaseAll(void)
{
    PcBinOwner* owner = pc_bin_owners;
    while (owner != NULL)
    {
        PcBinOwner* next = owner->next;
        pc_bin_owner_destroy(owner);
        owner = next;
    }
    pc_bin_owners = NULL;
}

/* A 0xFFFFFFFF value is the resource-file null sentinel. */
static void* pc_bin_decode_ptr(const unsigned char* data_base, uint32_t value, int relative)
{
    if (value == UINT32_MAX)
        return NULL;

    if (relative)
        return (void*)(data_base + (uintptr_t)value);

    return (void*)(uintptr_t)value;
}

/* Some original Ninja pointer slots keep -1 as a sentinel; others become NULL. */
static void* pc_bin_decode_ptr_keep_sentinel(const unsigned char* data_base, uint32_t value, int relative)
{
    if (value == UINT32_MAX)
        return (void*)UINTPTR_MAX;

    if (relative)
        return (void*)(data_base + (uintptr_t)value);

    return (void*)(uintptr_t)value;
}

static NJS_MESHSET* pc_bin_convert_meshsets(
    PcBinOwner* owner,
    const unsigned char* data_base,
    uint32_t raw_addr,
    uint16_t count,
    int relative)
{
    const PcNjsMeshset32* src;
    NJS_MESHSET* dst;
    uint16_t i;

    if (raw_addr == UINT32_MAX)
        return (NJS_MESHSET*)UINTPTR_MAX;

    if (count == 0)
        return (NJS_MESHSET*)pc_bin_decode_ptr(data_base, raw_addr, relative);

    src = (const PcNjsMeshset32*)pc_bin_decode_ptr(data_base, raw_addr, relative);
    dst = (NJS_MESHSET*)pc_bin_alloc(owner, (size_t)count * sizeof(*dst));
    if (src == NULL || dst == NULL)
        return NULL;

    for (i = 0; i < count; i++)
    {
        dst[i].type_matId = src[i].type_matId;
        dst[i].nbMesh = src[i].nbMesh;
        dst[i].meshes = (Sint16*)pc_bin_decode_ptr_keep_sentinel(data_base, src[i].meshes, relative);
        dst[i].attrs = (Uint32*)pc_bin_decode_ptr(data_base, src[i].attrs, relative);
        dst[i].normals = (NJS_VECTOR*)pc_bin_decode_ptr(data_base, src[i].normals, relative);
        dst[i].vertcolor = (NJS_COLOR*)pc_bin_decode_ptr(data_base, src[i].vertcolor, relative);
        dst[i].vertuv = (NJS_COLOR*)pc_bin_decode_ptr(data_base, src[i].vertuv, relative);
    }

    return dst;
}

static NJS_MODEL* pc_bin_convert_bsc_model(
    PcBinOwner* owner,
    const unsigned char* data_base,
    uint32_t model_offset)
{
    const PcNjsModel32* src;
    NJS_MODEL* dst;
    int relative;

    if (model_offset == UINT32_MAX)
        return NULL;

    src = (const PcNjsModel32*)(data_base + (uintptr_t)model_offset);
    dst = (NJS_MODEL*)pc_bin_alloc(owner, sizeof(*dst));
    if (dst == NULL)
        return NULL;

    relative = (((uint32_t)src->nbPoint & 0x80000000u) != 0);
    dst->nbPoint = relative ? (Sint32)((uint32_t)src->nbPoint & 0x7fffffffu) : src->nbPoint;
    dst->nbMeshset = src->nbMeshset;
    dst->nbMat = src->nbMat;
    dst->center = src->center;
    dst->r = src->r;

    dst->points = (NJS_POINT3*)pc_bin_decode_ptr_keep_sentinel(data_base, src->points, relative);
    dst->normals = (NJS_VECTOR*)pc_bin_decode_ptr_keep_sentinel(data_base, src->normals, relative);
    dst->mats = (NJS_MATERIAL*)pc_bin_decode_ptr_keep_sentinel(data_base, src->mats, relative);
    dst->meshsets = pc_bin_convert_meshsets(owner, data_base, src->meshsets, src->nbMeshset, relative);

    if (src->nbMeshset != 0 && src->meshsets != UINT32_MAX && dst->meshsets == NULL)
        return NULL;

    return dst;
}

static NJS_CNK_MODEL* pc_bin_convert_cnk_model(
    PcBinOwner* owner,
    const unsigned char* data_base,
    uint32_t model_offset)
{
    const PcNjsCnkModel32* src;
    NJS_CNK_MODEL* dst;
    int relative;

    if (model_offset == UINT32_MAX)
        return NULL;

    src = (const PcNjsCnkModel32*)(data_base + (uintptr_t)model_offset);
    dst = (NJS_CNK_MODEL*)pc_bin_alloc(owner, sizeof(*dst));
    if (dst == NULL)
        return NULL;

    relative = (src->r < 0.0f);
    dst->r = relative ? -src->r : src->r;
    dst->center = src->center;
    dst->vlist = (Sint32*)pc_bin_decode_ptr_keep_sentinel(data_base, src->vlist, relative);
    dst->plist = (Sint16*)pc_bin_decode_ptr_keep_sentinel(data_base, src->plist, relative);
    return dst;
}

static void* pc_bin_convert_model(
    PcBinOwner* owner,
    const unsigned char* data_base,
    uint32_t model_offset,
    int is_cnk)
{
    if (model_offset == UINT32_MAX)
        return NULL;
    return is_cnk
        ? (void*)pc_bin_convert_cnk_model(owner, data_base, model_offset)
        : (void*)pc_bin_convert_bsc_model(owner, data_base, model_offset);
}

static void* pc_bin_get_model(
    PcBinOwner* owner,
    const unsigned char* data_base,
    PcBinModelRef* refs,
    uint32_t* ref_count,
    uint32_t max_refs,
    uint32_t model_offset,
    int is_cnk)
{
    uint32_t i;
    void* converted;

    if (model_offset == UINT32_MAX)
        return NULL;

    for (i = 0; i < *ref_count; i++)
    {
        if (refs[i].offset == model_offset)
            return refs[i].native_ptr;
    }

    if (*ref_count >= max_refs)
        return NULL;

    converted = pc_bin_convert_model(owner, data_base, model_offset, is_cnk);
    if (converted == NULL)
        return NULL;

    refs[*ref_count].offset = model_offset;
    refs[*ref_count].native_ptr = converted;
    (*ref_count)++;
    return converted;
}

static int pc_bin_object_index(
    uint32_t object_offset,
    uint32_t object_table_offset,
    uint32_t object_count,
    uint32_t* index)
{
    uint32_t relative;

    if (object_offset == UINT32_MAX || object_offset < object_table_offset)
        return 0;

    relative = object_offset - object_table_offset;
    if ((relative % (uint32_t)sizeof(PcNjsCnkObject32)) != 0)
        return 0;

    *index = relative / (uint32_t)sizeof(PcNjsCnkObject32);
    return (*index < object_count);
}

/* Convert an MLB resource's 32-bit wire records into native LP64 runtime views. */
int bhMlbBinRealize(void* bin_datP, ML_WORK* mlwP)
{
    const unsigned char* raw_base = (const unsigned char*)bin_datP;
    const unsigned char* data_base;
    const PcNjsCnkObject32* raw_objects;
    PcBinModelRef* model_refs;
    PcBinOwner* owner;
    NJS_CNK_OBJECT* objects;
    uint32_t object_count;
    uint32_t texture_offset;
    uint32_t object_offset;
    uint32_t model_ref_count = 0;
    uint32_t i;
    uint16_t data_header_size;
    uint8_t status;

    if (bin_datP == NULL || mlwP == NULL)
        return 0;

    data_header_size = pc_read_u16(raw_base + 4);
    object_count = pc_read_u16(raw_base + 6);
    texture_offset = pc_read_u32(raw_base + 8);
    object_offset = pc_read_u32(raw_base + 12);
    status = raw_base[3];
    data_base = raw_base + data_header_size;

    owner = pc_bin_owner_create(bin_datP);
    if (owner == NULL)
        return 0;

    mlwP->flg = 0;
    mlwP->obj_num = 0;
    mlwP->datP = bin_datP;
    mlwP->objP = NULL;
    mlwP->texP = NULL;
    mlwP->owP = NULL;

    if (object_offset != UINT32_MAX && object_count != 0)
    {
        raw_objects = (const PcNjsCnkObject32*)(data_base + (uintptr_t)object_offset);
        objects = (NJS_CNK_OBJECT*)pc_bin_alloc(owner, (size_t)object_count * sizeof(*objects));
        model_refs = (PcBinModelRef*)pc_bin_alloc(owner, (size_t)object_count * sizeof(*model_refs));
        if (objects == NULL || model_refs == NULL)
            goto fail;

        for (i = 0; i < object_count; i++)
        {
            const PcNjsCnkObject32* src = &raw_objects[i];
            NJS_CNK_OBJECT* dst = &objects[i];

            dst->evalflags = src->evalflags;
            memcpy(dst->pos, src->pos, sizeof(dst->pos));
            memcpy(dst->ang, src->ang, sizeof(dst->ang));
            memcpy(dst->scl, src->scl, sizeof(dst->scl));
            dst->model = (NJS_CNK_MODEL*)pc_bin_get_model(
                owner, data_base, model_refs, &model_ref_count,
                object_count, src->model, ((status & 0x80u) != 0));

            if (src->model != UINT32_MAX && dst->model == NULL)
                goto fail;
        }

        for (i = 0; i < object_count; i++)
        {
            uint32_t child_index = 0;
            uint32_t sibling_index = 0;
            const PcNjsCnkObject32* src = &raw_objects[i];

            if (src->child != UINT32_MAX)
            {
                if (!pc_bin_object_index(src->child, object_offset, object_count, &child_index))
                    goto fail;
                objects[i].child = &objects[child_index];
            }
            else
            {
                objects[i].child = NULL;
            }

            if (src->sibling != UINT32_MAX)
            {
                if (!pc_bin_object_index(src->sibling, object_offset, object_count, &sibling_index))
                    goto fail;
                objects[i].sibling = &objects[sibling_index];
            }
            else
            {
                objects[i].sibling = NULL;
            }
        }

        mlwP->flg = status;
        mlwP->obj_num = object_count;
        mlwP->objP = objects;
    }

    if (texture_offset != UINT32_MAX)
    {
        const PcNjsTexlist32* raw_texlist =
            (const PcNjsTexlist32*)(data_base + (uintptr_t)texture_offset);
        NJS_TEXLIST* texlist = (NJS_TEXLIST*)pc_bin_alloc(owner, sizeof(*texlist));
        uint32_t tex_count;
        uint32_t raw_names_offset;
        uint32_t j;
        NJS_TEXNAME* names;
        const PcNjsTexname32* raw_names;

        if (texlist == NULL)
            goto fail;

        tex_count = raw_texlist->nbTexture;
        raw_names_offset = raw_texlist->textures;
        names = (NJS_TEXNAME*)pc_bin_alloc(owner, (size_t)tex_count * sizeof(*names));
        raw_names = (const PcNjsTexname32*)pc_bin_decode_ptr(data_base, raw_names_offset, 1);
        if (tex_count != 0 && (names == NULL || raw_names == NULL))
            goto fail;

        for (j = 0; j < tex_count; j++)
        {
            names[j].filename = pc_bin_decode_ptr(data_base, raw_names[j].filename, 1);
            names[j].attr = raw_names[j].attr;
            /* texaddr is an original 32-bit guest pointer slot, not a host pointer. */
            names[j].texaddr = raw_names[j].texaddr;
        }

        texlist->textures = names;
        texlist->nbTexture = tex_count;
        mlwP->texP = texlist;
    }

    return 1;

fail:
    fprintf(stderr, "RECVX: could not convert 32-bit MLB resource to native LP64 structures\n");
    bhBinfuncRelease(bin_datP);
    mlwP->obj_num = 0;
    mlwP->objP = NULL;
    mlwP->texP = NULL;
    return 0;
}

/* These entry points are retained for API compatibility. LP64 resource parsing
 * is performed by bhMlbBinRealize() using explicit wire structs above. */
int bhBscBinRealize(NJS_MODEL* mdlP, unsigned int dat_off)
{
    (void)mdlP;
    (void)dat_off;
    return 0;
}

int bhCnkBinRealize(NJS_CNK_MODEL* mdlP, unsigned int dat_off)
{
    (void)mdlP;
    (void)dat_off;
    return 0;
}

/* Motion keyframes remain in the original blob; only their pointer table needs
 * a native-width view. Numeric key arrays are never copied or reinterpreted. */
int bhMnbBinRealize(void* bin_datP, MN_WORK* mnwP)
{
    const unsigned char* raw_base = (const unsigned char*)bin_datP;
    const unsigned char* data_base;
    const PcNjsMotion32* raw_motion;
    const PcNjsMdata2Mod32* raw_md2;
    NJS_MDATA2_MOD* md2;
    PcBinOwner* owner;
    uint32_t motion_offset;
    uint32_t attr_offset;
    uint32_t md2_offset;
    uint32_t i;
    uint16_t data_header_size;
    uint16_t object_count;

    if (bin_datP == NULL || mnwP == NULL)
        return 0;

    data_header_size = pc_read_u16(raw_base + 4);
    object_count = pc_read_u16(raw_base + 6);
    motion_offset = pc_read_u32(raw_base + 8);
    attr_offset = pc_read_u32(raw_base + 12);
    data_base = raw_base + data_header_size;

    if (motion_offset == UINT32_MAX)
        return 0;

    raw_motion = (const PcNjsMotion32*)(data_base + (uintptr_t)motion_offset);
    md2_offset = raw_motion->mdata;
    if (md2_offset == UINT32_MAX)
        return 0;

    owner = pc_bin_owner_create(bin_datP);
    if (owner == NULL)
        return 0;

    raw_md2 = (const PcNjsMdata2Mod32*)(data_base + (uintptr_t)md2_offset);
    md2 = (NJS_MDATA2_MOD*)pc_bin_alloc(owner, (size_t)object_count * sizeof(*md2));
    if (object_count != 0 && md2 == NULL)
        goto fail;

    for (i = 0; i < object_count; i++)
    {
        md2[i].p[0] = pc_bin_decode_ptr(data_base, raw_md2[i].p[0], 1);
        md2[i].p[1] = pc_bin_decode_ptr(data_base, raw_md2[i].p[1], 1);
    }

    mnwP->flg = raw_base[3];
    mnwP->obj_num = object_count;
    mnwP->frm_num = raw_motion->nbFrame;
    mnwP->datP = bin_datP;
    mnwP->md2P = md2;
    mnwP->atrP = (attr_offset == UINT32_MAX)
        ? NULL
        : (unsigned short*)(data_base + (uintptr_t)attr_offset);

    return 1;

fail:
    fprintf(stderr, "RECVX: could not convert 32-bit MNB motion data to native LP64 structures\n");
    bhBinfuncRelease(bin_datP);
    mnwP->md2P = NULL;
    return 0;
}

#else

#include "../../../ps2/veronica/prog/binfunc.h"

// 100% matching!
int bhMlbBinRealize(void* bin_datP, ML_WORK* mlwP)
{
    unsigned int obj_num; 
    unsigned int tex_off; 
    unsigned int obj_off; 
    unsigned int status;  
    NJS_CNK_OBJECT* objP; 
    NJS_TEXNAME* namP;    
    unsigned int tex_num; 

    status = ((char*)bin_datP)[3];
    
    obj_num = ((unsigned short*)bin_datP)[3];
    
    tex_off = ((int*)bin_datP)[2];
    obj_off = ((int*)bin_datP)[3];
    
    mlwP->flg = 0;
    
    mlwP->obj_num = 0;
    
    mlwP->datP = bin_datP;
    mlwP->objP = NULL;
    mlwP->texP = NULL;
    mlwP->owP = NULL;
    
    bin_datP = (void*)((char*)bin_datP + ((unsigned short*)bin_datP)[2]);
    
    if (obj_off != -1) 
    {
        mlwP->flg = status;
        
        objP = (NJS_CNK_OBJECT*)((int)bin_datP + obj_off);
        
        mlwP->obj_num = obj_num;
        mlwP->objP = objP;
        
        for ( ; obj_num != 0; obj_num--, objP++) 
        {
            if (objP->child != (void*)-1) 
            {
                objP->child = (void*)((int)objP->child + (int)bin_datP);
            } 
            else 
            {
                objP->child = NULL;
            }
            
            if (objP->sibling != (void*)-1) 
            {
                objP->sibling = (void*)((int)objP->sibling + (int)bin_datP);
            }
            else 
            {
                objP->sibling = NULL;
            }
            
            if (objP->model != (void*)-1) 
            {
                objP->model = (void*)((int)objP->model + (int)bin_datP);
                
                if (!(status & 0x80))
                {
                    bhBscBinRealize((NJS_MODEL*)objP->model, (unsigned int)bin_datP);
                } 
                else
                {
                    bhCnkBinRealize(objP->model, (unsigned int)bin_datP); 
                }
            }
            else 
            {
                objP->model = NULL;
            }
        }
    }
    
    if (tex_off != -1)
    {
        mlwP->texP = (void*)((int)bin_datP + tex_off);
        
        mlwP->texP->textures = (NJS_TEXNAME*)((char*)mlwP->texP->textures + (int)bin_datP);
        
        namP = mlwP->texP->textures;
        
        for (tex_num = mlwP->texP->nbTexture; tex_num != 0; tex_num--, namP++) 
        {
            namP->filename = (void*)((char*)namP->filename + (int)bin_datP);
        }
    }
    
    return 1;
}

// 100% matching!
int bhBscBinRealize(NJS_MODEL* mdlP, unsigned int dat_off)
{
    NJS_MESHSET* mshP;
    unsigned int i;
    
    if ((mdlP->nbPoint & 0x80000000))
    {
        mdlP->nbPoint &= ~0x80000000;
        
        if ((int)mdlP->points != -1) 
        {
            mdlP->points = (NJS_POINT3*)((char*)mdlP->points + dat_off);
        }
        
        if ((int)mdlP->normals != -1) 
        {
            mdlP->normals = (NJS_VECTOR*)((char*)mdlP->normals + dat_off);
        }
        
        if ((int)mdlP->meshsets != -1) 
        {
            mshP = mdlP->meshsets = (NJS_MESHSET*)((char*)mdlP->meshsets + dat_off);
        }
        
        if ((int)mdlP->mats != -1)
        {
            mdlP->mats = (NJS_MATERIAL*)((char*)mdlP->mats + dat_off);
        }
        
        for (i = 0; i < mdlP->nbMeshset; i++, mshP++) 
        {
            if ((int)mshP->meshes != -1) 
            {
                mshP->meshes = (short*)((char*)mshP->meshes + dat_off);
            }
            
            if ((int)mshP->attrs != -1) 
            {
                mshP->attrs = (unsigned int*)((char*)mshP->attrs + dat_off);
            }
            else 
            {
                mshP->attrs = NULL;
            }
            
            if ((int)mshP->normals != -1)
            {
                mshP->normals = (NJS_VECTOR*)((char*)mshP->normals + dat_off);
            } 
            else
            {
                mshP->normals = NULL;
            }
            
            if ((int)mshP->vertcolor != -1) 
            {
                mshP->vertcolor = (NJS_COLOR*)((char*)mshP->vertcolor + dat_off);
            }
            else 
            {
                mshP->vertcolor = NULL;
            }
            
            if ((int)mshP->vertuv != -1) 
            {
                mshP->vertuv = (NJS_COLOR*)((char*)mshP->vertuv + dat_off);
            } 
            else
            {
                mshP->vertuv = NULL;
            }
        }
    }
    
    return 1;
}

// 100% matching!
int bhCnkBinRealize(NJS_CNK_MODEL* mdlP, unsigned int dat_off)
{
    if (mdlP->r < 0) 
    {
        mdlP->r = -mdlP->r; 
        
        if ((int)mdlP->vlist != -1)
        { 
            mdlP->vlist = (int*)((char*)mdlP->vlist + dat_off); 
        }
        
        if ((int)mdlP->plist != -1)
        {
            mdlP->plist = (short*)((char*)mdlP->plist + dat_off); 
        }
    }
    
    return 1; 
}

// 100% matching!
int bhMnbBinRealize(void* bin_datP, MN_WORK* mnwP)
{
    NJS_MOTION* mtnP;     
    NJS_MDATA2_MOD* md2P;
    void* dat_topP;     
    int i;               
    
    dat_topP = (void*)((int)bin_datP + ((unsigned short*)bin_datP)[2]);
    mtnP = (NJS_MOTION*)((int)dat_topP + ((int*)bin_datP)[2]);
    md2P = (NJS_MDATA2_MOD*)((int)mtnP->mdata + (int)dat_topP);
    
    mtnP->mdata = md2P;
    
    mnwP->flg = ((char*)bin_datP)[3];
    
    mnwP->obj_num = ((unsigned short*)bin_datP)[3];
    mnwP->frm_num = mtnP->nbFrame;
    
    mnwP->datP = bin_datP;
    mnwP->md2P = (NJS_MDATA2_MOD*)md2P;
    mnwP->atrP = NULL;
    
    if (((int*)bin_datP)[3] != -1) 
    {
        mnwP->atrP = (unsigned short*)((int)dat_topP + ((int*)bin_datP)[3]);
    }
    
    for (i = 0; i < ((unsigned short*)bin_datP)[3]; i++, md2P++)
    {
        if (md2P->p[0] == (void*)-1) 
        {
            md2P->p[0] = NULL;
        } 
        else 
        {
            md2P->p[0] = (void*)((char*)md2P->p[0] + (int)dat_topP);
        }
        
        if (md2P->p[1] == (void*)-1) 
        {
            md2P->p[1] = NULL;
        } 
        else 
        {
            md2P->p[1] = (void*)((char*)md2P->p[1] + (int)dat_topP);
        }
    }
    
    return 1;
}


#endif /* PC_ABI_LP64 */
