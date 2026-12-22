// SH3 Options > Configuration: the "Screen Mode" row (full screen / window, meaningless on a port and greyed out
// there) becomes a "Textures" row that picks the texture quality (texq_get/texq_set in d3d8/resource.c).
//
// nat_cfg_texq replaces FUN_005e62a0, the row handler called once per frame by the Configuration page
// (FUN_005e68f0). It is the original routine with three values instead of two:
//   - left/right (input state 0xbcc17c = 6/5, or the mouse arrows 0x20/0x21) changes the pending value,
//   - confirm (state 1) applies it and saves it to sh3port.ini,
//   - a pending value different from the applied one sets the row's "changed" bit (0x800000 of 0xbcc1dc),
//     like the game's own rows, and the same game routines draw the label, value, arrows and help line.
// The game's screen-mode byte (0xbcc1b6) and its apply calls (0x4023d0/0x4023e0) are no longer touched.
// nat_cfg_fog does the same for FUN_005e6040, the "Resolution" row (the port has the single 960x544 mode): it becomes
// a "Fog" row, the size the fog and particle sprites are drawn at (fogq_get/fogq_set in d3d8/draw.c).
// The label/help messages (0x8b/0x8c, and 0x89/0x8a for the fog) are rewritten in the loaded option message bank (0xb577f0) for the
// Latin-script languages; Japanese/Korean/Chinese keep the "Screen Mode" label (other encoding).
#include "rt.h"
#include "win32/win32.h"
#include <SDL.h>
#include <stdio.h>
#include <string.h>

int texq_get(void);
void texq_set(int q);
int fogq_get(void);
void fogq_set(int q);
int bg_get(void);
void bg_set(int wide);
int pace_get(void);
void pace_set(int m);

#define SEL_ITEM    0xbcc178u   // selected row id
#define INPUT_STATE 0xbcc17cu   // 1 confirm, 5 right, 6 left
#define ROW_ENABLED 0xbcc182u   // [row id] != 0: selectable
#define ROW_CHANGED 0xbcc1dcu   // bit per row: pending != applied
#define MSG_BANK    0xb577f0u

static const char *const Q_VALUES[] = {"\\hLow", "\\hMedium", "\\hHigh"};
static const char *const BG_VALUES[] = {"\\h4:3", "\\h16:9"};
static const char *const FPS_VALUES[] = {"\\hLocked 30/20", "\\hUnlocked 30", "\\hUnlocked 60"};
typedef struct {
    uint32_t id, msg, help;             // row id; label and help messages
    int (*get)(void);
    void (*set)(int);
    const char *key;                    // sh3port.ini
    struct { const char *orig, *label, *help; } l[5];   // per language; `orig` is the help text in the game's bank
    const char *const *values;
    int nvalues, pending;
    uint32_t last_ms, gvals[3];         // gvals: guest copies of values
    const char *const (*vhelp)[3];      // per language, one help text per value (draw_help); NULL: l[].help
    int logged;                         // vhelp rows: relabelled once in the log
} Row;
static Row g_row_tex = {0x17, 0x8b, 0x8c, texq_get, texq_set, "textures", {
    {"Set Full / Windowed Screen", "Textures", "Set texture quality"},
    {"Regler plein ecran/fenetre", "Textures", "Qualite des textures"},
    {"Vollbild/ Fensterdarstellung ", "Texturen", "Texturqualitaet"},
    {"Imposta Schermo Intero / Finestra", "Texture", "Qualita delle texture"},
    {"Ponga la Pantalla Llena / Ventana", "Texturas", "Calidad de texturas"}}, Q_VALUES, 3, -1};
static Row g_row_fog = {0x16, 0x89, 0x8a, fogq_get, fogq_set, "fog", {
    {"Adjust Display Area", "Fog", "Set fog quality"},
    {"Ajuster l'aire d'affichage", "Brouillard", "Qualite du brouillard"},
    {"Bildschirm zentrieren", "Nebel", "Nebelqualitaet"},
    {"Regola la Dimensione dello Schermo", "Nebbia", "Qualita della nebbia"},
    {"Ajuste la Zona del Despliegue", "Niebla", "Calidad de la niebla"}}, Q_VALUES, 3, -1};
