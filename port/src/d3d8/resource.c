// Textures, surfaces, vertex/index buffers. Lockable data lives in guest memory;
// GL textures are (re)uploaded lazily at draw time.
#include "d3d8.h"
#include "prep.h"
#include "audit.h"
#include "model_uv.h"
#include "dxt16.h"
#include <stdlib.h>
#ifdef __vita__
#include <psp2/gxm.h>
#include <arm_neon.h>
#include <SDL.h>
#endif

#define M(p, name) static void p##_##name(CPU *c)
static void addref(void *o) { if (o) ((ComObj *)o)->refs++; }

// ---------- formats ----------
int fmt_is_dxt(uint32_t f) { return f >= FMT_DXT1 && f <= FMT_DXT5 && (f & 0xffffff) == 0x545844; }
uint32_t fmt_bpp(uint32_t f) {
    switch (f) {
    case FMT_A8R8G8B8: case FMT_X8R8G8B8: case FMT_D24S8: case FMT_D24X8: case FMT_INDEX32: return 32;
    case FMT_R8G8B8: return 24;
    case FMT_R5G6B5: case FMT_X1R5G5B5: case FMT_A1R5G5B5: case FMT_A4R4G4B4: case FMT_A8L8:
    case FMT_D16: case FMT_INDEX16: return 16;
    case FMT_A8: case FMT_L8: case FMT_P8: return 8;
    default: return fmt_is_dxt(f) ? 0 : 32;
    }
}
static uint32_t dxt_block(uint32_t f) { return f == FMT_DXT1 ? 8 : 16; }
uint32_t fmt_pitch(uint32_t f, uint32_t w) {
    if (fmt_is_dxt(f)) return ((w + 3) / 4 ? (w + 3) / 4 : 1) * dxt_block(f);
    return w * fmt_bpp(f) / 8;
}
uint32_t fmt_level_size(uint32_t f, uint32_t w, uint32_t h) {
    if (fmt_is_dxt(f)) return fmt_pitch(f, w) * ((h + 3) / 4 ? (h + 3) / 4 : 1);
    return fmt_pitch(f, w) * h;
}

// Conversion of one level to RGBA8 (uncompressed formats).
static void to_rgba(uint32_t f, const uint8_t *src, uint8_t *dst, uint32_t n) {
#ifdef __vita__
    if (f == FMT_A8R8G8B8 || f == FMT_X8R8G8B8) {   // BGRA -> RGBA 16 pixels at a time (same bytes as the loop below)
        uint32_t i = 0;
        for (; i + 16 <= n; i += 16, src += 64, dst += 64) {
            uint8x16x4_t p = vld4q_u8(src), o;
            o.val[0] = p.val[2]; o.val[1] = p.val[1]; o.val[2] = p.val[0];
            o.val[3] = f == FMT_X8R8G8B8 ? vdupq_n_u8(255) : p.val[3];
            vst4q_u8(dst, o);
        }
        for (; i < n; i++, src += 4, dst += 4) { dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = f == FMT_X8R8G8B8 ? 255 : src[3]; }
        return;
    }
#endif
    for (uint32_t i = 0; i < n; i++, dst += 4) {
        uint32_t v;
        switch (f) {
        case FMT_A8R8G8B8: dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = src[3]; src += 4; break;
        case FMT_X8R8G8B8: dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255; src += 4; break;
        case FMT_R8G8B8: dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = 255; src += 3; break;
        case FMT_R5G6B5:
            v = src[0] | src[1] << 8; src += 2;
            dst[0] = (v >> 11 & 31) * 255 / 31; dst[1] = (v >> 5 & 63) * 255 / 63; dst[2] = (v & 31) * 255 / 31; dst[3] = 255;
            break;
        case FMT_X1R5G5B5: case FMT_A1R5G5B5:
            v = src[0] | src[1] << 8; src += 2;
            dst[0] = (v >> 10 & 31) * 255 / 31; dst[1] = (v >> 5 & 31) * 255 / 31; dst[2] = (v & 31) * 255 / 31;
            dst[3] = f == FMT_X1R5G5B5 || (v & 0x8000) ? 255 : 0;
            break;
        case FMT_A4R4G4B4:
            v = src[0] | src[1] << 8; src += 2;
            dst[0] = (v >> 8 & 15) * 17; dst[1] = (v >> 4 & 15) * 17; dst[2] = (v & 15) * 17; dst[3] = (v >> 12) * 17;
            break;
        case FMT_A8: dst[0] = dst[1] = dst[2] = 0; dst[3] = src[0]; src += 1; break;
        case FMT_L8: dst[0] = dst[1] = dst[2] = src[0]; dst[3] = 255; src += 1; break;
        case FMT_A8L8: dst[0] = dst[1] = dst[2] = src[0]; dst[3] = src[1]; src += 2; break;
        default: dst[0] = dst[1] = dst[2] = dst[3] = 255; src += fmt_bpp(f) / 8; break;
        }
    }
}

// CPU decoding of one DXT1/3/5 level to RGBA8 (fallback if the Vita's hardware DXT is wrong).
static void dxt_to_rgba(uint32_t f, const uint8_t *src, uint8_t *dst, uint32_t w, uint32_t h) {
    uint32_t bs = dxt_block(f);
    for (uint32_t by = 0; by < (h + 3) / 4; by++)
        for (uint32_t bx = 0; bx < (w + 3) / 4; bx++, src += bs) {
            const uint8_t *cb = src + (bs == 8 ? 0 : 8);
            uint32_t c0 = cb[0] | cb[1] << 8, c1 = cb[2] | cb[3] << 8, idx = cb[4] | cb[5] << 8 | cb[6] << 16 | (uint32_t)cb[7] << 24;
            uint8_t pal[4][4];
            uint32_t cc[2] = {c0, c1};
            for (int k = 0; k < 2; k++) {
                pal[k][0] = (cc[k] >> 11 & 31) * 255 / 31; pal[k][1] = (cc[k] >> 5 & 63) * 255 / 63; pal[k][2] = (cc[k] & 31) * 255 / 31; pal[k][3] = 255;
            }
            for (int k = 0; k < 3; k++) {
                if (c0 > c1 || bs == 16) { pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3; pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3; }
                else { pal[2][k] = (pal[0][k] + pal[1][k]) / 2; pal[3][k] = 0; }
            }
            pal[2][3] = 255; pal[3][3] = (c0 > c1 || bs == 16) ? 255 : 0;
            uint8_t al[16];
            if (f == FMT_DXT1) for (int i = 0; i < 16; i++) al[i] = 255;
            else if (f == FMT_DXT5) {
                uint8_t a0 = src[0], a1 = src[1], ap[8];
                uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)src[2 + i] << (8 * i);
                ap[0] = a0; ap[1] = a1;
                int nn = a0 > a1 ? 7 : 5;
                for (int k = 1; k < nn; k++) ap[1 + k] = (uint8_t)(((nn - k) * a0 + k * a1) / nn);
                if (a0 <= a1) { ap[6] = 0; ap[7] = 255; }
                for (int i = 0; i < 16; i++) al[i] = ap[bits >> (3 * i) & 7];
            } else for (int i = 0; i < 16; i++) al[i] = (src[i >> 1] >> (4 * (i & 1)) & 15) * 17;
            for (uint32_t y = 0; y < 4; y++)
                for (uint32_t x = 0; x < 4; x++) {
                    uint32_t px = bx * 4 + x, py = by * 4 + y;
                    if (px >= w || py >= h) continue;
                    uint8_t *o = dst + 4 * (py * w + px);
                    const uint8_t *p = pal[idx >> (2 * (y * 4 + x)) & 3];
                    o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = f == FMT_DXT1 ? p[3] : al[y * 4 + x];
                }
        }
}

static GLenum dxt_gl(uint32_t f) {
    return f == FMT_DXT1 ? 0x83F1 : (f == FMT_DXT2 || f == FMT_DXT3) ? 0x83F2 : 0x83F3;
}

// ---------- surfaces ----------
Surface *surf_create(uint32_t w, uint32_t h, uint32_t fmt, int depth) {
    Surface *s = calloc(1, sizeof *s);
    s->w = w; s->h = h; s->fmt = fmt; s->is_depth = depth;
    return s;
}

