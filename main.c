// Stick Metal - 2D top-down stickman shooter (Metal Gear style) for PSP
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspdebug.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

PSP_MODULE_INFO("StickMetal", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);

#define W 480
#define H 272
#define STRIDE 512
#define RGB(r,g,b) (0xFF000000u | ((b)<<16) | ((g)<<8) | (r))

/* ---------- exit callback ---------- */
static int exit_cb(int a, int b, void *c) { sceKernelExitGame(); return 0; }
static int cb_thread(SceSize args, void *argp) {
    int id = sceKernelCreateCallback("exit", exit_cb, NULL);
    sceKernelRegisterExitCallback(id);
    sceKernelSleepThreadCB();
    return 0;
}
static void setup_cb(void) {
    int t = sceKernelCreateThread("cb", cb_thread, 0x11, 0xFA0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

/* ---------- drawing ---------- */
static u32 *buf; static int cur = 0;

static void rect(int x, int y, int w, int h, u32 c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    for (int j = 0; j < h; j++) {
        u32 *p = buf + (y + j) * STRIDE + x;
        for (int i = 0; i < w; i++) p[i] = c;
    }
}
static void px(int x, int y, u32 c) { if (x >= 0 && y >= 0 && x < W && y < H) buf[y * STRIDE + x] = c; }
static void line(int x0, int y0, int x1, int y1, u32 c) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        px(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

/* ---------- data ---------- */
typedef struct { const char *name; int hp; float spd; u32 col; } Hero;
static const Hero heroes[3] = {
    { "Snake (balanced)", 100, 2.0f, RGB(60, 160, 60) },
    { "Viper (fast)",      80, 2.6f, RGB(60, 120, 220) },
    { "Bear (tank)",      150, 1.5f, RGB(200, 90, 40) },
};
typedef struct { const char *name; int dmg, mag, pellets, cd; float spread, speed; } Weapon;
static const Weapon wp[3] = {
    { "Pistol",  12, 12, 1, 12, 0.00f, 5.0f },
    { "Rifle",    9, 30, 1,  5, 0.06f, 7.0f },
    { "Shotgun",  8,  6, 5, 35, 0.25f, 6.0f },
};
typedef struct { float x, y, vx, vy; int life, own, dmg; } Bullet;
typedef struct { float x, y; int hp, cd, alive; } Enemy;
typedef struct { float x, y; int type, alive; } Pickup; /* 0 medkit, 1 ammo */

static const int walls[][4] = {
    { 100, 60, 10, 100 }, { 250, 150, 120, 10 }, { 360, 40, 10, 80 }, { 180, 200, 10, 60 }
};
#define NWALLS 4

static Bullet bl[64]; static Enemy en[16]; static Pickup pk[16];

/* ---------- game state ---------- */
enum { ST_SELECT, ST_PLAY, ST_SHOP, ST_OVER };
static int state = ST_SELECT, sel = 0, hero = 0;
static float px_ = 240, py_ = 136, fx = 1, fy = 0;
static int hp, maxhp, w = 0, owned[3], mag[3], reserve[3];
static int medkits, coins, wave, kills, cd, reload, heal, left, shopsel, anim;

static int blocked(float x, float y) {
    if (x < 8 || y < 24 || x > W - 8 || y > H - 8) return 1;
    for (int i = 0; i < NWALLS; i++)
        if (x > walls[i][0] - 5 && x < walls[i][0] + walls[i][2] + 5 &&
            y > walls[i][1] - 5 && y < walls[i][1] + walls[i][3] + 5) return 1;
    return 0;
}

static void fire(float x, float y, float dx, float dy, float spread, float spd, int dmg, int own) {
    float a = atan2f(dy, dx) + ((rand() % 201 - 100) / 100.0f) * spread;
    for (int i = 0; i < 64; i++) if (bl[i].life <= 0) {
        bl[i] = (Bullet){ x, y, cosf(a) * spd, sinf(a) * spd, 80, own, dmg };
        return;
    }
}

static void drop(float x, float y) {
    int r = rand() % 100;
    if (r >= 50) return;
    for (int i = 0; i < 16; i++) if (!pk[i].alive) {
        pk[i] = (Pickup){ x, y, r < 25 ? 0 : 1, 1 };
        return;
    }
}

static void spawn_wave(void) {
    int n = 3 + wave; if (n > 16) n = 16;
    memset(en, 0, sizeof(en)); memset(pk, 0, sizeof(pk)); memset(bl, 0, sizeof(bl));
    for (int i = 0; i < n; i++) {
        float x, y;
        do { x = rand() % 440 + 20; y = rand() % 220 + 30; }
        while (blocked(x, y) || hypotf(x - px_, y - py_) < 120);
        en[i] = (Enemy){ x, y, 30 + wave * 5, rand() % 60, 1 };
    }
    left = n;
}

static void new_game(void) {
    maxhp = hp = heroes[hero].hp;
    memset(owned, 0, sizeof(owned)); owned[0] = 1; w = 0;
    for (int i = 0; i < 3; i++) { mag[i] = wp[i].mag; reserve[i] = 0; }
    reserve[0] = 48;
    medkits = 1; coins = 0; wave = 1; kills = 0; cd = reload = heal = 0;
    px_ = 240; py_ = 136; spawn_wave(); state = ST_PLAY;
}

/* ---------- drawing the stickman ---------- */
static void stick(float x, float y, float dx, float dy, u32 col, int step) {
    int cx = (int)x, cy = (int)y;
    float px2 = -dy, py2 = dx; /* perpendicular */
    int sw = (step / 8) % 2 ? 3 : -3;
    line(cx + (int)(px2 * 5), cy + (int)(py2 * 5), cx - (int)(px2 * 5), cy - (int)(py2 * 5), col); /* shoulders */
    line(cx, cy, cx - (int)(dx * 6) + (int)(px2 * sw), cy - (int)(dy * 6) + (int)(py2 * sw), col); /* legs */
    line(cx, cy, cx - (int)(dx * 6) - (int)(px2 * sw), cy - (int)(dy * 6) - (int)(py2 * sw), col);
    line(cx, cy, cx + (int)(dx * 12), cy + (int)(dy * 12), RGB(220, 220, 220)); /* weapon */
    rect(cx - 2, cy - 2, 5, 5, RGB(255, 220, 180)); /* head */
}

static void hud(void) {
    pspDebugScreenSetTextColor(0xFFFFFFFF);
    pspDebugScreenSetXY(0, 0);
    pspDebugScreenPrintf("HP %3d/%3d  %s %2d/%3d  Med:%d  $%d  Wave %d  Left %d   ",
        hp, maxhp, wp[w].name, mag[w], reserve[w], medkits, coins, wave, left);
}

static void text_screen(void) {
    pspDebugScreenSetTextColor(0xFFFFFFFF);
}

/* ---------- main ---------- */
int main(void) {
    setup_cb();
    pspDebugScreenInit();
    pspDebugScreenEnableBackColor(0);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    buf = (u32 *)0x44000000;
    SceCtrlData pad; unsigned prev = 0;
    srand(sceKernelGetSystemTimeLow());

    for (;;) {
        sceCtrlPeekBufferPositive(&pad, 1);
        unsigned pr = pad.Buttons & ~prev; prev = pad.Buttons;
        rect(0, 0, W, H, RGB(30, 34, 30));
        anim++;

        if (state == ST_SELECT) {
            if (pr & PSP_CTRL_LEFT)  sel = (sel + 2) % 3;
            if (pr & PSP_CTRL_RIGHT) sel = (sel + 1) % 3;
            for (int i = 0; i < 3; i++) {
                rect(60 + i * 130, 90, 100, 100, i == sel ? RGB(80, 80, 40) : RGB(50, 50, 50));
                stick(110 + i * 130, 140, 0, -1, heroes[i].col, anim);
            }
            text_screen();
            pspDebugScreenSetXY(8, 2);  pspDebugScreenPrintf("STICK METAL - Choose your hero");
            pspDebugScreenSetXY(8, 20); pspDebugScreenPrintf("%s  (X to start)", heroes[sel].name);
            if (pr & PSP_CTRL_CROSS) { hero = sel; new_game(); }
        }
        else if (state == ST_PLAY) {
            /* movement */
            float mx = 0, my = 0;
            if (pad.Lx < 90 || (pad.Buttons & PSP_CTRL_LEFT))  mx = -1;
            if (pad.Lx > 166 || (pad.Buttons & PSP_CTRL_RIGHT)) mx = 1;
            if (pad.Ly < 90 || (pad.Buttons & PSP_CTRL_UP))    my = -1;
            if (pad.Ly > 166 || (pad.Buttons & PSP_CTRL_DOWN)) my = 1;
            if (mx || my) {
                float l = hypotf(mx, my); mx /= l; my /= l; fx = mx; fy = my;
                float nx = px_ + mx * heroes[hero].spd, ny = py_ + my * heroes[hero].spd;
                if (!blocked(nx, py_)) px_ = nx;
                if (!blocked(px_, ny)) py_ = ny;
            }
            /* weapon switch (L / R) */
            if (pr & (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER)) {
                int d = (pr & PSP_CTRL_RTRIGGER) ? 1 : 2;
                for (int k = 1; k <= 3; k++) { int n = (w + d * k) % 3; if (owned[n]) { w = n; reload = 0; break; } }
            }
            /* reload (Square) */
            if ((pr & PSP_CTRL_SQUARE) && !reload && mag[w] < wp[w].mag && reserve[w] > 0) reload = 60;
            if (reload && --reload == 0) {
                int t = wp[w].mag - mag[w]; if (t > reserve[w]) t = reserve[w];
                mag[w] += t; reserve[w] -= t;
            }
            /* medkit (Circle) */
            if ((pr & PSP_CTRL_CIRCLE) && medkits > 0 && hp < maxhp && !heal) {
                medkits--; heal = 40; hp += 40; if (hp > maxhp) hp = maxhp;
            }
            if (heal) heal--;
            /* shoot (Cross) */
            if (cd) cd--;
            if ((pad.Buttons & PSP_CTRL_CROSS) && !cd && !reload && !heal) {
                if (mag[w] > 0) {
                    for (int i = 0; i < wp[w].pellets; i++)
                        fire(px_ + fx * 12, py_ + fy * 12, fx, fy, wp[w].spread, wp[w].speed, wp[w].dmg, 0);
                    mag[w]--; cd = wp[w].cd;
                } else if (reserve[w] > 0) reload = 60;
            }
            /* enemies */
            for (int i = 0; i < 16; i++) if (en[i].alive) {
                Enemy *e = &en[i];
                float dx = px_ - e->x, dy = py_ - e->y, d = hypotf(dx, dy) + 0.01f;
                if (d < 160) {
                    if (d > 70) {
                        float nx = e->x + dx / d * 0.7f, ny = e->y + dy / d * 0.7f;
                        if (!blocked(nx, e->y)) e->x = nx;
                        if (!blocked(e->x, ny)) e->y = ny;
                    }
                    if (--e->cd <= 0) { fire(e->x, e->y, dx, dy, 0.12f, 3.5f, 6, 1); e->cd = 70 + rand() % 40; }
                }
                stick(e->x, e->y, dx / d, dy / d, RGB(200, 50, 50), anim + i * 5);
            }
            /* bullets */
            for (int i = 0; i < 64; i++) if (bl[i].life > 0) {
                Bullet *b = &bl[i];
                b->x += b->vx; b->y += b->vy; b->life--;
                if (blocked(b->x, b->y)) { b->life = 0; continue; }
                if (b->own == 0) {
                    for (int k = 0; k < 16; k++) if (en[k].alive && hypotf(b->x - en[k].x, b->y - en[k].y) < 7) {
                        en[k].hp -= b->dmg; b->life = 0;
                        if (en[k].hp <= 0) { en[k].alive = 0; left--; kills++; coins += 10; drop(en[k].x, en[k].y); }
                        break;
                    }
                } else if (hypotf(b->x - px_, b->y - py_) < 6) {
                    hp -= b->dmg; b->life = 0;
                    if (hp <= 0) state = ST_OVER;
                }
                rect((int)b->x - 1, (int)b->y - 1, 3, 3, b->own ? RGB(255, 80, 80) : RGB(255, 230, 80));
            }
            /* pickups */
            for (int i = 0; i < 16; i++) if (pk[i].alive) {
                rect((int)pk[i].x - 4, (int)pk[i].y - 4, 8, 8, pk[i].type ? RGB(230, 200, 60) : RGB(240, 240, 240));
                if (!pk[i].type) rect((int)pk[i].x - 1, (int)pk[i].y - 3, 3, 7, RGB(220, 30, 30));
                if (hypotf(pk[i].x - px_, pk[i].y - py_) < 10) {
                    if (pk[i].type == 0) medkits++; else reserve[w] += wp[w].mag;
                    pk[i].alive = 0;
                }
            }
            /* walls + player */
            for (int i = 0; i < NWALLS; i++) rect(walls[i][0], walls[i][1], walls[i][2], walls[i][3], RGB(90, 90, 100));
            stick(px_, py_, fx, fy, heroes[hero].col, (mx || my) ? anim : 0);
            hud();
            if (state == ST_PLAY && left <= 0) { coins += 50 + wave * 10; state = ST_SHOP; shopsel = 0; }
        }
        else if (state == ST_SHOP) {
            if (pr & PSP_CTRL_UP)   shopsel = (shopsel + 3) % 4;
            if (pr & PSP_CTRL_DOWN) shopsel = (shopsel + 1) % 4;
            if (pr & PSP_CTRL_CROSS) {
                if (shopsel == 0 && !owned[1] && coins >= 100) { coins -= 100; owned[1] = 1; reserve[1] = 60; }
                if (shopsel == 1 && !owned[2] && coins >= 150) { coins -= 150; owned[2] = 1; reserve[2] = 18; }
                if (shopsel == 2 && coins >= 30) { coins -= 30; medkits++; }
                if (shopsel == 3 && coins >= 20) { coins -= 20; reserve[w] += wp[w].mag; }
            }
            if (pr & PSP_CTRL_START) { wave++; spawn_wave(); state = ST_PLAY; }
            text_screen();
            pspDebugScreenSetXY(8, 3);  pspDebugScreenPrintf("WAVE %d CLEARED!  Reward bonus added.", wave);
            pspDebugScreenSetXY(8, 5);  pspDebugScreenPrintf("Coins: %d   Medkits: %d", coins, medkits);
            const char *items[4] = { "Rifle (100)", "Shotgun (150)", "Medkit (30)", "Ammo for current weapon (20)" };
            for (int i = 0; i < 4; i++) {
                pspDebugScreenSetXY(8, 8 + i * 2);
                pspDebugScreenPrintf("%s %s", i == shopsel ? ">" : " ", items[i]);
            }
            pspDebugScreenSetXY(8, 20); pspDebugScreenPrintf("X = buy   START = next wave");
        }
        else {
            text_screen();
            pspDebugScreenSetXY(12, 10); pspDebugScreenPrintf("GAME OVER");
            pspDebugScreenSetXY(12, 12); pspDebugScreenPrintf("Wave %d   Kills %d   Coins %d", wave, kills, coins);
            pspDebugScreenSetXY(12, 14); pspDebugScreenPrintf("Press X to play again");
            if (pr & PSP_CTRL_CROSS) state = ST_SELECT;
        }

        sceDisplayWaitVblankStart();
        sceDisplaySetFrameBuf((void *)(0x04000000 + cur * 0x88000), STRIDE,
                              PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_IMMEDIATE);
        cur ^= 1;
        buf = (u32 *)(0x44000000 + cur * 0x88000);
        pspDebugScreenSetOffset(cur * 0x88000);
    }
    return 0;
}
