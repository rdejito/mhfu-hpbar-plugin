/* MHFU HP bar — PPSSPP PRX plugin.
 * Runs inside the emulated PSP: reads the monster pointer array directly
 * from emulated RAM (same offsets the CWCheat HP Display code uses) and
 * draws HP bars with GU quads in the VBlank handler. No debugger socket,
 * no external process. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspgu.h>
#include <pspge.h>
#include <pspintrman.h>
#include <pspthreadman.h>
#include <pspiofilemgr.h>
#include <pspsdk.h>
#include <string.h>
#include <stdio.h>

PSP_MODULE_INFO("mhfu-hpbar", PSP_MODULE_USER, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_VSH | PSP_THREAD_ATTR_VFPU);

#define ARRAY_ADDR 0x09C12240u
#define NSLOTS 12
#define NUM_BARS 7 /* 1 boss + up to 6 small */

typedef struct {
    char name[24];
    unsigned short cur, max;
    int is_boss;
} Bar;

static Bar bars[NUM_BARS];
static int nbars = 0;
static volatile int running = 1;

/* Monster struct offsets (ULUS10391), same as cheat/overlay. */
#define OFF_ID 0x1A4
#define OFF_CUR 0x2E4
#define OFF_MAX 0x41E
#define OFF_TMPL 0x4C8

static const char *name_for(unsigned tmpl, unsigned short id, unsigned short max) {
    switch (tmpl) {
        case 0x09BFAB40: return "Bulldrome";
        case 0x09BF1940: return max < 400 ? "Conga" : "Congalala";
        case 0x09BEF380: return max >= 400 ? "Blangonga" : "Blango";
        case 0x09BDB6B0: return max >= 300 ? "Velocidrome" : "Velociprey";
        case 0x09BE3150: return max >= 300 ? "Velocidrome" : "Velociprey";
        case 0x09BDC370: return max < 100 ? "Hornetaur" : "Vespoid";
        case 0x09D2CA30: return "Khezu";
        case 0x09BE4180: return "Giadrome";
        case 0x09BD9BF8: return "Aptonoth";
        case 0x09BD4598: return "Anteka";
        case 0x09BD53D8: return max < 80 ? "Mosswine" : "Bullfango";
        default: break;
    }
    switch (id) {
        case 19: return max < 80 ? "Mosswine" : "Bullfango";
        case 34: return max < 400 ? "Conga" : "Congalala";
        case 24: return max < 100 ? "Hornetaur" : "Vespoid";
        case 26: return "Anteka";
        case 28: return "Aptonoth";
        case 48: return "Khezu";
        default: return "Monster";
    }
}

static int is_large_name(const char *n) {
    static const char *const large[] = {
        "Bulldrome", "Congalala", "Blangonga", "Velocidrome", "Giadrome", "Khezu"
    };
    for (unsigned i = 0; i < sizeof(large) / sizeof(large[0]); i++)
        if (strcmp(n, large[i]) == 0) return 1;
    return 0;
}

static int cmp_bar(const void *a, const void *b) {
    const Bar *x = a, *y = b;
    return (int)y->max - (int)x->max;
}

static void read_monsters(void) {
    volatile unsigned int *array = (volatile unsigned int *)ARRAY_ADDR;
    Bar tmp[NSLOTS];
    int n = 0;
    for (int k = 0; k < NSLOTS; k++) {
        unsigned st = array[k];
        if (st < 0x08800000u || st >= 0x0A000000u) continue;
        volatile unsigned char *p = (volatile unsigned char *)st;
        unsigned short id = *(volatile unsigned short *)(p + OFF_ID);
        unsigned short cur = *(volatile unsigned short *)(p + OFF_CUR);
        unsigned short max = *(volatile unsigned short *)(p + OFF_MAX);
        unsigned tmpl = *(volatile unsigned int *)(p + OFF_TMPL);
        (void)tmpl;
        if (max == 0 || max > 60000 || cur > max) continue;
        const char *nm = name_for(tmpl, id, max);
        tmp[n].cur = cur; tmp[n].max = max;
        strncpy(tmp[n].name, nm, sizeof(tmp[n].name) - 1);
        tmp[n].name[sizeof(tmp[n].name) - 1] = 0;
        /* Named mobs: boss iff large species. Unmapped "Monster": HP>=400 guess. */
        tmp[n].is_boss = is_large_name(nm) || (strcmp(nm, "Monster") == 0 && max >= 400);
        n++;
    }
    /* sort by max HP desc, boss first */
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (tmp[j].max > tmp[i].max) { Bar t = tmp[i]; tmp[i] = tmp[j]; tmp[j] = t; }

    Bar out[NUM_BARS];
    int m = 0;
    for (int i = 0; i < n && m < NUM_BARS; i++)
        if (tmp[i].is_boss) { out[m++] = tmp[i]; break; }
    for (int i = 0; i < n && m < NUM_BARS; i++)
        if (!tmp[i].is_boss && tmp[i].cur > 0) out[m++] = tmp[i];
    (void)cmp_bar;

    /* publish */
    int old = nbars;
    nbars = m < NUM_BARS ? m : NUM_BARS;
    for (int i = 0; i < nbars; i++) bars[i] = out[i];
    (void)old;
}