uint64_t g_mem_tex, g_mem_vb, g_mem_ds;
// A release is consumed by the render thread before its guest allocation can be
// returned. A scene change may allocate the next room before that queue drains.
// Synchronize only on allocation failure, so normal rendering pays no cost.
static uint32_t guest_calloc_reclaim(uint32_t size) {
    uint32_t mem = gheap_calloc(size);
    if (!mem) {
        extern uint64_t g_heap_used;
        rt_log("[heap] reclaim before retry: used=%llu KB tex=%llu KB vb=%llu KB audio=%llu KB\n",
               (unsigned long long)(g_heap_used >> 10), (unsigned long long)(g_mem_tex >> 10),
               (unsigned long long)(g_mem_vb >> 10), (unsigned long long)(g_mem_ds >> 10));
        prep_wait_all();
        prep_gdrain();
        mem = gheap_calloc(size);
        rt_log("[heap] reclaim retry %s (%u bytes)\n", mem ? "succeeded" : "failed", size);
    }
    return mem;
}
static uint32_t surf_mem(Surface *s) {
    if (s->pending) surf_flush_pending(s);
    if (!s->mem) {
        uint32_t size = fmt_level_size(s->fmt, s->w, s->h);
        s->mem = guest_calloc_reclaim(size);
        if (s->mem) g_mem_tex += size;
    }
    return s->mem;
}

M(surf, QueryInterface) { STDRET(3, 0x80004002u); }
// A level surface shares its texture's counter (as in D3D8).
static ComObj *owner(ComObj *o) {
    return o && o->kind == K_SURFACE && ((Surface *)o)->tex ? &((Surface *)o)->tex->com : o;
}
void d3d_addref(void *p) { ComObj *o = owner(p); if (o) o->refs++; }
M(surf, AddRef) { HOSTFN; ComObj *o = owner(com_get(ARG(1))); STDRET(1, o ? ++o->refs : 0); }
M(surf, Release) {
    HOSTFN;
    ComObj *o = owner(com_get(ARG(1)));
    if (!o) STDRET(1, 0);
    int32_t r = o->refs - 1;
    d3d_release(o);
    STDRET(1, r < 0 ? 0 : (uint32_t)r);
}
M(surf, GetDevice) { HOSTFN; W32(ARG(2), g_dev ? g_dev->com.guest : 0); if (g_dev) g_dev->com.refs++; STDRET(2, HR_OK); }
M(surf, SetPrivateData) { STDRET(5, HR_OK); }
M(surf, GetPrivateData) { STDRET(4, 0x88760866u); }
M(surf, FreePrivateData) { STDRET(2, HR_OK); }
M(surf, GetContainer) {
    HOSTFN; THIS(Surface, K_SURFACE);
    if (self && self->tex) { addref(self->tex); W32(ARG(3), self->tex->com.guest); STDRET(3, HR_OK); }
    W32(ARG(3), 0);
    STDRET(3, D3DERR_INVALIDCALL);
}
static void write_desc(uint32_t p, uint32_t fmt, uint32_t type, uint32_t usage, uint32_t pool, uint32_t w, uint32_t h) {
    HOSTFN;
    W32(p, fmt); W32(p + 4, type); W32(p + 8, usage); W32(p + 12, pool);
    W32(p + 16, fmt_level_size(fmt, w, h)); W32(p + 20, 0); W32(p + 24, w); W32(p + 28, h);
}
M(surf, GetDesc) {
    HOSTFN; THIS(Surface, K_SURFACE);
    write_desc(ARG(2), self->fmt, 1, self->usage, self->pool, self->w, self->h);
    STDRET(2, HR_OK);
}
// Guest memory exhausted: D3D error (OUTOFVIDEOMEMORY) rather than a null pointer written by the game.
static uint32_t lock_rect(uint32_t mem, uint32_t fmt, uint32_t w, uint32_t locked, uint32_t rect) {
    HOSTFN;
    if (!mem) { W32(locked, 0); W32(locked + 4, 0); return 0x8876017Cu; }
    uint32_t pitch = fmt_pitch(fmt, w), off = 0;
    if (rect) {
        uint32_t x = R32(rect), y = R32(rect + 4);
        off = fmt_is_dxt(fmt) ? (y / 4) * pitch + (x / 4) * dxt_block(fmt) : y * pitch + x * fmt_bpp(fmt) / 8;
    }
    W32(locked, pitch);
    W32(locked + 4, mem + off);
    return HR_OK;
}
void surf_readback(Surface *s);
M(surf, LockRect) {
    HOSTFN; THIS(Surface, K_SURFACE);
    if (getenv("SH4_TRACE_COPY") && self->w >= 512) { extern unsigned g_frame; rt_log("[lock] frame %u surf %p %ux%u tex=%d\n", g_frame, (void *)self, self->w, self->h, self->tex != NULL); }
    if (self->tex) {
        Texture *t = self->tex;
        prep_wait_use(t->use);
        texfree_locking(t);
        uint32_t lw = t->w >> self->level ? t->w >> self->level : 1;
        STDRET(4, lock_rect(surf_mem(self), t->fmt, lw, ARG(2), ARG(3)));
    } else {
        if (self->pending) surf_flush_pending(self);
        if (self->is_backbuffer || (self->usage & 1)) surf_readback(self);
        STDRET(4, lock_rect(surf_mem(self), self->fmt, self->w, ARG(2), ARG(3)));
    }
}
M(surf, UnlockRect) {
    HOSTFN; THIS(Surface, K_SURFACE);
    if (self->tex) { __atomic_fetch_or(&self->tex->dirty, 1u << self->level, __ATOMIC_RELAXED); texfree_unlocked(self->tex); }
    STDRET(1, HR_OK);
}
const gfn surf_vt[] = {surf_QueryInterface, surf_AddRef, surf_Release, surf_GetDevice, surf_SetPrivateData,
                       surf_GetPrivateData, surf_FreePrivateData, surf_GetContainer, surf_GetDesc, surf_LockRect,
                       surf_UnlockRect};

uint32_t surf_wrap(Surface *s) { return com_wrap(&s->com, K_SURFACE, surf_vt, 11, "IDirect3DSurface8"); }

// ---------- textures ----------
Texture *tex_create(uint32_t w, uint32_t h, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool);
M(tex, QueryInterface) { STDRET(3, 0x80004002u); }
M(tex, GetType) { STDRET(1, 3); }
M(tex, SetPriority) { STDRET(2, 0); }
M(tex, GetPriority) { STDRET(1, 0); }
M(tex, PreLoad) { STDRET(1, 0); }
M(tex, SetLOD) { STDRET(2, 0); }
M(tex, GetLOD) { STDRET(1, 0); }
M(tex, GetLevelCount) { HOSTFN; THIS(Texture, K_TEXTURE); STDRET(1, self->levels); }
M(tex, GetLevelDesc) {
    HOSTFN; THIS(Texture, K_TEXTURE);
    uint32_t l = ARG(2);
    if (l >= self->levels) STDRET(3, D3DERR_INVALIDCALL);
    uint32_t w = self->w >> l, h = self->h >> l;
    write_desc(ARG(3), self->fmt, 1, self->usage, self->pool, w ? w : 1, h ? h : 1);
    STDRET(3, HR_OK);
}
M(tex, GetSurfaceLevel) {
    HOSTFN; THIS(Texture, K_TEXTURE);
    uint32_t l = ARG(2);
    if (l >= self->levels) STDRET(3, D3DERR_INVALIDCALL);
    addref(self);
    W32(ARG(3), self->lv[l]->com.guest);
    STDRET(3, HR_OK);
}
M(tex, LockRect) {
    HOSTFN; THIS(Texture, K_TEXTURE);
    uint32_t l = ARG(2);
    if (l >= self->levels) STDRET(5, D3DERR_INVALIDCALL);
    uint32_t w = self->w >> l;
    prep_wait_use(self->use);
    texfree_locking(self);
    STDRET(5, lock_rect(surf_mem(self->lv[l]), self->fmt, w ? w : 1, ARG(3), ARG(4)));
}
M(tex, UnlockRect) {
    HOSTFN; THIS(Texture, K_TEXTURE);
    if (ARG(2) < 32) __atomic_fetch_or(&self->dirty, 1u << ARG(2), __ATOMIC_RELAXED);
    texfree_unlocked(self);
    STDRET(2, HR_OK);
}
// The game writes the movie frame through the LockRect pointer and only signals AddDirtyRect (never UnlockRect).
M(tex, AddDirtyRect) {
    HOSTFN; THIS(Texture, K_TEXTURE);
    __atomic_store_n(&self->dirty, 0xffffffffu, __ATOMIC_RELAXED); STDRET(2, HR_OK); }
const gfn tex_vt[] = {tex_QueryInterface, surf_AddRef, surf_Release, surf_GetDevice, surf_SetPrivateData,
                      surf_GetPrivateData, surf_FreePrivateData, tex_SetPriority, tex_GetPriority, tex_PreLoad,
                      tex_GetType, tex_SetLOD, tex_GetLOD, tex_GetLevelCount, tex_GetLevelDesc, tex_GetSurfaceLevel,
                      tex_LockRect, tex_UnlockRect, tex_AddDirtyRect};