// The "Lensflare Quality" row (its setting is the probe switch that sh3_lensflare.c answers): the shape of the menu backdrops.
static Row g_row_bg = {0x1a, 0x8f, 0x92, bg_get, bg_set, "backgrounds", {
    {"Set Lensflare Quality", "Backgrounds", "Set background shape"},
    {"Regler la qualit\xe9 de la lentille", "Fonds d'ecran", "Format des fonds d'ecran"},
    {"Qualit\xe4t der Lens Flare Effekte einstellen", "Hintergruende", "Format der Hintergruende"},
    {"Imposta Qualit\xe0 Lensflare", "Sfondi", "Formato degli sfondi"},
    {"La Calidad de Lensflare fija", "Fondos", "Formato de los fondos"}}, BG_VALUES, 2, -1};
static const char *const FPS_HELP[5][3] = {
    {"30 fps, or a steady 20 in heavy areas", "Up to 30 fps, may vary in heavy areas", "Up to 60 fps, varies the most"},
    {"30 ips, ou 20 stables si la zone est lourde", "Jusqu'a 30 ips, variable si la zone est lourde", "Jusqu'a 60 ips, le plus variable"},
    {"30 fps, oder stabile 20 in schweren Szenen", "Bis 30 fps, schwankt in schweren Szenen", "Bis 60 fps, schwankt am meisten"},
    {"30 fps, o 20 fissi nelle zone pesanti", "Fino a 30 fps, variabile nelle zone pesanti", "Fino a 60 fps, il meno stabile"},
    {"30 fps, o 20 fijos en zonas pesadas", "Hasta 30 fps, variable en zonas pesadas", "Hasta 60 fps, el menos estable"}};
// The "Gamma Correction" row (FUN_005e3f90 opened the PC gamma screen; the gamma stays as saved): the frame pacing
// mode (pace_get/pace_set in sh3_pace.c). Labels fit the original messages' room (0x8d/0x8e, all five languages).
static Row g_row_fps = {0x19, 0x8d, 0x8e, pace_get, pace_set, "framerate", {
    {"Adjust Brightness", "Frame Rate", "Set frame pacing"},
    {"Ajuster luminosit\xe9", "Images/sec", "Cadence d'image"},
    {"Helligkeit einstellen", "Bildrate", "Bildrate einstellen"},
    {"Aggiusta Luminosit\xe0", "Frame Rate", "Imposta frame rate"},
    {"Ajuste el Brillo", "Fotogramas", "Ritmo de imagen"}}, FPS_VALUES, 3, -1, 0, {0}, FPS_HELP};

// ---- persistence: sh3port.ini (game folder, or the SH3_SAVE_DIR overlay) ----
static int ini_value(const char *key) {   // 0..2, -1 when absent
    char path[700], line[64];
    size_t n = strlen(key);
    w32_host_path("sh3port.ini", path, sizeof path);
    FILE *f = fopen(path, "rb");
    int q = -1;
    if (!f) return -1;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, n) && line[n] == '=') q = line[n + 1] - '0';
    fclose(f);
    return q >= 0 && q <= 9 ? q : -1;
}
int texq_ini_value(void) { return ini_value("textures"); }   // called once by texq_get before the env default
int fogq_ini_value(void) { int q = ini_value("fog"); return q <= 2 ? q : -1; }        // called once by fogq_get before the env default
int bg_ini_value(void) { return ini_value("backgrounds"); }
int res_ini_value(void) { return ini_value("resolution"); }   // index in RES (sh3_widescreen.c)
int framerate_ini_value(void) { return ini_value("framerate"); }   // called once by sh3_pace.c
static void ini_save(const char *key, int q) {   // the other keys keep their saved values
    static const char *const KEYS[] = {"textures", "fog", "backgrounds", "resolution", "framerate"};
    enum { NK = sizeof KEYS / sizeof *KEYS };
    int v[NK];
    char path[700];
    for (int i = 0; i < NK; i++) v[i] = strcmp(KEYS[i], key) ? ini_value(KEYS[i]) : q;
    w32_host_path_w("sh3port.ini", path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) { rt_log("[options] cannot write %s\n", path); return; }
    for (int i = 0; i < NK; i++) if (v[i] >= 0) fprintf(f, "%s=%d\n", KEYS[i], v[i]);
    fclose(f);
    rt_log("[options] saved %s=%d to %s\n", key, q, path);
}
void res_ini_save(int q) { ini_save("resolution", q); }

