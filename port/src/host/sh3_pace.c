// Frame pacing. The game's limiter FUN_0041b2c0 runs on the game thread once per frame: it waits for [0x72c7e8]
// periods of 1/[0x72c790] s (60 when 0), counts the periods that passed into [0x72c7f4] (total [0x72c7f0]), and the
// game advances everything (animation, cutscenes) by that count. FUN_005f15e0 picks [0x72c7e8] = 1 (the PC's 60 fps),
// and 3 (20 fps, for up to 60 frames) as soon as one frame counted 3. The port presents at 30 fps with its own wait
// (fps_cap, d3d8/qgl.c): two limiters on two clocks. They drift against each other, so frames counted 1, 2 or 3 periods
// in turn (uneven animation), the drift ended in a 50 ms wait every few seconds, and a frame of 34 ms locked the game
// at 20 fps. Found in the console log of 25 November 2026; Enhanced Edition's game_fixes.c (matfsouza) describes the
// same limiter.
//
// Here every frame gets the display refresh it is to be shown at (its "slot"), and three things follow from it:
//   - The game reads the limiter's count after the present (FUN_005f15e0 -> step [0xbcc630], 1..3, then FUN_0060da50) and
//     moves by it, but one frame later than it looks: the count returned with picture i is the movement from picture i+1
//     to i+2 (measured on the vertex shader constants and the game clock [0x70e67b0], 22 December 2026). So slot i+2 =
//     slot i+1 + that count, and every picture stays up for the time to the next one. Taking the count for the next
//     picture's (vita-perf6) showed movements of 2 refreshes for 3 and the other way round: jitter as soon as steps vary.
//   - The flip waits for the slot, on vitaGL's display thread (pace_display_cb), not on the game thread.
//   - The game thread may run ahead of the slots by lead() refreshes, so a frame that takes a little longer than its share
//     is still shown on time. A frame that misses its slot moves all later slots (d_off): one hitch. The refreshes lost
//     that way are given back as longer steps (owed), so the game keeps its speed.
//   - The step also follows what the render thread and the GPU can hold (back_need): the game thread alone may be fast enough
//     while every frame is late, which ran the game at 75 % speed at 960x544 (console log of 22 December 2026).
// How long frames last is picked in Options > Configuration > "Frame Rate" (the PC "Gamma Correction" row,
// sh3_texq_menu.c):
//   0 "Locked 30/20" (Vita default): 30 fps, or 20 while the scene cannot keep up (pick_level).
//   1 "Unlocked 30": anything from 30 to 20 fps. Frames last 2 refreshes, and one lasts 3 when the game has used up its
//     lead (pick_step): 28 fps is one longer frame in seven, not a switch to a lower rate.
//   2 "Unlocked 60": the same from 60 fps.
// A fixed beat of 2 and 3 refreshes in turn (24 fps, vita-perf6) made scenes jitter that were within 1 % of 30 fps.
// FUN_005f15e0 also keeps a longer step for up to 60 frames ([0xbcc62c]) after a shorter count, for the PC's limiter that
// then really waits that long. This one does not, so the hold is cleared; with it, "Unlocked 60" ran too fast.
// Saved as framerate=0|1|2 in sh3port.ini. SH3_PACE wins over it: 0 the game's limiter with the 30 fps cap (the build
// before this file), 1 locked, 2 unlocked 30, 3 unlocked 60.
// Elsewhere than the Vita the default is the game's limiter.
#include "rt.h"
#include "win32/win32.h"
#include <SDL.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <psp2/display.h>
void vglSetDisplayCallback(void (*cb)(void *framebuf));
#endif

#define G_VBLANKS   0x72c7e8u
#define G_REFRESH   0x72c790u
#define G_TARGET    0x72c808u
#define G_REMAINDER 0x72c810u
#define G_QPF       0x72c818u
#define G_QPC_MODE  0x72c820u
#define G_ELAPSED   0x72c7f4u
#define G_TOTAL     0x72c7f0u
#define G_WAITS     0x72c7f8u
#define G_STEP_HOLD 0xbcc62cu

extern uint64_t g_t_sleep;
void F_0041b2c0_orig(CPU *c);