// GL target of the level being uploaded: GL_TEXTURE_2D, or one cube face (cube_gl).
static GLenum g_up_target = GL_TEXTURE_2D;
void tex_upload(Texture *t, int l);
// ---------- IDirect3DCubeTexture8 (faces = six 2D Textures holding the guest copies; rendered through cube_gl) ----------
typedef struct CubeTexture { ComObj com; uint32_t fmt, edge, levels, usage, pool; Texture *face[6]; GLuint gl; } CubeTexture;
M(cube, QueryInterface) { STDRET(3, 0x80004002u); }
M(cube, GetType) { STDRET(1, 5); }   // D3DRTYPE_CUBETEXTURE
M(cube, GetLevelCount) { HOSTFN; THIS(CubeTexture, K_CUBE); STDRET(1, self->levels); }
M(cube, GetLevelDesc) {
    HOSTFN; THIS(CubeTexture, K_CUBE);
    uint32_t l = ARG(2);
    if (l >= self->levels) STDRET(3, D3DERR_INVALIDCALL);
    uint32_t w = self->edge >> l;
    write_desc(ARG(3), self->fmt, 1, self->usage, self->pool, w ? w : 1, w ? w : 1);
    STDRET(3, HR_OK);
}
M(cube, GetCubeMapSurface) {
    HOSTFN; THIS(CubeTexture, K_CUBE);
    uint32_t f = ARG(2), l = ARG(3);
    if (f > 5 || l >= self->levels) STDRET(4, D3DERR_INVALIDCALL);
    addref(self);
    W32(ARG(4), self->face[f]->lv[l]->com.guest);
    STDRET(4, HR_OK);
}
M(cube, LockRect) {
    HOSTFN; THIS(CubeTexture, K_CUBE);
    uint32_t f = ARG(2), l = ARG(3);
    if (f > 5 || l >= self->levels) STDRET(6, D3DERR_INVALIDCALL);
    uint32_t w = self->edge >> l;
    texfree_locking(self->face[f]);
    STDRET(6, lock_rect(surf_mem(self->face[f]->lv[l]), self->fmt, w ? w : 1, ARG(4), ARG(5)));
}
M(cube, UnlockRect) {
    HOSTFN; THIS(CubeTexture, K_CUBE);
    if (ARG(2) < 6 && ARG(3) < 32) __atomic_fetch_or(&self->face[ARG(2)]->dirty, 1u << ARG(3), __ATOMIC_RELAXED);
    STDRET(3, HR_OK);
}
M(cube, AddDirtyRect) {
    HOSTFN; THIS(CubeTexture, K_CUBE);
    if (ARG(2) < 6) __atomic_store_n(&self->face[ARG(2)]->dirty, 0xffffffffu, __ATOMIC_RELAXED);
    STDRET(3, HR_OK);
}
static const gfn cube_vt[] = {cube_QueryInterface, surf_AddRef, surf_Release, surf_GetDevice, surf_SetPrivateData,
                              surf_GetPrivateData, surf_FreePrivateData, tex_SetPriority, tex_GetPriority, tex_PreLoad,
                              cube_GetType, tex_SetLOD, tex_GetLOD, cube_GetLevelCount, cube_GetLevelDesc,
                              cube_GetCubeMapSurface, cube_LockRect, cube_UnlockRect, cube_AddDirtyRect};
uint32_t cube_create(uint32_t edge, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool) {
    if (!edge) return 0;
    CubeTexture *t = calloc(1, sizeof *t);
    t->edge = edge; t->usage = usage; t->fmt = fmt; t->pool = pool;
    for (int f = 0; f < 6; f++) {
        t->face[f] = tex_create(edge, edge, levels, usage, fmt, pool);
        if (!t->face[f]) return 0;
    }
    t->levels = t->face[0]->levels;
    return com_wrap(&t->com, K_CUBE, cube_vt, 19, "IDirect3DCubeTexture8");
}

uint32_t cube_levels(void *cube) { return ((CubeTexture *)cube)->levels; }
GLuint cube_gl(void *cube) {
    CubeTexture *t = cube;
    if (!t->gl) {
        rt_log("[rt] cube_gl edge=%u lv=%u usage=%u fmt=%u\n", t->edge, t->levels, t->usage, t->fmt);
        if (t->usage & 1) d3d_log_once("cube texture used as render target: faces are not rendered into the GL cube");
        glGenTextures(1, &t->gl);
        glBindTexture(GL_TEXTURE_CUBE_MAP, t->gl);
#ifndef __vita__
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, (GLint)t->levels - 1);
#endif
        for (int f = 0; f < 6; f++) __atomic_fetch_or(&t->face[f]->dirty, 0xffffffffu, __ATOMIC_RELAXED);
    }
    int bound = 0;
    for (int f = 0; f < 6; f++) {
        Texture *ft = t->face[f];
        if (!__atomic_load_n(&ft->dirty, __ATOMIC_RELAXED)) continue;
        uint32_t dirty = __atomic_exchange_n(&ft->dirty, 0, __ATOMIC_ACQ_REL);
#ifdef __vita__
        if (ft->levels > 1) dirty = 0xffffffffu;   // vitaGL: all levels or none (see tex_gl)
#endif
        if (!bound) { glBindTexture(GL_TEXTURE_CUBE_MAP, t->gl); bound = 1; }
        if (ft->lv[0]->mem && ft->fmt == FMT_A8R8G8B8) {   // diagnostic: mean BGRA of level 0 of the face
            static unsigned nlog; if (nlog++ < 12) {
                const uint8_t *px = g_mem + ft->lv[0]->mem; uint64_t acc[4] = {0}; uint32_t np = ft->w * ft->h;
                for (uint32_t i = 0; i < np; i++) for (int k = 0; k < 4; k++) acc[k] += px[i * 4 + k];
                rt_log("[cube] face %d mean B=%llu G=%llu R=%llu A=%llu corner=%02x%02x%02x%02x\n", f, acc[0] / np, acc[1] / np, acc[2] / np, acc[3] / np, px[3], px[2], px[1], px[0]);
            } }
        g_up_target = GL_TEXTURE_CUBE_MAP_POSITIVE_X + (GLenum)f;   // D3DCUBEMAP_FACE_* order = GL order (+X,-X,+Y,-Y,+Z,-Z)
        for (uint32_t l = 0; l < ft->levels; l++)
            if (dirty & (1u << (l < 31 ? l : 31))) tex_upload(ft, (int)l);
        g_up_target = GL_TEXTURE_2D;
    }
    return t->gl;
}

Texture *tex_create(uint32_t w, uint32_t h, uint32_t levels, uint32_t usage, uint32_t fmt, uint32_t pool) {
    if (!w || !h) return NULL;
    uint32_t maxl = 1;
    while ((w >> maxl) || (h >> maxl)) maxl++;
    if (!levels || levels > maxl) levels = maxl;
    Texture *t = calloc(1, sizeof *t);
    t->w = w; t->h = h; t->levels = levels; t->usage = usage; t->fmt = fmt; t->pool = pool;
    t->lv = calloc(levels, sizeof *t->lv);
    for (uint32_t l = 0; l < levels; l++) {
        uint32_t lw = w >> l, lh = h >> l;
        Surface *s = surf_create(lw ? lw : 1, lh ? lh : 1, fmt, 0);
        s->tex = t;
        s->level = (int)l;
        s->usage = usage;
        surf_wrap(s);
        s->com.refs = 0; // owned by the texture
        t->lv[l] = s;
    }
    if (usage & 1) t->dirty = 1; // RENDERTARGET: GL storage to create
    com_wrap(&t->com, K_TEXTURE, tex_vt, 19, "IDirect3DTexture8");
    return t;
}