// ---- message bank relabel ----
static void enc(uint8_t *d, const char *s) {   // option-bank text: header 00 80, ASCII - 0x20, space 0, end ff ff
    *d++ = 0x00; *d++ = 0x80;
    for (; *s; s++) *d++ = *s == ' ' ? 0 : (uint8_t)(*s - 0x20);
    *d++ = 0xff; *d = 0xff;
}
static int msg_is(const uint8_t *m, const char *s) {
    if (m[0] != 0x00 || m[1] != 0x80) return 0;
    m += 2;
    for (; *s; s++, m++) if (*m != (*s == ' ' ? 0 : (uint8_t)(*s - 0x20))) return 0;
    return m[0] == 0xff && m[1] == 0xff;
}
static size_t msg_len(const uint8_t *m, size_t max) {   // bytes before the ff ff terminator
    for (size_t i = 0; i + 1 < max; i++) if (m[i] == 0xff && m[i + 1] == 0xff) return i;
    return 0;
}
static void relabel(Row *r) {
    uint8_t *bank = g_mem + MSG_BANK;
    uint16_t n;
    memcpy(&n, bank, 2);
    if (n <= r->msg + 3 || n > 400) return;
    uint16_t o_l, o_h;
    memcpy(&o_l, bank + 2 + 2 * r->msg, 2);
    memcpy(&o_h, bank + 2 + 2 * r->help, 2);
    uint8_t *ml = bank + 2u * o_l, *mh = bank + 2u * o_h;
    for (unsigned i = 0; i < 5; i++) {
        if (!msg_is(mh, r->l[i].orig)) continue;
        size_t room_l = msg_len(ml, 128), room_h = msg_len(mh, 128);
        if (strlen(r->l[i].label) + 2 <= room_l) enc(ml, r->l[i].label);
        if (!r->vhelp && strlen(r->l[i].help) + 2 <= room_h) enc(mh, r->l[i].help);
        if (!r->logged) rt_log("[options] Configuration row 0x%x relabelled (%s)\n", r->id, r->l[i].label);
        r->logged = r->vhelp != NULL;   // the others stop matching `orig` once rewritten
        return;
    }
}

static uint32_t call(CPU *c, uint32_t fn, int n, uint32_t a, uint32_t b, uint32_t c3, uint32_t d, uint32_t e) {
    return rt_guest_call(c, fn, n, a, b, c3, d, e);
}

// Help line of a row with one text per value. The text may be longer than the bank's own message, so it is there only
// for the draw call (0x5e3130 looks the message up and draws it at once); the bytes it covers are put back.
static void draw_help(CPU *c, Row *r, int q) {
    uint8_t *bank = g_mem + MSG_BANK, keep[96];
    uint16_t n, o;
    memcpy(&n, bank, 2);
    uint8_t *mh = NULL;
    const char *t = NULL;
    if (r->vhelp && n > r->msg + 3 && n <= 400) {
        memcpy(&o, bank + 2 + 2 * r->help, 2);
        mh = bank + 2u * o;
        for (unsigned i = 0; i < 5 && !t; i++) if (msg_is(mh, r->l[i].orig)) t = r->vhelp[i][q];
        if (t && strlen(t) + 4 <= sizeof keep) { memcpy(keep, mh, sizeof keep); enc(mh, t); } else t = NULL;
    }
    c->eax = 1; c->ecx = 5; c->edx = r->id;
    call(c, 0x5e3130, 1, r->help, 0, 0, 0, 0);
    if (t) memcpy(mh, keep, sizeof keep);
}