static int level = 2;          // "Locked": refreshes per frame
static int beat = 2;           // refreshes the next frame lasts (1 = 60 fps, 2 = 30, 3 = 20)
static volatile unsigned st_late;   // frames that missed their slot
static unsigned st_count[5];   // frames that counted 0/1, 2, 3, 4, more periods
static int lead(void);
void pace_report(void) {
    static unsigned p[5], pl;
    unsigned d[5], l = st_late;
    for (int i = 0; i < 5; i++) { d[i] = st_count[i] - p[i]; p[i] = st_count[i]; }
    if (d[0] + d[1] + d[2] + d[3] + d[4])
        rt_log("[pace] lead %d; frames by step: 1:%u 2:%u 3:%u 4:%u more:%u; %u late\n", lead(), d[0], d[1], d[2], d[3], d[4], l - pl);
    pl = l;
}

// ---- mode: -1 the game's limiter with the 30 fps cap, 0 locked, 1 unlocked 30, 2 unlocked 60 ----
static int g_mode = -2;        // -2: not read yet
static int g_restart;          // the mode changed: start the beat over
static int env_mode(void) {    // -2 when SH3_PACE is unset
    const char *e = getenv("SH3_PACE");
    if (!e || !*e) return -2;
    int v = atoi(e);
    return v <= 0 ? -1 : v >= 3 ? 2 : v - 1;
}
static int mode(void) {
    if (g_mode == -2) {
        int framerate_ini_value(void);
        int e = env_mode(), q = framerate_ini_value();
#ifdef __vita__
        g_mode = e != -2 ? e : q >= 0 && q <= 2 ? q : 0;
#else
        g_mode = e != -2 ? e : q >= 0 && q <= 2 ? q : -1;
#endif
        rt_log("[pace] mode %d: %s\n", g_mode, g_mode == 0 ? "locked, 30 or a steady 20" : g_mode == 1 ? "unlocked, 30 to 20"
               : g_mode == 2 ? "unlocked, up to 60" : "the game's limiter, 30 fps cap");
    }
    return g_mode;
}
int pace_get(void) { int m = mode(); return m < 0 ? 0 : m; }   // Options row value (the old limiter shows as Locked)
int pace_uncapped(void) { return mode() == 2; }                 // qgl.c fps_cap stays out of the way
void pace_set(int m) {
    if (m < 0 || m > 2 || mode() == m) return;
    g_mode = m; g_restart = 1;
    rt_log("[pace] mode %d (Options)\n", m);
}

// "Locked 30/20": 20 -> 30 as soon as the last `need` frames fit two refreshes, one in twenty excepted. need is 20 (one
// second at 20 fps) and grows to 40, then 60, when 30 did not last 5 s; 20 s at 30 bring it back to 20. The rule before
// (45 to 180 fast frames without a single slow one) kept scenes at 20 that slept half of every frame: 9 of the 20
// windows at 20 fps in the console log of 22 December 2026.
static void pick_level(double work) {
    static uint8_t late[60];   // the last frames, 1 = did not fit
    static unsigned at, n, since, need = 20;
    if (work < 0) { n = since = 0; need = 20; level = 2; return; }
    since++;
    late[at] = work > (level == 2 ? 2.05 : 1.95);
    at = (at + 1) % 60;
    if (n < 60) n++;
    unsigned span = level == 2 ? 20 : need, k = 0;
    for (unsigned i = 1; i <= (span < n ? span : n); i++) k += late[(at + 60 - i) % 60];
    if (level == 2) {
        if (since > 600) need = 20;
        if (k < 6) return;
        if (since < 150 && need < 60) need += 20;
        level = 3;
    } else {
        if (n < need || k > need / 20) return;
        level = 2;
    }
    n = since = 0;
    rt_log("[pace] %d refreshes per frame (30 again after %u frames that fit)\n", level, need);
}

// "Unlocked": the shortest step that still lets the next frame be done in time, going by the mean work of the last frames.
// The step picked now comes after `pend`, the one already returned. room: refreshes from now to the latest moment the frame
// being presented could have been finished; ahead: the most the game may be early. What a frame takes too long is paid from
// the lead first; a longer step comes only when the lead is used up.
static int pick_step(double work, double room, double ahead, int pend, int fastest) {
    static float w[8];
    static unsigned at, n;
    if (work < 0) { n = 0; return fastest; }
    w[at++ & 7] = (float)(work > 4 ? 4 : work);
    if (n < 8) n++;
    double m = 0;
    for (unsigned i = 1; i <= n; i++) m += w[(at - i) & 7];
    m /= n;
    int s = fastest;
    room += pend - m;   // the same, one frame on
    if (room > ahead) room = ahead;
    while (s < 3 && m > s + room) s++;
    return s;
}

