// Character animation in step with everything else when the frame time varies.
//
// The game's animation player FUN_004a79c0 draws the pose at the slot's phase ([slot+0x18]) and only then moves the phase
// on, by speed * the step of the CURRENT frame (FUN_004a66f0). So between two pictures the legs move by the step of the
// picture before, while the character, the camera and the rest of the game move by the step of this one. With equal frames
// nobody sees it. Between 20 and 30 fps, with frames of 2 and 3 refreshes in turn, every step of the run was off by a
// third to a half: the body jittered in a picture that was otherwise smooth (Angelo, 22 December 2026).
//
// The phase must be moved on by the step of the NEXT frame. That is already known here: the main loop hands [0xbcc630] to
// FUN_0060da50, which makes it the step of the next frame, after the game logic of this one.
#include "rt.h"
#include <stdlib.h>
#include <string.h>

#define G_STEP      0x70e67c0u   // the current frame's step, in 60ths (accessor FUN_0060d8c0)
#define G_STEP_NEXT 0xbcc630u
// Slot (DATA-FORMATS-SH3.md): +0x18 phase (frame << 12 | fraction), +0x24 speed offset, +0x30 state, +0x44 script entry
// {.., +4 speed, +6 first frame, +8 last frame, +0xa loops}.

void F_004a66f0_orig(CPU *c);
void F_004a79c0_orig(CPU *c);

static int anim_next(CPU *c) {
    HOSTFN;
    static int on = -1;
    if (on < 0) { const char *e = getenv("SH3_ANIMSTEP"); on = !(e && !strcmp(e, "0")); }
    int cur = (int)R32(G_STEP), next = (int)R32(G_STEP_NEXT);
    return on && cur > 0 && next > 0 && next <= 8 ? next : cur;
}

void nat_anim_advance(CPU *c) {     // (esi = slot, eax = last frame, ecx = first frame): normal playing
    HOSTFN;
    uint32_t cur = R32(G_STEP);
    W32(G_STEP, (uint32_t)anim_next(c));
    F_004a66f0_orig(c);
    W32(G_STEP, cur);
}

void nat_anim_play(CPU *c) {        // (slot, layer)
    HOSTFN;
    uint32_t slot = R32(c->esp + 4);
    int cur = (int)R32(G_STEP), next = anim_next(c), fade = R8(slot + 0x30) == 5;
    F_004a79c0_orig(c);
    // State 5, a cross-fade between two animations, moves the phase on by itself, always as a loop.
    if (!fade || R8(slot + 0x30) != 5 || next == cur) return;
    uint32_t e = R32(slot + 0x44);
    int speed = (int16_t)(R16(e + 4) + R16(slot + 0x24));
    int len = ((int)R16(e + 8) - (int)R16(e + 6) + 1) << 12, ph = (int)R32(slot + 0x18) + speed * (next - cur);
    if (ph < 0) ph += len; else if (ph >= len) ph -= len;
    W32(slot + 0x18, (uint32_t)ph);
}
