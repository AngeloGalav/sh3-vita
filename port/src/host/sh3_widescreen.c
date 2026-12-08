// SH3 widescreen at the port's render size (960x544 on the Vita).
//
// Port of ThirteenAG's SilentHill3.WidescreenFix (GPL-3.0, github.com/ThirteenAG/WidescreenFixesPack)
// to the static recompiler, following the approach of sh3-nx (cutarev/sh3-nx): what the original
// fix patches mid-function lives in tools/patch_exe.py; what it hooks as whole functions is here,
// wired through the WRAPS/OVERRIDES tables of recomp/x86rec.py. The addresses and the geometry
// were cross-checked against the 2003 exe and against sh3-nx's src/game/sh3.c.
//
// The game draws the 3D view with two scale factors (horizontal 0x43AB80, vertical 0x43ABC0) and
// lays its 2D out in the PS2's 512x448 screen, converted to render-target pixels by gsx/gsy
// (0x682BA0/0x682BD0). At a wide render size: the gameplay camera widens (Hor+), cutscenes keep
// their 4:3 width and lose height instead of showing borders (the borders themselves are zeroed
// by patch_exe.py), and the 2D (menus, HUD, text) stays in a centred 4:3 area; elements meant to
// span the whole screen (fades, backdrops, effects positioned from the 3D view) keep the full
// mapping, identified by the call's return address like the original fix does.
//
// The render size is the window's drawable size: 960x544 on the Vita, the host window (960x544
// by default). The device and the game's display-mode globals are forced to it at every
// CreateDevice/Reset and at the game's own mode setters, so disp.ini and the Options resolution
// row cannot change it (the row is locked to the same size in the d3d8/win32 shims).
#include "rt.h"
#include "d3d8/d3d8.h"
#include <stdio.h>
#include <stdlib.h>

void plat_drawable_size(int *w, int *h);

// The port's render size, in pixels.
void sh3_ws_size(int *w, int *h) {
    int dw = 0, dh = 0;
    plat_drawable_size(&dw, &dh);
    if (dw <= 0 || dh <= 0) { dw = 960; dh = 544; }
    *w = dw; *h = dh;
}

static double ws_aspect(void) {
    int w, h; sh3_ws_size(&w, &h);
    return (double)w / (double)h;
}
static double ws_fov(void) { return (4.0 / 3.0) / ws_aspect(); }  // 1 at 4:3, < 1 when wide

// ---- forcing the render size on the game ----
// 0x72C780/84: the display mode the game wants; 0x72C788/8C: the size it lays the 2D and its
// render targets out in (0x416900/0x416910 return these; gsx/gsy read the width through them).
// Both feed the D3DPRESENT_PARAMETERS at 0x72C664.
#define MODE_W 0x72c780u
#define MODE_H 0x72c784u
#define RT_W   0x72c788u
#define RT_H   0x72c78cu

static void force_mode(CPU *c) {
    HOSTFN;
    int w, h; sh3_ws_size(&w, &h);
    W32(MODE_W, (uint32_t)w); W32(MODE_H, (uint32_t)h);
    W32(RT_W, (uint32_t)w);   W32(RT_H, (uint32_t)h);
}

extern void F_004193a0_orig(CPU *c);
void nat_ws_create(CPU *c) { force_mode(c); F_004193a0_orig(c); }     // creates the device
extern void F_00419760_orig(CPU *c);
void nat_ws_reset(CPU *c)  { force_mode(c); F_00419760_orig(c); }     // resets it after a mode change

// set display mode (w, h) / set the 2D and render-target size (w, h): override the arguments.
extern void F_00416ae0_orig(CPU *c);
void nat_ws_setmode(CPU *c) {
    HOSTFN;
    int w, h; sh3_ws_size(&w, &h);
    W32(c->esp + 4, (uint32_t)w); W32(c->esp + 8, (uint32_t)h);
    F_00416ae0_orig(c);
}
extern void F_00416b70_orig(CPU *c);
void nat_ws_set2d(CPU *c) {
    HOSTFN;
    int w, h; sh3_ws_size(&w, &h);
    W32(c->esp + 4, (uint32_t)w); W32(c->esp + 8, (uint32_t)h);
    F_00416b70_orig(c);
}

