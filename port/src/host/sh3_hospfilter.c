// Fewer scene-filter taps in two heavy hospital rooms.
//
// Adapted from sh3vita (vallfrr, GPL-3.0), port/hospital_filter.c: F_00420370 passes two taps per axis to the
// scene filter F_0041e200 (cdecl: image pointer [esp+4], taps [esp+8], ...; taps 0 returns before any draw,
// 0x41e223). One tap in stage 31 room 197, none in stage 32 room 208. Their claim (not verified here):
// 17 -> 20 fps in 31:197, 15 -> 30 fps in 32:208. It changes the picture: the filter is weaker or gone there.
//
// Limited to the one call site (return address 0x420748), taps == 2, gameplay state 5, no pending 0xbcc218.
// Default ON on the Vita, OFF elsewhere; SH3_HOSPFILTER=0 keeps the game's taps, =1 forces it on.
#include "rt.h"
#include <stdlib.h>

extern void F_0041e200_orig(CPU *c);

void nat_hosp_filter(CPU *c) {
    HOSTFN;
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("SH3_HOSPFILTER");
#ifdef __vita__
        on = !e || atoi(e) != 0;
#else
        on = e && atoi(e) != 0;
#endif
    }
    uint32_t stage = R8(0x70e66d9u), room = R32(0x897e48u), taps = c->esp + 8u;
    if (on && ((stage == 31 && room == 197) || (stage == 32 && room == 208)) && R32(0xbcc660u) == 5 &&
        !R8(0xbcc218u) && R32(c->esp) == 0x420748u && R32(taps) == 2) {
        static uint32_t last;
        uint32_t n = stage == 31 ? 1u : 0u;
        if (last != stage) {
            last = stage;
            rt_log("[hospfilter] stage %u room %u: scene filter taps 2 -> %u (SH3_HOSPFILTER=0 restores)\n", stage, room, n);
        }
        W32(taps, n);
        F_0041e200_orig(c);   // pops its own return address; the cdecl arguments stay
        W32(taps, 2u);        // the caller owns the slot: put its value back
        return;
    }
    F_0041e200_orig(c);
}