// One row: no arguments, returns with ret. Its line is at y = id * 25 - 454, like the game's own rows.
static void row_frame(CPU *c, Row *r) {
    HOSTFN;
    uint32_t ret_sp = c->esp, y = r->id * 25 - 454;
    c->esp -= 0x80;                       // scratch: two 32-byte text extents + the 16-byte arrow box
    uint32_t ext = c->esp, box = c->esp + 0x60;
    int nv = r->nvalues;
    if (!r->gvals[0]) for (int i = 0; i < nv; i++) r->gvals[i] = gstrdup(r->values[i]);
    uint32_t now = SDL_GetTicks();
    if (r->pending < 0 || now - r->last_ms > 250) r->pending = r->get();   // page (re)entered: show the applied value
    r->last_ms = now;
    relabel(r);
    mb[ROW_ENABLED + r->id] = 1;
    int w[3], wmax = 0;
    for (int i = 0; i < nv; i++) {
        uint32_t gl = call(c, 0x5ff8a0, 1, r->gvals[i], 0, 0, 0, 0);
        call(c, 0x5f9da0, 2, ext, gl, 0, 0, 0);
        w[i] = (int32_t)R32(ext);
        if (w[i] > wmax) wmax = w[i];
    }
    int q = r->pending;
    int8_t sel = (int8_t)mb[SEL_ITEM];
    if (sel == (int8_t)r->id) {
        call(c, 0x601940, 0, 0, 0, 0, 0, 0);
        call(c, 0x601970, 5, 0x100, y, 0x122, y + 0x1c, 0x20);
        call(c, 0x601970, 5, (uint32_t)(wmax + 0x13e), y, (uint32_t)(wmax + 0x15c), y + 0x1c, 0x21);
        uint32_t hit = call(c, 0x601a40, 0, 0, 0, 0, 0, 0);
        if (hit && (hit == 0x20 || hit == 0x21) && call(c, 0x600bc0, 0, 0, 0, 0, 0, 0))
            mb[INPUT_STATE] = hit == 0x20 ? 6 : 5;
        uint8_t st = mb[INPUT_STATE];
        if (st == 1) {
            call(c, 0x46cd50, 3, 3, 0x3f800000u, 0, 0, 0);
            if (q != r->get()) { r->set(q); ini_save(r->key, q); }
        } else if (st == 5 || st == 6) {
            call(c, 0x46cd50, 3, 5, 0x3f800000u, 0, 0, 0);
            q = st == 5 ? (q + 1) % nv : (q + nv - 1) % nv;
        }
        memset(mb + box, 0, 0x10);
        W16(box + 2, (uint16_t)((y - 240) * 16));
        mb[box + 4] = 1; mb[box + 5] = 1;
        W32(box + 8, (uint32_t)(((wmax + 0x58) * 0x10) / 2));
        W32(box + 0xc, (uint32_t)wmax);
        call(c, 0x5e3960, 1, box, 0, 0, 0, 0);
    }
    uint32_t chg = R32(ROW_CHANGED);
    W32(ROW_CHANGED, q != r->get() ? chg | (1u << r->id) : chg & ~(1u << r->id));
    c->ecx = r->id;
    int state = (int)call(c, 0x5e3660, 0, 0, 0, 0, 0, 0);
    int x = (wmax - w[q]) / 2;
    if (state == 5) {
        c->eax = 6; call(c, 0x5e3c60, 3, r->gvals[q], (uint32_t)(x + 0x130), y + 2, 0, 0);
        c->eax = 5; call(c, 0x5e3c60, 3, r->gvals[q], (uint32_t)(x + 0x12c), y - 2, 0, 0);
    } else {
        c->eax = (uint32_t)state; call(c, 0x5e3c60, 3, r->gvals[q], (uint32_t)(x + 0x12e), y, 0, 0);
    }
    c->eax = (uint32_t)state; c->ecx = 3; c->edx = r->id;
    call(c, 0x5e3130, 1, r->msg, 0, 0, 0, 0);
    if ((int8_t)mb[SEL_ITEM] == (int8_t)r->id) {
        draw_help(c, r, q);
    }
    r->pending = q;
    c->esp = ret_sp + 4;                  // ret
}
void nat_cfg_texq(CPU *c) { row_frame(c, &g_row_tex); }   // FUN_005e62a0 replacement
void nat_cfg_fog(CPU *c) { row_frame(c, &g_row_fog); }    // FUN_005e6040 replacement
void nat_cfg_fps(CPU *c) { row_frame(c, &g_row_fps); }    // FUN_005e3f90 replacement (Gamma Correction row)
void F_005e40f0_orig(CPU *c);
void nat_cfg_onoff(CPU *c) {   // FUN_005e40f0 wrapper: rows 0x1a and 0x1b (row id in esi)
    if (c->esi == 0x1a) row_frame(c, &g_row_bg);
    else F_005e40f0_orig(c);
}