// ---- the 3D camera ----
// FUN_0043ab80 returns the horizontal scale, FUN_0043abc0 the vertical one, in ST(0).
// Gameplay widens the view (Hor+); a cutscene (flag 0x81FAB5) keeps the 4:3 width and loses
// height instead. The picked-up item and the mouse cursor keep the 4:3 width (their calls return
// to 0x599c29 / 0x4ddb98).
#define CUTSCENE_FLAG 0x81fab5u

extern void F_0043ab80_orig(CPU *c);
void nat_ws_scalex(CPU *c) {
    HOSTFN;
    uint32_t from = R32(c->esp);
    F_0043ab80_orig(c);
    if (!R8(CUTSCENE_FLAG) && from != 0x599c29u && from != 0x4ddb98u)
        ST(0) *= ws_fov();
}
extern void F_0043abc0_orig(CPU *c);
void nat_ws_scaley(CPU *c) {
    HOSTFN;
    F_0043abc0_orig(c);
    if (R8(CUTSCENE_FLAG)) ST(0) /= ws_fov();
}

// ---- the 2D ----
// float gsx(int x) (FUN_00682ba0, replaced whole): the 2D x, in 1/16 units around 2048, to
// render-target pixels. The interface keeps a centred 4:3 area (width h*4/3); the elements meant
// to span the screen keep the original full-width mapping, matched by the call's return address
// (ThirteenAG's list of stretched call sites, verified against this exe: all 16 call gsx).
static const uint32_t full_width_calls[] = {
    0x468B8A, 0x468BDF, 0x468C25, 0x468C71, 0x468E31, 0x468E78, 0x468EB7, 0x468F0C,
    0x47A684, 0x47A6D8, 0x47A726, 0x47A771, 0x47A7B9, 0x49FAF0, 0x5F6D27, 0x5F80F4,
};

// The map screen spans the screen too. Its sprites are drawn by the game's shared 2D sprite
// drawers (FUN_004dc770, FUN_004ddae0), so they cannot be matched by caller. Two signals, both
// true only while the map is on screen: the map's page list (0xbb65c0) is live while the player
// cursor, the page arrows and the room markers draw, and the map itself is the square parchment
// sprite, drawn one frame-step earlier: it covers the whole PS2 width and overflows the 448
// height (notes and pictures stop at the 4:3 height, so they keep the centred area). The map
// then spans the screen at every zoom level; its content stretches horizontally with the
// parchment, like the full-screen backdrops already do.
// The menu backdrops (title, content warning, load/save) have the parchment's size too, so the
// map is told apart by the game's mode (0xbcc660: 9 map, 1 title, 18 load/save). They keep the
// centred 4:3 area unless the player picks 16:9 (Options > Configuration > Backgrounds).
#define MAP_PAGE_LIST 0xbb65c0u
#define GAME_MODE     0xbcc660u
#define MODE_MAP      9u
static const uint32_t sprite_draw_calls[] = { 0x4dc954, 0x4dc979, 0x4dc99e, 0x4dc9c3 };

// The sprite drawer keeps the sprite in esi: corners at +0xC..+0x12 (int16, 1/16 units around
// 2048); the flag 0x80 at +0x42 means four corners at +0xC..+0x1A instead of two.
static int map_parchment(CPU *c) {
    HOSTFN;
    uint32_t s = c->esi;
    int32_t x0 = (int16_t)R16(s + 0xC), y0 = (int16_t)R16(s + 0xE),
            x1 = (int16_t)R16(s + 0x10), y1 = (int16_t)R16(s + 0x12);
    if (R16(s + 0x42) & 0x80) {
        int32_t xs[4] = { x0, x1, (int16_t)R16(s + 0x14), (int16_t)R16(s + 0x18) };
        int32_t ys[4] = { y0, y1, (int16_t)R16(s + 0x16), (int16_t)R16(s + 0x1A) };
        x0 = x1 = xs[0]; y0 = y1 = ys[0];
        for (int i = 1; i < 4; i++) {
            if (xs[i] < x0) x0 = xs[i];
            if (xs[i] > x1) x1 = xs[i];
            if (ys[i] < y0) y0 = ys[i];
            if (ys[i] > y1) y1 = ys[i];
        }
    }
    if (x0 > x1) { int32_t t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int32_t t = y0; y0 = y1; y1 = t; }
    return x0 <= -4096 + 64 && x1 >= 4096 - 64 && y0 <= -3584 - 64 && y1 >= 3584 + 64;
}