// ---- slots ----
// Slots count the game's own steps. d_off turns one into the display's refresh count; only the display side changes it.
static volatile int d_off;
static int slot, slot_n, slot_n1, slot_on;       // slot of the frame being presented, last step returned, the one before it
static int next_set, next_slot;                  // for the present that follows the limiter
int pace_take(int *t) { int h = next_set; next_set = 0; *t = next_slot; return h; }   // game thread, at the present
static int give_set, give_slot;                  // prepare thread: it replays the present, with the slot from its record
void pace_give(int set, int t) { give_set = set; give_slot = t; }
int pace_slot(int *t) { int h = give_set; give_set = 0; *t = give_slot; return h; }
// How far ahead of a frame's slot the game thread may finish it: the time left for the prepare thread, the render thread
// and the GPU, plus what a slow frame may take. More of it when frames miss their slot although the game was on time.
static int lead_more;
static int need(void) { return 2 + lead_more; }       // the part of it that the rest of the pipeline takes
static int lead(void) { return g_mode > 0 ? need() + 1 : beat + 1 + lead_more; }
static void lead_adapt(int on_time) {
    static unsigned seen, clean, w3;
    w3 = w3 << 1 | (on_time != 0);
    unsigned l = st_late;
    if (l == seen) { if (++clean >= 1200 && lead_more) { lead_more--; clean = 0; } return; }
    seen = l;
    if (clean >= 4 && (w3 & 15) == 15 && lead_more < 2) { lead_more++; rt_log("[pace] lead %d refreshes\n", lead()); }
    clean = 0;
}
// What the frames really take behind the game thread, in 1/256 refreshes per frame (0 = no limit seen), and the refreshes
// lost to late frames. Written by the display side, read by the game thread.
static volatile int back_need, lost;
static void back_seen(int at, int late) {
    static int last, len[16];
    static uint8_t was[16];
    static unsigned n, clean;
    int l = at - last;
    last = at;
    if (l < 1 || l > 8) { n = 0; back_need = 0; return; }   // a load
    len[n & 15] = l; was[n & 15] = late > 0; n++;
    if (n < 16) return;
    int sum = 0, k = 0;
    for (int i = 0; i < 16; i++) { sum += len[i]; k += was[i]; }
    clean = k ? 0 : clean + 1;
    if (late > 0 && k >= 2) { if (sum * 16 + 12 > back_need) back_need = sum * 16 + 12; }   // late again and again: the pace it managed
    else if (clean && back_need) {   // all on time: try a little faster, and quickly after 90 frames of it
        int d = clean > 90 ? 4 : n % 3 == 0;
        back_need = back_need > 260 ? back_need - d : 0;
    }
}
// The refresh at which a frame is flipped, when the display thread is free for it during refresh v.
static int slot_flip(int t, int v) {
    int at = t + d_off, late = v + 1 - at;
    if (late > 0) { d_off += late; st_late++; if (late <= 8) __sync_fetch_and_add(&lost, late); at = v + 1; }
    back_seen(at, late);
    return at;
}
// Game thread: spreads back_need over whole steps.
static int back_step(int s, int fastest) {
    static double carry;
    double want = back_need / 256.0;
    if (want <= fastest) { carry = 0; return s; }
    if (want > 3) want = 3;
    want += carry;
    int b = (int)(want + .5);
    if (b < fastest) b = fastest;
    if (b > 3) b = 3;
    if (s < b) s = b;
    carry = want - s;
    if (carry < -1) carry = -1;
    if (carry > 1) carry = 1;
    return s;
}
#ifdef __vita__
// One entry per vglSwapBuffers, in order: the display queue runs the callbacks in the same order.
static volatile struct { int set, t; } dq[16];
static volatile unsigned dq_w, dq_r;
void pace_queue(int set, int t) {
    unsigned w = dq_w;
    dq[w & 15].set = set; dq[w & 15].t = t;
    __sync_synchronize();
    dq_w = w + 1;
}
// Just before sceDisplaySetFrameBuf(NEXTFRAME), after the GPU has finished the frame.
static void pace_display_cb(void *fb) {
    (void)fb;
    if (dq_r == dq_w) return;
    __sync_synchronize();
    int set = dq[dq_r & 15].set, t = dq[dq_r & 15].t;
    dq_r++;
    if (!set) return;
    int at = slot_flip(t, sceDisplayGetVcount());
    while (sceDisplayGetVcount() + 1 - at < 0) sceDisplayWaitVblankStart();
}
void pace_init(void) { vglSetDisplayCallback(pace_display_cb); }
static int v_now(uint64_t qpf, uint32_t hz) { (void)qpf; (void)hz; return sceDisplayGetVcount(); }
static void v_wait(int v, uint64_t qpf, uint32_t hz) { (void)qpf; (void)hz; while (sceDisplayGetVcount() - v < 0) sceDisplayWaitVblankStart(); }
#else
static int v_now(uint64_t qpf, uint32_t hz) { return (int)(w32_qpc() * hz / qpf); }
static void v_wait(int v, uint64_t qpf, uint32_t hz) {
    uint64_t next = ((uint64_t)(uint32_t)v * qpf + hz - 1) / hz;
    if (w32_qpc() >= next) return;
    w32_sleep_until(next);
    while (w32_qpc() < next) SDL_Delay(0);
}
#endif