/* ---------- GU drawing (filled quads, drawn in VBlank) ---------- */
static unsigned char __attribute__((aligned(16))) dlist[65536];

typedef struct { float x, y, z; unsigned int color; } Vert;

static void quad(float x0, float y0, float x1, float y1,
                 unsigned char r, unsigned char g, unsigned char b) {
    Vert v[2];
    unsigned int c = r | (g << 8) | (b << 16) | (255u << 24);
    v[0].x = x0; v[0].y = y0; v[0].z = 0; v[0].color = c;
    v[1].x = x1; v[1].y = y1; v[1].z = 0; v[1].color = c;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 2, 0, v);
}

static void debug_write(void) {
    int fd = sceIoOpen("ms0:/PSP/mhfu-hpbar-debug.txt", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0) return;
    char buf[256];
    int len = snprintf(buf, sizeof(buf), "nbars=%d", nbars);
    for (int i = 0; i < nbars; i++)
        len += snprintf(buf + len, sizeof(buf) - len, " | %s %u/%u boss=%d",
                        bars[i].name, bars[i].cur, bars[i].max, bars[i].is_boss);
    sceIoWrite(fd, buf, len);
    sceIoClose(fd);
}

static void draw_bars(void) {
    if (nbars <= 0) return;
    sceGuStart(GU_DIRECT, dlist);
    sceGuClearColor(0);
    sceGuScissor(0, 0, 480, 272);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuDisable(GU_CULL_FACE);

    /* synth colors matching overlay: red >50%, orange >25%, green <=25% */
    for (int i = 0; i < nbars; i++) {
        float x = 16.0f, y = 16.0f + i * 26.0f, w = 200.0f, h = (i == 0 ? 14.0f : 9.0f);
        float frac = bars[i].max ? (float)bars[i].cur / (float)bars[i].max : 0.0f;
        unsigned char r, g, b;
        if (bars[i].is_boss && frac <= 0.25f && bars[i].cur > 0) { r = 60; g = 220; b = 120; }
        else if (frac > 0.5f) { r = 220; g = 70; b = 70; }
        else if (frac > 0.25f) { r = 220; g = 160; b = 60; }
        else { r = 80; g = 200; b = 120; }
        quad(x - 1, y - 1, x + w + 1, y + h + 1, 10, 10, 10);        /* border */
        quad(x, y, x + w, y + h, 40, 40, 48);                          /* bg */
        if (frac > 0.0f) quad(x, y, x + w * frac, y + h, r, g, b);     /* fill */
    }
    sceGuFinish();
    sceGuSync(GU_SYNC_FINISH, GU_SYNC_WHAT_DONE);
}

static int reader_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    int tick = 0;
    while (running) {
        read_monsters();
        sceDisplayWaitVblankStart();
        draw_bars();
        if ((++tick % 5) == 0) debug_write();
    }
    return 0;
}

/* Gate check: parse disc0:/PSP_GAME/PARAM.SFO, look for TITLE_ID == ULUS10391. */
static unsigned rd32(const unsigned char *p) {
    return (unsigned)p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24);
}
static unsigned rd16(const unsigned char *p) { return (unsigned)p[0] | (p[1] << 8); }

static int is_mhfu(void) {
    static unsigned char buf[16384];
    int fd = sceIoOpen("disc0:/PSP_GAME/PARAM.SFO", PSP_O_RDONLY, 0777);
    if (fd < 0) return 0;
    int n = sceIoRead(fd, buf, sizeof(buf));
    sceIoClose(fd);
    if (n < 20 || rd32(buf) != 0x46535000u) return 0; /* PSF magic */
    unsigned keyrel = rd32(buf + 8), datarel = rd32(buf + 12), entries = rd32(buf + 16);
    for (unsigned i = 0; i < entries; i++) {
        const unsigned char *e = buf + 20 + i * 16;
        if (e + 16 > buf + n) break;
        const char *key = (const char *)(buf + keyrel + rd16(e));
        if (strcmp(key, "TITLE_ID") == 0) {
            const char *val = (const char *)(buf + datarel + rd32(e + 12));
            return strncmp(val, "ULUS10391", 9) == 0;
        }
    }
    return 0;
}

int module_start(SceSize args, void *argp) {
    (void)args; (void)argp;
    /* Gate: only run in MHFU (ULUS10391); unload in any other title. */
    if (!is_mhfu()) return 1;
    { int fd = sceIoOpen("ms0:/PSP/mhfu-hpbar-debug.txt", PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
      if (fd >= 0) { const char *m = "gate OK, reader started\n"; sceIoWrite(fd, m, strlen(m)); sceIoClose(fd); } }
    int th = sceKernelCreateThread("mhfu_reader", reader_thread, 0x18,
                                   64 * 1024, PSP_THREAD_ATTR_VSH, 0);
    if (th > 0) sceKernelStartThread(th, 0, NULL);
    return 0;
}

int module_stop(SceSize args, void *argp) {
    (void)args; (void)argp;
    running = 0;
    return 0;
}