// Texture quality, a player option (SH3: "Textures" line in the Options menu, see texq_menu.c).
// 0 = low: the historical Vita storage (565 opaque, 4444 for alpha formats above 256 px);
// 1 = medium: 565 only for textures whose texels are all opaque, RGBA8 for the rest up to 512 px;
// 2 = high: RGBA8 everywhere, no 16-bit reduction. Only the Vita path (and SH4_PC_VITA_TEX) has 16-bit
// storage; the PC build always stores RGBA8. A change re-uploads every texture whose guest copy is still
// there (textures released by SH3_TEXFREE keep their format until the game reloads them).
#ifdef SH3_PORT
#define TEXQ_DEFAULT 1
#else
#define TEXQ_DEFAULT 0   // SH4 keeps its qualified storage
#endif
static volatile int g_texq = -1;
static volatile uint32_t g_texq_gen = 1;
int texq_get(void) {
    int q = __atomic_load_n(&g_texq, __ATOMIC_RELAXED);
    if (q < 0) {
        const char *e = getenv("SH3_TEXQ");
#ifdef SH3_PORT
        int texq_ini_value(void);   // sh3port.ini, written by the Options > Configuration "Textures" row
        int saved = e ? -1 : texq_ini_value();
        q = e ? atoi(e) : saved >= 0 ? saved : TEXQ_DEFAULT;
#else
        q = e ? atoi(e) : TEXQ_DEFAULT;
#endif
        if (q < 0 || q > 2) q = TEXQ_DEFAULT;
        int expect = -1;
        __atomic_compare_exchange_n(&g_texq, &expect, q, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
        q = __atomic_load_n(&g_texq, __ATOMIC_RELAXED);
    }
    return q;
}
void texq_set(int q) {
    if (q < 0 || q > 2 || q == texq_get()) return;
    __atomic_store_n(&g_texq, q, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_texq_gen, 1, __ATOMIC_RELEASE);
    rt_log("[texq] texture quality -> %d (%s)\n", q, q == 0 ? "low" : q == 1 ? "medium" : "high");
}

GLuint tex_gl(Texture *t) {
#ifdef __vita__
    if (t->yuv) return movie_yuv_tex(t);   // sceAvPlayer video texture: NV12 upload, not the guest copy
#endif
    uint32_t qgen = __atomic_load_n(&g_texq_gen, __ATOMIC_ACQUIRE);
    if (t->q_gen != qgen) {   // quality changed since this texture was stored: rebuild it from its guest copy
        if (t->gl && t->tfmt && !(t->usage & 1) && !t->movie && !t->freed) {
            t->tfmt = 0;
            __atomic_fetch_or(&t->dirty, 0xffffffffu, __ATOMIC_RELAXED);
        }
        t->q_gen = qgen;
    }
    if (!t->gl) {
        rt_log("[rt] tex_gl %ux%u lv=%u usage=%u fmt=%u\n", t->w, t->h, t->levels, t->usage, t->fmt);
        glGenTextures(1, &t->gl);
        t->gl_alloc = 0;
        glBindTexture(GL_TEXTURE_2D, t->gl);
#ifndef __vita__
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)t->levels - 1);
#ifdef SH4_PC_VITA_TEX
        unsigned limit = getenv("SH4_TEXMAX") ? (unsigned)atoi(getenv("SH4_TEXMAX")) : 256;
        unsigned skip = 0;
        while (skip + 1 < t->levels && ((t->w >> skip) > limit || (t->h >> skip) > limit)) skip++;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)(t->levels - skip - 1));
#endif
#endif
        if (t->usage & 1)
            { unsigned sh = rt_shift(t->lv[0]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)(t->w >> sh), (GLsizei)(t->h >> sh), 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL); }
#ifdef __vita__
        if (t->usage & 1) { void gfx_target_made(Texture *t); gfx_target_made(t); }
#endif
        if (!(t->usage & 1)) __atomic_fetch_or(&t->dirty, 0xffffffffu, __ATOMIC_RELAXED);
    }
    if (__atomic_load_n(&t->dirty, __ATOMIC_RELAXED) && !(t->usage & 1)) {
        // ponytail: movie texture recognised by its size during playback (single level, not a render target);
        // it may be unlocked several times per presented frame: only one upload per frame.
        t->movie = g_movie_w && t->levels == 1 && t->w == (uint32_t)g_movie_w && t->h == (uint32_t)g_movie_h;
#ifdef __vita__
        // sceAvPlayer path: the game's movie texture is never shown (the draw is replaced by the video quad),
        // so its content does not matter: no conversion, no upload, even when the game copies samples into it.
        if (t->movie && g_movie_avplayer) { __atomic_exchange_n(&t->dirty, 0, __ATOMIC_ACQ_REL); return t->gl; }
#endif
        if (t->movie && t->up_frame == g_pframe + 1) return t->gl;
        t->up_frame = g_pframe + 1;
        uint32_t dirty = __atomic_exchange_n(&t->dirty, 0, __ATOMIC_ACQ_REL);
#ifdef __vita__
        // vitaGL re-allocates the storage when level 0 is re-specified and the other mips are lost (texture shown empty): all levels or none.
        if (t->levels > 1 && !t->movie) dirty = 0xffffffffu;
#endif
        glBindTexture(GL_TEXTURE_2D, t->gl);
        extern uint64_t g_t_tex;
        uint64_t tu0 = SDL_GetPerformanceCounter();
        for (uint32_t l = 0; l < t->levels; l++)
            if (dirty & (1u << (l < 31 ? l : 31))) tex_upload(t, (int)l);
        g_t_tex += SDL_GetPerformanceCounter() - tu0;
    }
    return t->gl;
}

static void free_p(void *p) { free(*(void **)p); }

// G13: SH3 rewrites a few small textures every frame (the 128x128 noise/grain layers, DXT5 and A8R8G8B8: two
// uploads per frame in the first room). Re-specifying them with glTexImage2D makes vitaGL allocate new storage
// each time; a level that already has storage of the same size and format is updated in place with
// glTexSubImage2D instead (the path the Vita movie upload already uses). SH3_TEXSUB=0 restores the old calls;
// SH4 builds keep them unless SH3_TEXSUB=1.
static int tex_sub_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("SH3_TEXSUB");
#ifdef SH3_PORT
        on = !e || strcmp(e, "0");
#else
        on = e && !strcmp(e, "1");
#endif
    }
    return on;
}
static void up_image(Texture *t, int gl_l, GLint ifmt, GLsizei w, GLsizei h, GLenum fmt, GLenum type, const void *px) {
    uint32_t bit = 1u << (gl_l < 31 ? gl_l : 31), key = (uint32_t)ifmt << 16 ^ (uint32_t)type;
    if (key != t->alloc_key) t->gl_alloc = 0, t->alloc_key = key;
    static unsigned n_sub, n_full;
    if (tex_sub_on() && (t->gl_alloc & bit)) {
        glTexSubImage2D(g_up_target, gl_l, 0, 0, w, h, fmt, type, px);
        if (!(++n_sub % 3000)) rt_log("[tex] in-place updates %u, full uploads %u\n", n_sub, n_full);
        return;
    }
    glTexImage2D(g_up_target, gl_l, ifmt, w, h, 0, fmt, type, px);
    t->gl_alloc |= bit;
    n_full++;
}

