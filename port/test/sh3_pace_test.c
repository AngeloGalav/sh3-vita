// Frame pacing of src/host/sh3_pace.c (included directly) on synthetic scenes and a fake clock. Host build, no guest code run.
#define PACE_TEST
#ifndef PACE_SRC
#define PACE_SRC "../src/host/sh3_pace.c"
#endif
#include PACE_SRC
#include <stdarg.h>
#include <stdio.h>
uint8_t *g_mem; CPU *g_main_cpu; uint64_t g_t_sleep;
static int switches;
void rt_log(const char *f, ...) { (void)f; switches++; }
void F_0041b2c0_orig(CPU *c) { (void)c; }
static uint64_t clk = 1000000;   // microseconds
uint64_t w32_qpc(void) { return clk; }
void w32_sleep_until(uint64_t t) { if (t > clk) clk = t; }
int framerate_ini_value(void) { return 0; }
static unsigned rs = 1;
static double rnd(void) { rs = rs * 1103515245u + 12345u; return ((rs >> 16) & 0x7fff) / 32768.0; }
static double run(int frames, double mid, double spread, double spike) {   // seconds share at 30
    double t30 = 0, t = 0;
    for (int i = 0; i < frames; i++) {
        double w = mid + (rnd() - .5) * 2 * spread; if (rnd() < spike) w += 1;
        t += level; if (level == 2) t30 += level;
        pick_level(w);
    }
    return 100 * t30 / t;
}
// Whole chain, one scene: the game (work ms), the pacer, the rest of the pipeline (lat ms from the present to the GPU
// being done), the display. Every frame must stay on screen for as many refreshes as the game moved it by.
static uint32_t g_step;
static void game_step(void) {   // FUN_005f15e0 (clear flags): count [0x72c7f4] -> step [0xbcc630], hold [0xbcc62c]
    uint8_t *mb = g_mem;
    int n = (int)R32(G_ELAPSED), st = (int)R32(0xbcc630), hold = (int)R32(0xbcc62c), d = n - (int)R32(G_WAITS);
    if (d < st) {
        if (st - d > 2 || hold <= 0) { st = d; hold = 60; } else hold--;
    } else if (n >= 3) { hold = 0; st = 3; }
    else { st = n; hold = 60; }
    if (!st) st = 1;
    if (st > 3) st = 3;
    W32(0xbcc630, (uint32_t)st); W32(0xbcc62c, (uint32_t)hold);
    g_step = (uint32_t)st;
}
#define VB(t) ((int)((t) * 60 / 1000000))
#define VT(v) (((uint64_t)(v) * 1000000 + 59) / 60)
typedef struct { uint64_t ready; int set, slot; uint32_t step; } Fr;
static Fr q[64]; static unsigned qw, qr;
static int last_flip; static uint64_t free_at;
static unsigned shown, wrong, vtot, stot, uneven;   // uneven: on screen for another time than the frame before
static int last_len;
static void display(uint64_t until) {   // the display thread, up to this time
    while (qr != qw) {
        Fr *f = &q[qr & 63];
        uint64_t start = f->ready > free_at ? f->ready : free_at;
        if (start > until) return;
        qr++;
        int flip = f->set ? slot_flip(f->slot, VB(start)) : VB(start) + 1;
        free_at = VT(flip);
        shown++; vtot += (unsigned)(flip - last_flip); stot += f->step;
        if ((uint32_t)(flip - last_flip) != f->step) wrong++;
        if (flip - last_flip != last_len) uneven++;
        last_len = flip - last_flip;
        last_flip = flip;
    }
}
// The game thread's CPU ms per frame in the 18 slow windows of the console log of 22 December 2026 (used when ms is 0).
static const double console[] = {32.5, 31.0, 40.3, 41.4, 37.9, 39.6, 27.9, 27.4, 26.1, 32.9, 28.7, 28.8, 28.7, 29.6, 30.1, 29.8, 27.0, 27.3};
static double gpu_ms;                 // the GPU's own time per frame, one frame after the other (0 = only the latency)
static uint64_t gpu_free;
static int scene(const char *name, int m, double ms, double spread, double lat, double fps_lo, double fps_hi, double max_wrong, double max_uneven) {
    static const char *const nm[] = {"locked 30/20", "unlocked 30", "unlocked 60"};
    CPU c = {0};
    pace_set(m);
    unsigned most = 0;
    for (int i = 0; i < 3300; i++) {
        if (i == 300) shown = wrong = vtot = stot = uneven = 0;   // settled
        double ms_i = ms ? ms : console[i / 48 % (sizeof console / sizeof *console)];
        clk += (uint64_t)((ms_i + (rnd() - .5) * 2 * spread) * 1000);
        display(clk);
        static uint32_t before; uint32_t moved = before; before = g_step;   // picture i moved by the step returned with picture i-2
        c.esp = 0x1000; nat_frame_pace(&c); game_step();
        Fr f = {clk + (uint64_t)((lat + rnd() * 3) * 1000), 0, 0, moved};
        f.set = pace_take(&f.slot);
        if (gpu_ms > 0) {
            if (f.ready < gpu_free) f.ready = gpu_free;
            f.ready += (uint64_t)((gpu_ms + (rnd() - .5) * 4) * 1000);
            gpu_free = f.ready;
        }
        q[qw++ & 63] = f;
        while (qw - qr > 3) { clk += 200; display(clk); }   // a present waits for the one before
        display(clk);
        if (qw - qr > most) most = qw - qr;
    }
    double fps = shown * 60.0 / vtot, speed = 100.0 * stot / vtot, bad = 100.0 * wrong / shown, un = 100.0 * uneven / shown;
    int ok = fps >= fps_lo && fps <= fps_hi && bad <= max_wrong && un <= max_uneven && speed > 97 && speed < 103 && most <= 4;
    printf("%-26s %-12s %4.1f fps, speed %5.1f%%, moved wrongly %5.1f%%, uneven %5.1f%% of frames, queue %u %s\n", name, nm[m], fps, speed, bad, un, most, ok ? "ok" : "BAD");
    return !ok;
}
int main(void) {
    int bad = 0;
    g_mem = calloc(1, 0xc00000); uint8_t *mb = g_mem;
    W32(G_VBLANKS, 1); W32(G_REFRESH, 60); W32(G_QPF, 1000000); W8(G_QPC_MODE, 1); W32(0xbcc630, 1);
    setenv("SH3_PACE", "1", 1);
    for (int l = 0; l < 2; l++) {
        double lat = l ? 24 : 12;
        printf("-- %.0f ms from the present to the end of the GPU's work\n", lat);
        bad += scene("light, 25 ms", 0, 25, 5, lat, 29.9, 30.1, 2, 1);
        bad += scene("heavy, 38 ms", 0, 38, 5, lat, 19.9, 20.1, 2, 1);
        bad += scene("light, 25 ms", 1, 25, 5, lat, 29.9, 30.1, 2, 1);
        bad += scene("borderline, 32.5 ms", 1, 32.5, 5, lat, 29.4, 30.1, 2, 5);
        bad += scene("just over, 33.5 ms", 1, 33.5, 5, lat, 29, 30.1, 2, 8);
        bad += scene("heavy, 36 ms", 1, 36, 5, lat, 27, 28, 2, 45);
        bad += scene("heavy, 39 ms", 1, 39, 5, lat, 25, 25.8, 2, 80);
        bad += scene("very heavy, 45 ms", 1, 45, 5, lat, 21.5, 22.4, 2, 80);
        bad += scene("console log", 1, 0, 4, lat, 27.5, 30.1, 2, 30);
        bad += scene("very light, 11 ms", 2, 11, 3, lat, 59, 60.1, 2, 2);
        bad += scene("light, 22 ms", 2, 22, 3, lat, 43, 46, 2, 80);
        bad += scene("medium, 28 ms", 2, 28, 5, lat, 33, 36.5, 2, 80);
        bad += scene("heavy, 38 ms", 2, 38, 5, lat, 25, 26.5, 2, 80);
        bad += scene("console log", 2, 0, 4, lat, 27.5, 34, 2, 70);
        bad += scene("light again, 11 ms", 2, 11, 3, lat, 59, 60.1, 2, 2);
    }
    puts("-- the GPU is the limit, the game thread takes 26 ms");
    gpu_ms = 28; bad += scene("GPU 28 ms", 1, 26, 3, 6, 29.5, 30.1, 2, 4);
    gpu_ms = 36; bad += scene("GPU 36 ms", 1, 26, 3, 6, 26, 28, 8, 60);
    gpu_ms = 41; bad += scene("GPU 41 ms", 1, 26, 3, 6, 23, 24.6, 8, 100);
    gpu_ms = 47; bad += scene("GPU 47 ms", 1, 26, 3, 6, 19.9, 21.5, 8, 60);
    gpu_ms = 41; bad += scene("GPU 41 ms", 0, 26, 3, 6, 19.9, 22, 8, 40);
    gpu_ms = 25; bad += scene("GPU 25 ms again", 1, 20, 3, 6, 29.5, 30.1, 2, 4);
    gpu_ms = 41; bad += scene("GPU 41 ms", 2, 26, 3, 6, 23, 24.6, 8, 100);
    gpu_ms = 0;
#define T(name, lo, hi, maxsw, ...) do { switches = 0; double v = run(__VA_ARGS__); int ok = v >= lo && v <= hi && switches <= maxsw; bad += !ok; \
    printf("%-44s 30 fps %3.0f%% of the time, %2d switches %s\n", name, v, switches, ok ? "ok" : "BAD"); } while (0)
    T("light scene", 100, 100, 0, 3000, 1.4, .2, .01);
    T("heavy scene (45 ms)", 0, 3, 1, 3000, 2.7, .3, 0);
    T("then light again", 97, 100, 1, 3000, 1.5, .2, .01);
    T("heavy", 0, 3, 1, 1000, 2.4, .2, 0);
    T("then light with 2% spikes", 90, 100, 1, 2000, 1.6, .2, .02);
    T("borderline (late one time in two), 100+ s", 0, 60, 30, 3000, 2.05, .3, 0);
    puts(bad ? "FAILED" : "OK"); return bad;
}
