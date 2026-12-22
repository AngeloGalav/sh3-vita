// Frame pacing of src/host/sh3_pace.c (included directly) on synthetic scenes and a fake clock. Host build, no guest code run.
#include "../src/host/sh3_pace.c"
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
// Whole pacer, one scene: fps and counted time against real time.
static int paced(const char *name, int m, double ms, double spread, double fps_lo, double fps_hi, double speed_lo, double speed_hi) {
    uint8_t *mb = g_mem; CPU c = {0};
    pace_set(m); pick_level(-1);
    for (int i = 0; i < 100; i++) { c.esp = 0x1000; clk += (uint64_t)(ms * 1000); nat_frame_pace(&c); }   // settle
    uint64_t t0 = clk; uint32_t n0 = R32(G_TOTAL);
    for (int i = 0; i < 2000; i++) { c.esp = 0x1000; clk += (uint64_t)((ms + (rnd() - .5) * 2 * spread) * 1000); nat_frame_pace(&c); }
    double sec = (clk - t0) / 1e6, fps = 2000 / sec, speed = (R32(G_TOTAL) - n0) / 60.0 / sec;
    int ok = fps >= fps_lo && fps <= fps_hi && speed >= speed_lo && speed <= speed_hi;
    printf("%-34s %-8s %4.1f fps, game speed %5.1f%% %s\n", name, m == 2 ? "uncapped" : m ? "unlocked" : "locked", fps, 100 * speed, ok ? "ok" : "BAD");
    return !ok;
}
int main(void) {
    int bad = 0;
    g_mem = calloc(1, 0x800000); uint8_t *mb = g_mem;
    W32(G_VBLANKS, 1); W32(G_REFRESH, 60); W32(G_QPF, 1000000); W8(G_QPC_MODE, 1);
    setenv("SH3_PACE", "1", 1);
    bad += paced("very light, 10 ms", 2, 10, 2, 59.8, 60.2, .99, 1.01);
    bad += paced("light, 25 ms", 2, 25, 3, 39, 41, .99, 1.01);
    bad += paced("heavy, 38 ms", 2, 38, 3, 25.5, 27, .99, 1.01);
    bad += paced("back to locked, 25 ms", 0, 25, 3, 29.9, 30.1, .99, 1.01);
    bad += paced("light, 25 ms", 0, 25, 3, 29.9, 30.1, .99, 1.01);
    bad += paced("light, 25 ms", 1, 25, 3, 29.9, 30.1, .99, 1.01);
    bad += paced("heavy, 38 ms", 0, 38, 3, 19.9, 20.1, .99, 1.01);
    bad += paced("heavy, 38 ms", 1, 38, 3, 25.5, 27, .99, 1.01);
    bad += paced("very heavy, 45 ms", 0, 45, 3, 19.9, 20.1, .99, 1.01);
    bad += paced("very heavy, 45 ms", 1, 45, 3, 21.5, 23, .99, 1.01);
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