// 0 = 4:3 (default), 1 = 16:9 (stretched); sh3port.ini, Options > Configuration (sh3_texq_menu.c)
static volatile int g_bg_wide = -1;
int bg_get(void) {
    if (g_bg_wide < 0) { int bg_ini_value(void); g_bg_wide = bg_ini_value() == 1; }
    return g_bg_wide;
}
void bg_set(int wide) { g_bg_wide = wide != 0; }

void nat_ws_gsx(CPU *c) {
    HOSTFN;
    uint32_t from = R32(c->esp);
    int32_t x = (int32_t)R32(c->esp + 4);
    int full = 0;
    for (unsigned i = 0; i < sizeof full_width_calls / sizeof *full_width_calls; i++)
        full |= from == full_width_calls[i];
    int map = R32(GAME_MODE) == MODE_MAP;
    full |= map && R32(MAP_PAGE_LIST) != 0;
    if (!full && (map || bg_get()))
        for (unsigned i = 0; i < sizeof sprite_draw_calls / sizeof *sprite_draw_calls; i++)
            if (from == sprite_draw_calls[i]) { full = map_parchment(c); break; }
    double a = ws_aspect();
    double w = (double)(int32_t)rt_guest_call(c, 0x402ba0, 0);   // the render target's width
    double left = full ? 256.0 : 192.0 * a, scale = full ? 1.0 / 512.0 : 1.0 / (384.0 * a);
    FPUSH(w * ((double)x * rt_f32(R32(0x68e6e0)) - rt_f32(R32(0x68e6dc)) + left) * scale);
    c->esp += 4;   // ret (cdecl: the caller pops the argument)
}

// ---- the 3D scene's size ----
// The game draws the 3D scene into its own textures ([0x72bfd0] x [0x72bfd4]) and stretches them over the screen. It
// sets 512x512 twice at boot (FUN_00402b60 from 0x402a21, FUN_00402e00 from 0x5eef34), and its Options row "Rendering
// Resolution" offers PC sizes (FUN_005e26d0 fills the list) that it saves in disp.ini, which the port does not read.
// The list is the port's own here, the choice is kept in sh3port.ini and put back at boot.
static const uint16_t RES[][2] = {{512, 512}, {640, 368}, {720, 408}, {848, 480}, {960, 544}};
#define RES_N       5
#define RES_DEFAULT 2
static int res_saved(void) {
    int res_ini_value(void);
    int q = res_ini_value();
    const char *e = getenv("SH3_RES");
    unsigned w, h;
    if (e && sscanf(e, "%ux%u", &w, &h) == 2)
        for (int i = 0; i < RES_N; i++) if (RES[i][0] == w && RES[i][1] == h) return i;
    return q >= 0 && q < RES_N ? q : RES_DEFAULT;
}
extern void F_00402b60_orig(CPU *c);
void nat_res_init(CPU *c) {     // (w, h): sets the size, before the textures are made
    HOSTFN;
    int i = res_saved();
    W32(c->esp + 4, RES[i][0]); W32(c->esp + 8, RES[i][1]);
    rt_log("[res] 3D scene %ux%u\n", RES[i][0], RES[i][1]);
    F_00402b60_orig(c);
}
extern void F_00402e00_orig(CPU *c);
void nat_res_set(CPU *c) {      // (w, h): changes the size and makes the textures again
    HOSTFN;
    uint32_t ret = R32(c->esp), w = R32(c->esp + 4), h = R32(c->esp + 8);
    if (ret == 0x5eef39u) {     // boot
        int i = res_saved();
        W32(c->esp + 4, RES[i][0]); W32(c->esp + 8, RES[i][1]);
    } else {
        void res_ini_save(int q);
        for (int i = 0; i < RES_N; i++) if (RES[i][0] == w && RES[i][1] == h && i != res_saved()) res_ini_save(i);
        rt_log("[res] 3D scene %ux%u (chosen)\n", w, h);
    }
    F_00402e00_orig(c);
}
// FUN_005f2fc0 keeps a copy of the scene for the pause screen (texture [0xbcc71c], drawn with u, v up to [0xbcc728],
// [0xbcc72c] = 1). D3DX rounds the texture up to powers of two, so for other sizes the copy fills only a part of it.
extern void F_005f2fc0_orig(CPU *c);
void nat_pause_copy(CPU *c) {
    HOSTFN;
    F_005f2fc0_orig(c);
    uint32_t r = c->eax;
    Texture *t = R32(0xbcc71cu) ? com_get_kind(R32(0xbcc71cu), K_TEXTURE) : NULL;
    uint32_t w = R32(0x72bfd0u), h = R32(0x72bfd4u);
    if (t && w && h && w <= t->w && h <= t->h) {
        W32(0xbcc728u, rt_u32f((float)w / (float)t->w));
        W32(0xbcc72cu, rt_u32f((float)h / (float)t->h));
    }
    c->eax = r;
}
// FUN_005e26d0 (list object in edi: [0] array of {w, h, 0}, [4] count, [8..] applied, [0x14..] selected, [0x20] index)
void nat_res_list(CPU *c) {
    HOSTFN;
    uint32_t o = c->edi, sp = c->esp;
    if (R32(o)) rt_guest_call(c, 0x662832, 1, R32(o));             // free
    uint32_t a = rt_guest_call(c, 0x662f9b, 1, RES_N * 12);        // malloc
    W32(o, a);
    mb[o + 0x24] = 0;
    W32(o + 4, a ? RES_N : 0);
    int sel = 0;
    for (int i = 0; a && i < RES_N; i++) {
        W32(a + 12u * (unsigned)i, RES[i][0]); W32(a + 12u * (unsigned)i + 4, RES[i][1]); W32(a + 12u * (unsigned)i + 8, 0);
        if (RES[i][0] == R32(o + 8) && RES[i][1] == R32(o + 0xc)) sel = i;
    }
    W32(o + 0x20, (uint32_t)sel);
    if (a) for (unsigned k = 0; k < 12; k += 4) W32(o + 0x14 + k, R32(a + 12u * (unsigned)sel + k));
    mb[0xbcc19au] = a != 0;                                        // the row can be selected
    c->edi = o;
    c->esp = sp + 4;   // ret
}