void nat_frame_pace(CPU *c) {
    HOSTFN;
    int m = mode();
    uint64_t qpf = (uint64_t)R32(G_QPF) | (uint64_t)R32(G_QPF + 4) << 32;
    uint32_t hz = R32(G_REFRESH) ? R32(G_REFRESH) : 60;
    static uint64_t prev;
    if (m < 0 || !R32(G_VBLANKS) || !R8(G_QPC_MODE) || !qpf) { prev = 0; slot_on = 0; F_0041b2c0_orig(c); return; }
    if (g_restart) { g_restart = 0; prev = 0; slot_on = 0; pick_level(-1); pick_step(-1, 0, 0, 2, 2); beat = m == 2 ? 1 : 2; }
    uint64_t t0 = SDL_GetPerformanceCounter(), in = w32_qpc();
    int timed = prev && in > prev && in - prev < qpf / 4;   // longer: a load
    double work = timed ? (double)(in - prev) * hz / (double)qpf : 0;
    // The slot of the frame being presented now: as far after its predecessor's as it was moved.
    int v = v_now(qpf, hz);
    if (!slot_on || !timed) { slot = v + lead() - d_off; slot_on = 1; if (!slot_n) slot_n = beat; }
    else slot += slot_n1;
#if !defined __vita__ && !defined PACE_TEST
    if (v + 1 > slot + d_off) slot_flip(slot, v);   // no display thread here
#endif
    // The step of the next frame.
    double back = back_need / 256.0;
    if (timed && m == 0) { pick_level(back > work ? back : work); beat = level; }
    else if (timed) {
        int gate = slot + d_off - lead(), from = v - gate < 0 ? gate : v;
        beat = pick_step(work, slot + d_off - need() - from, lead() - need(), slot_n, m == 2 ? 1 : 2);
        beat = back_step(beat, m == 2 ? 1 : 2);
    }
    slot_n1 = slot_n;
    slot_n = beat;
    next_slot = slot; next_set = 1;
    int gate = slot + d_off - lead();
    if (timed) lead_adapt(v - gate < (m > 0 ? 2 : 0));   // unlocked: gate + 1 is the last moment that leaves need()
    v_wait(gate, qpf, hz);
    if (c == g_main_cpu) g_t_sleep += SDL_GetPerformanceCounter() - t0;
    uint64_t now = w32_qpc();
    // Time lost to late frames: the game moves one refresh more than the slot lasts, until it is even again.
    static int paid, owed;
    int all = lost;
    owed += all - paid; paid = all;
    if (!timed) owed = 0;
    if (owed > 6) owed = 6;
    uint32_t n = (uint32_t)slot_n;
    if (owed > 0 && n < 3) { n++; owed--; }
    prev = now;
    W32(G_TARGET, (uint32_t)now); W32(G_TARGET + 4, (uint32_t)(now >> 32));
    W32(G_REMAINDER, 0); W32(G_REMAINDER + 4, 0);
    W32(G_ELAPSED, n);
    W32(G_WAITS, 0);
    W32(G_STEP_HOLD, 0);
    W32(G_TOTAL, R32(G_TOTAL) + n);
    st_count[n <= 4 ? n - 1 : 4]++;
    c->eax = n; c->ecx = R32(G_TOTAL); c->edx = 0;
    c->esp += 4;   // ret
}