void tex_upload(Texture *t, int l) {
    SLOW("tex_upload", t->w, l);
    Surface *s = t->lv[l];
    uint32_t w = s->w, h = s->h;
    uint8_t *zbuf __attribute__((cleanup(free_p))) = NULL;   // level never locked: black (the guest heap belongs to the game thread)
    uint32_t smem = s->mem;
    if (!smem) {
        zbuf = calloc(1, fmt_level_size(s->fmt, w, h));
        if (!zbuf) { rt_log("[tex] WARN: allocation failed for empty %ux%u level %d\n", w, h, l); return; }
    }
    const uint8_t *src = smem ? g_mem + smem : zbuf;
    int gl_l = l;
#if defined(__vita__) || defined(SH4_PC_VITA_TEX)
    // ponytail: Vita VRAM is tiny: mip levels beyond SH4_TEXMAX px are not uploaded
    // (256 by default; GL level 0 becomes the first level <= max) and storage is 16-bit instead of RGBA8.
    static uint32_t texmax;
    if (!texmax) texmax = getenv("SH4_TEXMAX") ? (uint32_t)atoi(getenv("SH4_TEXMAX")) : 256;
    int skip = 0;
    while (skip < (int)t->levels - 1 && ((t->w >> skip) > texmax || (t->h >> skip) > texmax)) skip++;
    if (l < skip) return;
    gl_l = l - skip;
#ifdef SH4_PC_VITA_TEX
    if (g_audit_checks && gl_l == 0 && !smem && t->lv[0]->mem)
        rt_log("[audit-format] selected mip has no data: texture=%ux%u fmt=%u level=%d\n", t->w, t->h, t->fmt, l);
#endif
#endif
    if (l == 0 && t->ups < 0xffffffffu) t->ups++;
    // the first uploads of each texture only: the per-frame layers would otherwise add two lines per frame
    if (!t->movie && t->ups <= 2) rt_log("[tex] upload %ux%u fmt=%u lv=%d\n", w, h, t->fmt, l);
    else if (!t->movie && t->ups == 3 && l == 0) rt_log("[tex] %ux%u fmt=%u is rewritten repeatedly: further uploads not logged\n", w, h, t->fmt);
    // PC: hardware DXT (SH4_SWDXT=1 forces the CPU). Vita keeps software
    // decoding by default. SH4_HWDXT=1 is a lab option: the usual vitaGL
    // transfer swizzle corrupts bedroom textures; the isolated block-swizzle
    // backend must be paired and qualified before enabling compressed storage.
    static int hw_dxt = -1;
#ifdef __vita__
    if (hw_dxt < 0) hw_dxt = getenv("SH4_HWDXT") != NULL;
#elif defined(SH4_PC_VITA_TEX)
    // Private PC oracle: retain Vita mip/storage choices while optionally
    // asking desktop GL to sample the original compressed blocks.
    if (hw_dxt < 0) hw_dxt = getenv("SH4_HWDXT") != NULL;
#else
    if (hw_dxt < 0) hw_dxt = getenv("SH4_SWDXT") == NULL;
#endif
#ifdef __vita__
    int hw_texture=hw_dxt && sh4_dxt_hardware_eligible(t->w,t->h,(unsigned)skip);
    // Both the usual transfer and the experimental CPU swizzle address 4x4
    // blocks. Omit sub-block mips; a thin base keeps its whole chain in software.
    if (fmt_is_dxt(t->fmt) && hw_texture && (w < 4 || h < 4) && gl_l > 0) return;
    if (fmt_is_dxt(t->fmt) && hw_texture && w >= 4 && h >= 4) {
#else
    if (fmt_is_dxt(t->fmt) && hw_dxt) {
#endif
        glCompressedTexImage2D(g_up_target, gl_l, dxt_gl(t->fmt), (GLsizei)w, (GLsizei)h, 0,
                               (GLsizei)fmt_level_size(t->fmt, w, h), src);
#ifdef __vita__
        // The next level reallocates (and copies) the texture storage: without this wait, the copy reads the
        // previous levels before the GPU transfer has finished -> corrupted textures.
        sceGxmTransferFinish();
#endif
        return;
    }
#ifdef __vita__
    volatile int *stg_busy = NULL;
    uint16_t *stg = t->movie && t->fmt == FMT_A8R8G8B8 ? movie_565_take(w, h, &stg_busy) : NULL;   // 565 frame already converted (movie thread)
    if (!stg && t->movie && t->fmt == FMT_A8R8G8B8 && t->stg_alloc) return;   // nothing new: the GL image stays
    if (stg) {
        uint64_t t0 = SDL_GetPerformanceCounter();
        if (t->stg_alloc) q_tex565(gl_l, (GLsizei)w, (GLsizei)h, stg, stg_busy);   // render thread: the main thread does not wait
        else {
            glTexImage2D(g_up_target, gl_l, GL_RGB, (GLsizei)w, (GLsizei)h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, stg);
            *stg_busy = 0; t->stg_alloc = 1;
        }
        static unsigned nsub;
        static double sub_ms;
        sub_ms += (double)(SDL_GetPerformanceCounter() - t0) * 1000.0 / (double)SDL_GetPerformanceFrequency();
        if (!(++nsub % 150)) { rt_log("[movie] 565 upload #%u: %.2f ms on the main thread\n", nsub, sub_ms / 150); sub_ms = 0; }
        return;
    }
    if (t->movie && t->fmt == FMT_A8R8G8B8) {   // movie: BGRA -> 565 in one pass (the decoder does not write alpha)
        static unsigned nup;
        static double conv_ms, gl_ms;
        uint16_t *o = malloc((size_t)w * h * 2);
        if (!o) return;
        uint64_t t0 = SDL_GetPerformanceCounter();
        uint32_t i = 0;
        for (; i + 8 <= w * h; i += 8, src += 32) {   // NEON: R<<8, then insert G>>5 and B>>11 -> R5G6B5
            uint8x8x4_t p = vld4_u8(src);
            uint16x8_t v = vsriq_n_u16(vshll_n_u8(p.val[2], 8), vshll_n_u8(p.val[1], 8), 5);
            vst1q_u16(o + i, vsriq_n_u16(v, vshll_n_u8(p.val[0], 8), 11));
        }
        for (; i < w * h; i++, src += 4) o[i] = (uint16_t)((src[2] >> 3) << 11 | (src[1] >> 2) << 5 | src[0] >> 3);
        uint64_t t1 = SDL_GetPerformanceCounter();
        glTexImage2D(g_up_target, gl_l, GL_RGB, (GLsizei)w, (GLsizei)h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, o);
        free(o);
        double ms = 1000.0 / (double)SDL_GetPerformanceFrequency();
        conv_ms += (double)(t1 - t0) * ms; gl_ms += (double)(SDL_GetPerformanceCounter() - t1) * ms;
        if (!(++nup % 150)) {
            rt_log("[movie] envoi 565 n°%u (%ux%u) : conversion %.1f ms, glTexImage2D %.1f ms\n", nup, w, h, conv_ms / 150, gl_ms / 150);
            conv_ms = gl_ms = 0;
        }
        return;
    }
#endif
    // Diagnostic for deciding whether offline texture preparation is useful.
    // Disabled in normal and tester builds; times cover CPU work and the GL call,
    // not the GPU's asynchronous execution after glTexImage2D returns.
    static int prep_profile = -1;
    if (prep_profile < 0) {
        const char *e = getenv("SH4_TEX_PREP_PROFILE");
        prep_profile = e && !strcmp(e, "1");
    }
    uint64_t prep_t0 = prep_profile && fmt_is_dxt(t->fmt) ? SDL_GetPerformanceCounter() : 0;
#if defined(__vita__) || defined(SH4_PC_VITA_TEX)
    static int direct_dxt1=-1;
    if(direct_dxt1<0) {
        const char *enabled=getenv("SH4_DXT16_NATIVE"),*rgba=getenv("SH4_TEX32");
#ifdef __vita__
        direct_dxt1=(!enabled||!strcmp(enabled,"1"))&&!(rgba&&!strcmp(rgba,"1"));
#else
        direct_dxt1=enabled&&!strcmp(enabled,"1")&&!(rgba&&!strcmp(rgba,"1"));
#endif
    }
    int texq = texq_get();
    if(direct_dxt1 && texq < 2 && t->fmt==FMT_DXT1 && (!t->tfmt || t->tfmt==1)) {
        uint16_t *packed=malloc((size_t)w*h*2);
        if(packed) {
            sh4_dxt1_rgb565(src,packed,w,h);
            uint64_t decoded=prep_t0?SDL_GetPerformanceCounter():0;
            up_image(t,gl_l,GL_RGB,(GLsizei)w,(GLsizei)h,GL_RGB,GL_UNSIGNED_SHORT_5_6_5,packed);
            if(gl_l==0 || !t->tfmt)t->tfmt=1;
            if(prep_t0) {
                double k=1000.0/SDL_GetPerformanceFrequency();
                rt_log("[tex-prep-direct] frame=%u %ux%u temp_kb=%u decode_pack=%.2f call=%.2f ms\n",g_pframe,w,h,(unsigned)((size_t)w*h*2/1024),(decoded-prep_t0)*k,(SDL_GetPerformanceCounter()-decoded)*k);
            }
            free(packed);return;
        }
        // Retain the original allocation/error path if this smaller allocation fails.
    }
#endif
    uint8_t *tmp = malloc((size_t)w * h * 4);
    if (!tmp) { rt_log("[tex] WARN: malloc %u KB failed for %ux%u, texture skipped\n", (unsigned)((size_t)w * h * 4 / 1024), w, h); return; }
    if (fmt_is_dxt(t->fmt)) dxt_to_rgba(t->fmt, src, tmp, w, h);
    else to_rgba(t->fmt, src, tmp, w * h);
    uint64_t prep_t1 = prep_t0 ? SDL_GetPerformanceCounter() : 0;
    if (g_audit_checks && t->fmt == FMT_DXT1 && gl_l == 0) {
        unsigned transparent = 0;
        for (uint32_t i = 0; i < w * h; i++) transparent += tmp[4 * i + 3] != 255;
        if (transparent) rt_log("[audit-format] DXT1 transparency: texture=%ux%u level=%d pixels=%u\n", t->w, t->h, l, transparent);
    }
#if defined(__vita__) || defined(SH4_PC_VITA_TEX)
    int alpha = fmt_is_dxt(t->fmt) ? t->fmt != FMT_DXT1 : t->fmt == FMT_A8R8G8B8 || t->fmt == FMT_A1R5G5B5 || t->fmt == FMT_A4R4G4B4 || t->fmt == FMT_A8 || t->fmt == FMT_A8L8;
    // alpha format but opaque: 565 keeps more colour. Medium/high also test uncompressed formats (SH3's
    // rooms are 512x512 A8R8G8B8, which the low level stores as 4444).
    // a texture rewritten every frame keeps the format it was given (no per-frame alpha scan, and its storage
    // stays valid for glTexSubImage2D); a quality change resets tfmt and decides again
    int decide = !t->tfmt || (gl_l == 0 && (t->ups <= 4 || !tex_sub_on()));
    if (alpha && (fmt_is_dxt(t->fmt) || texq >= 1) && decide) { uint8_t m = 255; for (uint32_t i = 0; i < w * h; i++) m &= tmp[4 * i + 3]; if (m == 255) alpha = 0; }
    // Preserve alpha precision separately from opaque texture storage. Laboratory
    // SH4_ALPHA32_MAX=512 raises only this threshold, unlike global TEX32.
    // The normal threshold remains 256; ALPHA16 still takes precedence.
    static int a16 = -1, tex32 = -1;
    static unsigned alpha32_max;
    if (!alpha32_max) {
        const char *value = getenv("SH4_ALPHA32_MAX");
        char *end = NULL;
        unsigned long limit = value ? strtoul(value, &end, 10) : 0;
        alpha32_max = value && end != value && !*end && (limit == 256 || limit == 512 || limit == 1024) ? (unsigned)limit : 256;
    }
    if (a16 < 0) a16 = getenv("SH4_ALPHA16") != NULL;
    if (tex32 < 0) { const char *e = getenv("SH4_TEX32"); tex32 = e && !strcmp(e,"1"); }
    if (decide) {
        unsigned amax = texq >= 1 && alpha32_max < 512 ? 512 : alpha32_max;
        int was = t->tfmt;
        t->tfmt = tex32 || texq == 2 ? 3 : !alpha ? 1 : (!a16 && w <= amax && h <= amax) ? 3 : 2;
        if (t->tfmt != was && !t->movie) rt_log("[texq] %ux%u fmt=%u q=%d -> %s\n", w, h, t->fmt, texq, t->tfmt == 1 ? "rgb565" : t->tfmt == 2 ? "rgba4444" : "rgba8");
    }
    alpha = t->tfmt != 1;   // every level of a texture shares level 0's format
    if (t->tfmt == 3) {
        up_image(t, gl_l, GL_RGBA, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
        if (prep_t0) {
            uint64_t end = SDL_GetPerformanceCounter();
            double scale = 1000.0 / (double)SDL_GetPerformanceFrequency();
            rt_log("[tex-prep] frame=%u %ux%u fmt=%u level=%d gpu_fmt=rgba8 decode=%.2f call=%.2f ms\n",
                   g_pframe, w, h, t->fmt, gl_l, (prep_t1 - prep_t0) * scale, (end - prep_t1) * scale);
        }
        free(tmp);
        return;
    }
    static const uint8_t bayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};   // 4x4 ordered dither hides the banding of the 16-bit conversion
    uint16_t *o = (uint16_t *)tmp;   // in-place write: the write index never exceeds the read index
    for (uint32_t i = 0, y = 0; y < h; y++) {
        const uint8_t *bd = bayer + 4 * (y & 3);
        for (uint32_t x = 0; x < w; x++, i++) {
            const uint8_t *p = tmp + 4 * i;
            unsigned d = bd[x & 3], r = p[0], g = p[1], b = p[2], a = p[3];
            if (alpha) {
                r += d; g += d; b += d;
                if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
                o[i] = (uint16_t)((r >> 4) << 12 | (g >> 4) << 8 | (b >> 4) << 4 | a >> 4);
            } else {
                r += d >> 1; g += d >> 2; b += d >> 1;
                if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
                o[i] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | b >> 3);
            }
        }
    }
    uint64_t prep_t2 = prep_t0 ? SDL_GetPerformanceCounter() : 0;
    up_image(t, gl_l, alpha ? GL_RGBA : GL_RGB, (GLsizei)w, (GLsizei)h, alpha ? GL_RGBA : GL_RGB,
             alpha ? GL_UNSIGNED_SHORT_4_4_4_4 : GL_UNSIGNED_SHORT_5_6_5, tmp);
    if (prep_t0) {
        uint64_t end = SDL_GetPerformanceCounter();
        double scale = 1000.0 / (double)SDL_GetPerformanceFrequency();
        rt_log("[tex-prep] frame=%u %ux%u fmt=%u level=%d gpu_fmt=%s decode=%.2f pack=%.2f call=%.2f ms\n",
               g_pframe, w, h, t->fmt, gl_l, alpha ? "rgba4444" : "rgb565",
               (prep_t1 - prep_t0) * scale, (prep_t2 - prep_t1) * scale, (end - prep_t2) * scale);
    }
#else
    up_image(t, gl_l, GL_RGBA, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
#endif
    free(tmp);
}

// ---------- vertex / index buffers ----------
M(buf, GetType) { HOSTFN; ComObj *o = com_get(ARG(1)); STDRET(1, o && o->kind == K_IB ? 7 : 6); }
uint32_t g_buf_ver;
static CPU *model_lock_scope, *model_unlock_scope;
static uint32_t model_lock_guest, model_unlock_guest, model_reader_guest;
static int model_bounds_cache_mode=-1;
static unsigned model_bounds_verify, model_bounds_verified, model_bounds_hits, model_bounds_misses;
typedef struct ModelUvCache {
    uint32_t count,key[10],valid;
    Sh4ModelUvStatus status;
    Sh4ModelUvPrepared uv[];
} ModelUvCache;
#define MODEL_UV_CACHE_BUDGET (512u<<10)
static unsigned model_uv_bytes,model_uv_verified,model_uv_hits,model_uv_misses;
static int model_uv_prefetch;

static void model_uv_release(Buffer *b) {
    ModelUvCache *cache=b->model_uv;
    if (cache) {
        unsigned bytes=(unsigned)sizeof *cache+cache->count*(unsigned)sizeof cache->uv[0];
        b->model_uv=NULL;free(cache);__atomic_fetch_sub(&model_uv_bytes,bytes,__ATOMIC_RELAXED);
    }
}

static int model_bounds_cache_enabled(void) {
    if (model_bounds_cache_mode<0) {
        const char *s=getenv("SH4_NATIVE_MODEL_UV_CACHE"),*v=getenv("SH4_MODEL_UV_CACHE_VERIFY");
        model_bounds_cache_mode=s && (!strcmp(s,"1") || !strcmp(s,"2")) ? atoi(s) : 0;
        model_bounds_verify=v ? (unsigned)strtoul(v,NULL,10) : 0;
        const char *prefetch=getenv("SH4_MODEL_UV_PREFETCH");
        model_uv_prefetch=prefetch && (!strcmp(prefetch,"1") || !strcmp(prefetch,"2")) ? atoi(prefetch) : 0;
    }
    return model_bounds_cache_mode;
}

#ifndef SH3_PORT  /* SH4-only wrappers around original SH4 functions (WRAPS table), unused by the SH3 build */
extern void F_00415ef0_orig(CPU *c),F_00415ee0_orig(CPU *c);
void nat_model_buffer_lock(CPU *c) {
    HOSTFN;
    // This exact GOG site locks a whole vertex buffer only to scan and copy
    // UVs; its output goes to the independent scratch buffer at f529b0.
    // Every other lock is conservatively a content mutation.
    int scope=model_bounds_cache_enabled() && c==g_main_cpu && !model_lock_scope &&
        c->esp<=g_mem_size-24 && R32(c->esp)==0x4290ac && !ARG(2) && !ARG(3) && !ARG(5);
    if (scope) { model_lock_scope=c;model_lock_guest=ARG(1);model_reader_guest=0; }
    F_00415ef0_orig(c);
    if (scope) { model_lock_scope=NULL;model_lock_guest=0; }
}
void nat_model_buffer_unlock(CPU *c) {
    HOSTFN;
    int scope=model_bounds_cache_enabled() && c==g_main_cpu && !model_unlock_scope &&
        c->esp<=g_mem_size-8 && R32(c->esp)==0x42928f;
    if (scope) { model_unlock_scope=c;model_unlock_guest=ARG(1); }
    F_00415ee0_orig(c);
    if (scope) { model_unlock_scope=NULL;model_unlock_guest=0;model_reader_guest=0; }
}

#endif

extern int nat_model_bounds(CPU *c),rt_native_model_bounds_enabled(void);
int d3d_model_bounds(CPU *c) {
    if (!model_bounds_cache_enabled() || !rt_native_model_bounds_enabled() || c!=g_main_cpu)
        return nat_model_bounds(c);
    HOSTFN;
    Buffer *b=com_get_kind(model_reader_guest,K_VB);
    uint32_t src=c->ecx,n=c->edx,sp=c->esp;
    uint64_t bytes=(uint64_t)n*64;
    if (!b || !b->com.refs || b->model_reader!=c || b->model_read_ver!=b->ver ||
        !n || src!=b->mem || bytes>b->size || src>g_mem_size || bytes>g_mem_size-src ||
        ((uint64_t)src<0xf529b0u+bytes && (uint64_t)src+bytes>0xf529b0u) ||
        sp<16 || sp>g_mem_size-72 || ((uint64_t)src<sp+72 && (uint64_t)src+bytes>sp-16))
        return nat_model_bounds(c);
    uint32_t initial[4]={R32(sp+0x34),R32(sp+0x1c),R32(sp+0x30),R32(sp+0x28)};
    int hit=b->model_bounds_n==n && !memcmp(initial,b->model_initial,sizeof initial);
    if (hit) {
        model_bounds_hits++;
        if (model_bounds_verified<model_bounds_verify) {
            if (!nat_model_bounds(c)) return 0;
            uint32_t actual[4]={R32(sp+0x34),R32(sp+0x1c),R32(sp+0x30),R32(sp+0x28)};
            int bad=memcmp(actual,b->model_extrema,sizeof actual)!=0;
            model_bounds_verified++;
            if (bad) { model_bounds_cache_mode=0;b->model_bounds_n=0; }
            if (bad || model_bounds_verified==1 || model_bounds_verified%10000==0 || model_bounds_verified==model_bounds_verify)
                rt_log("[model-bounds-cache] verified=%u/%u failed=%d hits=%u misses=%u vertices=%u\n",
                       model_bounds_verified,model_bounds_verify,bad,model_bounds_hits,model_bounds_misses,n);
            return 1;
        }
        W32(sp+0x34,b->model_extrema[0]);W32(sp+0x1c,b->model_extrema[1]);
        W32(sp+0x30,b->model_extrema[2]);W32(sp+0x28,b->model_extrema[3]);
        c->ecx=src+n*64;c->edi=0;W32(sp+0x20,c->ecx);
        return 1;
    }
    model_bounds_misses++;
    if (!nat_model_bounds(c)) return 0;
    b->model_bounds_n=n;memcpy(b->model_initial,initial,sizeof initial);
    b->model_extrema[0]=R32(sp+0x34);b->model_extrema[1]=R32(sp+0x1c);
    b->model_extrema[2]=R32(sp+0x30);b->model_extrema[3]=R32(sp+0x28);
    return 1;
}

extern int nat_model_uv(CPU *c),rt_native_model_uv_enabled(void);
static void model_uv_cpu_result(CPU *c,uint32_t src,uint32_t n,const Sh4ModelUvStatus *status) {
    rt_fcom(c,status->a,status->b);c->eax=c->edx=n;c->ecx=src+n*64;c->edi+=n*64;
}
int d3d_model_uv(CPU *c) {
    if (model_bounds_cache_enabled()!=2 || !rt_native_model_uv_enabled() || c!=g_main_cpu)
        return nat_model_uv(c);
    HOSTFN;
    Buffer *b=com_get_kind(model_reader_guest,K_VB);
    uint32_t sp=c->esp,src=c->ecx,dst=c->edi-28;
    if (!b || !b->com.refs || b->model_reader!=c || b->model_read_ver!=b->ver ||
        c->esi>g_mem_size-0x48 || sp<16 || sp>g_mem_size-72) return nat_model_uv(c);
    uint32_t n=R32(c->esi+0x44);uint64_t bytes=(uint64_t)n*64;
    if (!n || src!=b->mem || bytes>b->size || src>g_mem_size || bytes>g_mem_size-src ||
        dst>g_mem_size || bytes>g_mem_size-dst ||
        ((uint64_t)src<dst+bytes && (uint64_t)src+bytes>dst) ||
        ((uint64_t)src<sp+72 && (uint64_t)src+bytes>sp-16) ||
        ((uint64_t)dst<sp+72 && (uint64_t)dst+bytes>sp-16) ||
        ((uint64_t)dst<0x5b7b20 && (uint64_t)dst+bytes>0x5b7b08)) return nat_model_uv(c);
    double offset_x=rt_f32(R32(sp+0x40)),offset_y=rt_f32(R32(sp+0x44));
    if (!isfinite(offset_x) || !isfinite(offset_y)) return nat_model_uv(c);
    uint32_t key[10]={R32(sp+0x30),R32(sp+0x28),R32(sp+0x1c),R32(sp+0x24),R32(sp+0x10),
        R32(0x5b7b18),R32(0x5b7b14),R32(0x5b7b10),R32(0x5b7b08),R32(0x5b7b0c)};
    ModelUvCache *cache=b->model_uv;
    if (!cache || cache->count!=n) {
        if (n>(MODEL_UV_CACHE_BUDGET-sizeof *cache)/sizeof cache->uv[0]) return nat_model_uv(c);
        model_uv_release(b);
        unsigned allocation=(unsigned)sizeof *cache+n*(unsigned)sizeof cache->uv[0];
        unsigned old=__atomic_fetch_add(&model_uv_bytes,allocation,__ATOMIC_RELAXED);
        if (old>MODEL_UV_CACHE_BUDGET-allocation) {
            __atomic_fetch_sub(&model_uv_bytes,allocation,__ATOMIC_RELAXED);return nat_model_uv(c);
        }
        cache=malloc(allocation);
        if (!cache) { __atomic_fetch_sub(&model_uv_bytes,allocation,__ATOMIC_RELAXED);return nat_model_uv(c); }
        cache->count=n;cache->valid=0;b->model_uv=cache;
    }
    if (!cache->valid || memcmp(cache->key,key,sizeof key)) {
        model_uv_misses++;cache->valid=0;
        Sh4ModelUvParams params={rt_f32(key[0]),rt_f32(key[1]),rt_f32(key[2]),rt_f32(key[3]),rt_f32(key[4]),
            rt_f32(key[5]),rt_f32(key[6]),rt_f32(key[7]),rt_f64((uint64_t)key[8]|(uint64_t)key[9]<<32)};
        if (!sh4_model_uv_prepare(mb+src,n,&params,cache->uv,&cache->status)) return nat_model_uv(c);
        memcpy(cache->key,key,sizeof key);cache->valid=1;
    } else model_uv_hits++;
    if (model_uv_verified<model_bounds_verify) {
        CPU expected=*c;model_uv_cpu_result(&expected,src,n,&cache->status);
        if (!nat_model_uv(c)) return 0;
        int bad=memcmp(c,&expected,sizeof *c)!=0;
        for (uint32_t i=0;i<n && !bad;i++) {
            uint32_t words[2];sh4_model_uv_value(&cache->uv[i],&cache->status,offset_x,offset_y,words);
            bad=memcmp(mb+dst+i*64+24,words,sizeof words)!=0;
        }
        model_uv_verified++;
        if (bad) { model_bounds_cache_mode=0;b->model_bounds_n=0;cache->valid=0; }
        if (bad || model_uv_verified==1 || model_uv_verified%10000==0 || model_uv_verified==model_bounds_verify)
            rt_log("[model-uv-cache] verified=%u/%u failed=%d hits=%u misses=%u bytes=%u vertices=%u\n",
                   model_uv_verified,model_bounds_verify,bad,model_uv_hits,model_uv_misses,model_uv_bytes,n);
        return 1;
    }
    if (model_uv_prefetch==2) sh4_model_uv_apply_bulk(mb+src,mb+dst,n,cache->uv,&cache->status,offset_x,offset_y);
    else if (model_uv_prefetch) sh4_model_uv_apply_prefetched(mb+src,mb+dst,n,cache->uv,&cache->status,offset_x,offset_y);
    else sh4_model_uv_apply(mb+src,mb+dst,n,cache->uv,&cache->status,offset_x,offset_y);
    W32(sp-4,64);W32(sp-8,src+(n-1)*64);W32(sp-12,dst+(n-1)*64);W32(sp-16,0x429164);
    model_uv_cpu_result(c,src,n,&cache->status);W32(sp+0x20,c->ecx);W32(sp+0x14,n);
    return 1;
}

M(buf, Lock) {
    HOSTFN;
    Buffer *b = (Buffer *)com_get(ARG(1));
    prep_wait_use(b->use);
    b->ver = ++g_buf_ver;
    if (model_lock_scope==c && model_lock_guest==ARG(1) && b->com.kind==K_VB) {
        b->model_reader=c;b->model_read_ver=b->ver;model_reader_guest=ARG(1);
    } else {
        b->model_bounds_n=0;b->model_read_ver=0;b->model_reader=NULL;
        if (b->model_uv) b->model_uv->valid=0;
    }
    uint32_t off = ARG(2) < b->size ? ARG(2) : b->size, end = ARG(3) && off + ARG(3) < b->size ? off + ARG(3) : b->size;
    if (off < b->dlo || !b->dhi) b->dlo = off;   // ponytail: dirty range = union of the Locks since the last GPU upload
    if (end > b->dhi) b->dhi = end;
    if (b->com.kind == K_IB ? ++b->relocks >= 8 : b->gl && ++b->relocks >= 3) b->dyn = 1;
    W32(ARG(4), b->mem + ARG(2));
    STDRET(5, HR_OK);
}
M(buf, Unlock) {
    HOSTFN;Buffer *b=(Buffer *)com_get(ARG(1));
    if (model_unlock_scope!=c || model_unlock_guest!=ARG(1) || b->model_reader!=c || b->model_read_ver!=b->ver) {
        b->model_bounds_n=0;
        if (b->model_uv) b->model_uv->valid=0;
    }
    b->model_reader=NULL;b->model_read_ver=0;b->ver=++g_buf_ver;
    STDRET(1,HR_OK);
}
M(buf, GetDesc) {
    HOSTFN;
    Buffer *b = (Buffer *)com_get(ARG(1));
    uint32_t p = ARG(2);
    int ib = b->com.kind == K_IB;
    W32(p, ib ? b->fmt_or_fvf : 100); W32(p + 4, ib ? 7 : 6); W32(p + 8, b->usage); W32(p + 12, b->pool);
    W32(p + 16, b->size);
    if (!ib) W32(p + 20, b->fmt_or_fvf);
    STDRET(2, HR_OK);
}
const gfn vb_vt[] = {tex_QueryInterface, surf_AddRef, surf_Release, surf_GetDevice, surf_SetPrivateData,
                     surf_GetPrivateData, surf_FreePrivateData, tex_SetPriority, tex_GetPriority, tex_PreLoad,
                     buf_GetType, buf_Lock, buf_Unlock, buf_GetDesc};

Buffer *buf_create(uint32_t size, uint32_t usage, uint32_t fmt, uint32_t pool, int is_index) {
    Buffer *b = calloc(1, sizeof *b);
    b->size = size; b->usage = usage; b->fmt_or_fvf = fmt; b->pool = pool;
    b->dyn = (usage & 0x200) != 0;   // D3DUSAGE_DYNAMIC
    b->ver = ++g_buf_ver;
    b->mem = guest_calloc_reclaim(size ? size : 4);
    if (!b->mem) rt_fatal("D3D buffer: guest memory exhausted (%u bytes)", size);
    g_mem_vb += size;
    com_wrap(&b->com, is_index ? K_IB : K_VB, vb_vt, 14, is_index ? "IDirect3DIndexBuffer8" : "IDirect3DVertexBuffer8");
    return b;
}

// ---------- freeing ----------
// Game thread: the refcount rules stay here; destruction (GL, host struct) is replayed by the consumer (res_free).
void d3d_release(ComObj *o) {
    if (--o->refs > 0) return;
    switch (o->kind) {
    case K_TEXTURE: {
        Texture *t = (Texture *)o;
        if (g_dev)
            for (int s = 0; s < MAX_STAGES; s++)
                if (g_dev->tex[s] == t) return; // still bound (should not happen: SetTexture does AddRef)
        texfree_forget(t);
        prep_free(K_TEXTURE, t);
        break;
    }
    case K_SURFACE: {
        Surface *s = (Surface *)o;
        if (s->tex) { o->refs = 0; d3d_release(&s->tex->com); return; } // level: texture's counter
        if (s->is_backbuffer || (g_dev && (s == g_dev->depth))) { o->refs = 1; return; }
        if (s->pending) { d3d_release(&s->pending->com); s->pending = NULL; }
        prep_free(K_SURFACE, s);
        break;
    }
    case K_VB: case K_IB:
        prep_free(o->kind, o);
        break;
    default: break;
    }
}

// Consumer: all records issued before the FREE have been replayed. Guest frees are handed back to the game thread.
void res_free(int kind, void *p) {
    extern int g_att_stale;
    switch (kind) {
    case K_TEXTURE: {
        Texture *t = p;
        extern void gfx_target_deleted(GLuint ct);
#ifdef __vita__
        { void gfx_target_forget(Texture *t); gfx_target_forget(t); }
#endif
        if (t->gl) { if (t->usage & 1) gfx_target_deleted(t->gl); gfx_sampler_forget(t->gl); glDeleteTextures(1, &t->gl); g_att_stale++; }
        for (uint32_t l = 0; l < t->levels; l++) {
            Surface *s = t->lv[l];
            if (s->mem) g_mem_tex -= fmt_level_size(t->fmt, s->w, s->h);
            prep_gfree(s->com.guest, s->mem);
            free(s);
        }
        free(t->lv);
        prep_gfree(t->com.guest, 0);
        free(t);
        break;
    }
    case K_SURFACE: {
        Surface *s = p;
        g_att_stale++;
#ifdef __vita__
        { void gfx_depth_forget(Surface *s); gfx_depth_forget(s); }
#endif
        if (s->rb) glDeleteRenderbuffers(1, &s->rb);
        if (s->fbo_tex) { extern void gfx_target_deleted(GLuint ct); gfx_target_deleted(s->fbo_tex); gfx_sampler_forget(s->fbo_tex); glDeleteTextures(1, &s->fbo_tex); }
        prep_gfree(s->com.guest, s->mem);
        free(s);
        break;
    }
    case K_VB: case K_IB: {
        Buffer *b = p;
        model_uv_release(b);
        g_mem_vb -= b->size;
        if (b->gl) glDeleteBuffers(1, &b->gl);
        prep_gfree(b->com.guest, b->mem);
        free(b);
        break;
    }
    default: break;
    }
}

// ---------- free-after-upload of guest texture copies (SH3_TEXFREE=1, experimental) ----------
// The guest copy of a MANAGED, non-render-target texture is only needed to (re)upload it: SH3 does not read textures
// back (J4 census). Once the render side has replayed every record that used the texture (prep_use_done), nothing is
// dirty and the game has not locked it again for 2 presents, the copies of all levels are released on the game
// thread. A later lock gets fresh zeroed memory: logged, and the texture is then kept forever.
static Texture **tf_list; static unsigned tf_n, tf_cap; static int tf_on = -1; static unsigned tf_frame;
static uint64_t tf_freed_bytes; static unsigned tf_freed_tex, tf_relocks;
static int texfree_enabled(void) { if (tf_on < 0) tf_on = getenv("SH3_TEXFREE") && !strcmp(getenv("SH3_TEXFREE"), "1"); return tf_on; }
void texfree_locking(Texture *t) {
    t->locks++;
    if (t->freed) {
        t->freed = 0; t->keep = 1; tf_relocks++;
        rt_log("[texfree] relock after release: %ux%u fmt=%u levels=%u (kept from now on, %u relocks)\n", t->w, t->h, t->fmt, t->levels, tf_relocks);
    }
}
void texfree_unlocked(Texture *t) {
    if (!texfree_enabled() || t->cand || t->keep || t->pool != 1 || (t->usage & 1) || t->movie) return;
    if (tf_n == tf_cap) { tf_cap = tf_cap ? tf_cap * 2 : 256; tf_list = realloc(tf_list, tf_cap * sizeof *tf_list); }
    tf_list[tf_n++] = t; t->cand = 1; t->cand_locks = t->locks; t->cand_frame = tf_frame;
}
void texfree_forget(Texture *t) {
    if (!t->cand) return;
    for (unsigned i = 0; i < tf_n; i++) if (tf_list[i] == t) { tf_list[i] = tf_list[--tf_n]; break; }
    t->cand = 0;
}
void texfree_present(void) {
    tf_frame++;
    if (!texfree_enabled()) return;
    for (unsigned i = 0; i < tf_n;) {
        Texture *t = tf_list[i];
        if (t->locks != t->cand_locks) { t->cand_locks = t->locks; t->cand_frame = tf_frame; i++; continue; }
        if (tf_frame - t->cand_frame < 2 || __atomic_load_n(&t->dirty, __ATOMIC_ACQUIRE) || !__atomic_load_n(&t->gl, __ATOMIC_ACQUIRE)
            || !prep_use_done(t->use) || t->movie) { i++; continue; }
        uint64_t bytes = 0;
        for (uint32_t l = 0; l < t->levels; l++) {
            Surface *s = t->lv[l];
            if (!s->mem || s->pending) continue;
            uint32_t size = fmt_level_size(s->fmt, s->w, s->h);
            gheap_free(s->mem); s->mem = 0; g_mem_tex -= size; bytes += size;
        }
        t->freed = 1; t->cand = 0; tf_list[i] = tf_list[--tf_n];
        tf_freed_bytes += bytes; tf_freed_tex++;
        if (tf_freed_tex <= 3 || tf_freed_tex % 100 == 0)
            rt_log("[texfree] released %ux%u fmt=%u (%llu KB); total %u textures, %llu KB\n", t->w, t->h, t->fmt,
                   (unsigned long long)(bytes >> 10), tf_freed_tex, (unsigned long long)(tf_freed_bytes >> 10));
    }
}