// The cave 0x401ed8, called from 0x5f1d15 in place of `fstp [ecx-0x18]; fld st(0)`: the low-health
// cross in the lower right corner keeps its place in the 4:3 area instead of riding the wide edge.
void nat_ws_health(CPU *c) {
    HOSTFN;
    double x = ST(0);
    FPOP();
    int w, h; sh3_ws_size(&w, &h);
    double v = x * ws_fov() + ((double)w - (double)h * 4.0 / 3.0);
    W32(c->ecx - 0x18, rt_u32f((float)v));
    FPUSH(ST(0));
    c->esp += 4;   // ret
}

// ---- Options: L / R switch the Configuration pages ----
// The Configuration page (FUN_005e68f0) shows its rows in three pages (row ids 0x00-0x0A,
// 0x0B-0x15, 0x16-0x1C) and switches them on input state 7/8 (FUN_005e3380 fills the byte at
// 0xbcc17c from the keyboard table; the mouse arrows 0x1e/0x1f raise the same states). The Vita
// pad has no binding that reaches 7/8, so the pages could not be changed on the console. Wrap the
// page's input poll: on a fresh L/R press with no other input this frame, raise the state.
#define OPT_INPUT_STATE 0xbcc17cu

extern int g_sh3_pad_l, g_sh3_pad_r;   // held state of the pad's L/R, set by dinput.c each pad poll

extern void F_005e3380_orig(CPU *c);
void nat_opt_page_lr(CPU *c) {
    HOSTFN;
    F_005e3380_orig(c);
    static int prev_l, prev_r;
    int l = g_sh3_pad_l, r = g_sh3_pad_r;
    if (mb[OPT_INPUT_STATE] == 0) {
        if (l && !prev_l) mb[OPT_INPUT_STATE] = 7;
        else if (r && !prev_r) mb[OPT_INPUT_STATE] = 8;
    }
    prev_l = l; prev_r = r;
}
