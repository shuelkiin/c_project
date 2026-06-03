/*
 * Wind & Sun: Forager
 * A 2D survival collection game built with Raylib
 *
 * Build (macOS):
 *   gcc main.c -lraylib -framework OpenGL -framework Cocoa -framework IOKit -framework CoreVideo -o forager
 *
 * Run:
 *   ./forager
 *
 * Controls:
 *   WASD or Arrow Keys — Move
 *   ESC — Quit
 */

#include "raylib.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ─── Constants ────────────────────────────────────────────────────── */

#define SCREEN_W       960
#define SCREEN_H       640
#define TARGET_FPS     60

#define PLAYER_RADIUS  14.0f
#define PLAYER_SPEED   180.0f

#define MAX_ITEMS      20
#define ITEM_RADIUS    9.0f
#define ITEM_RESPAWN_S 4.0f   /* seconds before a collected item respawns */

#define WIND_CHANGE_S  4.0f   /* how often wind direction changes */
#define WIND_MAX       55.0f  /* max wind push speed (pixels/sec) */
#define WIND_INTERP    1.8f   /* how fast wind transitions */

#define SUN_CYCLE_S    16.0f  /* full sun cycle (bright → dim → bright) */

/* ─── Types ─────────────────────────────────────────────────────────── */

typedef struct {
    Vector2 pos;
    float   radius;
    Color   color;
    bool    active;
    float   respawnTimer;   /* counts up; spawns when >= ITEM_RESPAWN_S */
    float   bobOffset;      /* per-item phase for bobbing animation */
    float   glowPulse;      /* for glow animation */
} Item;

typedef struct {
    Vector2 pos;
    Vector2 vel;
    float   radius;
    float   footstepTimer;
    /* trail */
    Vector2 trail[16];
    int     trailLen;
    float   trailTimer;
} Player;

typedef struct {
    Vector2 dir;            /* current wind direction (normalised) */
    Vector2 targetDir;      /* direction we're transitioning towards */
    float   strength;       /* 0..1, current */
    float   targetStrength;
    float   changeTimer;
    float   arrowBob;       /* animation */
} Wind;

typedef struct {
    float   intensity;      /* 0 = midnight, 1 = noon */
    float   time;           /* accumulates */
    /* particle sunbeams */
    Vector2 beamPos[6];
    float   beamAlpha[6];
    float   beamTimer[6];
} Sun;

/* ─── Helpers ───────────────────────────────────────────────────────── */

static float randf(float lo, float hi) {
    return lo + (float)rand() / (float)RAND_MAX * (hi - lo);
}

static float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

static Vector2 lerpV2(Vector2 a, Vector2 b, float t) {
    return (Vector2){ lerpf(a.x, b.x, t), lerpf(a.y, b.y, t) };
}

static Vector2 normalizeV2(Vector2 v) {
    float len = sqrtf(v.x*v.x + v.y*v.y);
    if (len < 0.0001f) return (Vector2){0,0};
    return (Vector2){ v.x/len, v.y/len };
}

static float v2len(Vector2 v) {
    return sqrtf(v.x*v.x + v.y*v.y);
}

/* random direction on unit circle */
static Vector2 randomDir(void) {
    float angle = randf(0, 2.0f * PI);
    return (Vector2){ cosf(angle), sinf(angle) };
}

/* color lerp */
static Color colorLerp(Color a, Color b, float t) {
    return (Color){
        (unsigned char)lerpf(a.r, b.r, t),
        (unsigned char)lerpf(a.g, b.g, t),
        (unsigned char)lerpf(a.b, b.b, t),
        (unsigned char)lerpf(a.a, b.a, t),
    };
}

/* ─── Item types ────────────────────────────────────────────────────── */

typedef enum { ITEM_HERB, ITEM_BERRY, ITEM_CRYSTAL, ITEM_MUSHROOM, ITEM_COUNT } ItemType;

static Color itemColors[ITEM_COUNT] = {
    { 80,  200,  80, 255},   /* HERB    – green     */
    {230,   60,  90, 255},   /* BERRY   – red-pink  */
    { 90,  180, 255, 255},   /* CRYSTAL – sky blue  */
    {210,  120,  30, 255},   /* MUSHROOM– amber     */
};

static const char *itemNames[ITEM_COUNT] = {
    "Herb", "Berry", "Crystal", "Mushroom"
};

static int itemScores[ITEM_COUNT] = { 10, 15, 25, 20 };

/* ─── Spawn helpers ─────────────────────────────────────────────────── */

#define MARGIN 40
static void spawnItem(Item *it) {
    it->pos        = (Vector2){ randf(MARGIN, SCREEN_W - MARGIN), randf(MARGIN + 80, SCREEN_H - MARGIN) };
    int t          = rand() % ITEM_COUNT;
    it->color      = itemColors[t];
    /* store type index in glowPulse temporarily — reuse field for type */
    it->radius     = ITEM_RADIUS;
    it->active     = true;
    it->respawnTimer = 0;
    it->bobOffset  = randf(0, 2.0f * PI);
    it->glowPulse  = (float)t;   /* abusing field to store type */
}

/* ─── Wind ──────────────────────────────────────────────────────────── */

static void windInit(Wind *w) {
    w->dir           = randomDir();
    w->targetDir     = randomDir();
    w->strength      = randf(0.3f, 0.9f);
    w->targetStrength= randf(0.3f, 0.9f);
    w->changeTimer   = 0;
    w->arrowBob      = 0;
}

static void windUpdate(Wind *w, float dt) {
    w->changeTimer += dt;
    if (w->changeTimer >= WIND_CHANGE_S) {
        w->changeTimer   = 0;
        w->targetDir     = randomDir();
        w->targetStrength= randf(0.2f, 1.0f);
    }
    float t = dt * WIND_INTERP;
    w->dir = normalizeV2(lerpV2(w->dir, w->targetDir, t));
    w->strength = lerpf(w->strength, w->targetStrength, t);
    w->arrowBob += dt * 3.0f;
}

/* ─── Sun ───────────────────────────────────────────────────────────── */

static void sunInit(Sun *s) {
    s->intensity = 0.8f;
    s->time      = randf(0, SUN_CYCLE_S);
    for (int i = 0; i < 6; i++) {
        s->beamPos[i]   = (Vector2){ randf(0, SCREEN_W), randf(0, SCREEN_H) };
        s->beamAlpha[i] = randf(0, 1.0f);
        s->beamTimer[i] = randf(0, 5.0f);
    }
}

static void sunUpdate(Sun *s, float dt) {
    s->time += dt;
    /* sine wave: 0 = dim, 1 = bright */
    s->intensity = 0.45f + 0.55f * (0.5f + 0.5f * sinf(2.0f * PI * s->time / SUN_CYCLE_S));

    for (int i = 0; i < 6; i++) {
        s->beamTimer[i] += dt;
        s->beamAlpha[i] = 0.5f + 0.5f * sinf(s->beamTimer[i] * 1.4f + i);
    }
}

/* ─── Player ─────────────────────────────────────────────────────────── */

static void playerInit(Player *p) {
    p->pos         = (Vector2){ SCREEN_W / 2.0f, SCREEN_H / 2.0f };
    p->vel         = (Vector2){ 0, 0 };
    p->radius      = PLAYER_RADIUS;
    p->footstepTimer = 0;
    p->trailLen    = 0;
    p->trailTimer  = 0;
    for (int i = 0; i < 16; i++) p->trail[i] = p->pos;
}

static void playerUpdate(Player *p, Wind *w, float dt) {
    /* Input */
    Vector2 input = {0, 0};
    if (IsKeyDown(KEY_W) || IsKeyDown(KEY_UP))    input.y -= 1;
    if (IsKeyDown(KEY_S) || IsKeyDown(KEY_DOWN))   input.y += 1;
    if (IsKeyDown(KEY_A) || IsKeyDown(KEY_LEFT))   input.x -= 1;
    if (IsKeyDown(KEY_D) || IsKeyDown(KEY_RIGHT))  input.x += 1;

    float inputLen = v2len(input);
    if (inputLen > 0.001f) {
        input.x /= inputLen;
        input.y /= inputLen;
    }

    /* Target velocity = player input + wind push */
    float windPush = w->strength * WIND_MAX;
    Vector2 target = {
        input.x * PLAYER_SPEED + w->dir.x * windPush,
        input.y * PLAYER_SPEED + w->dir.y * windPush,
    };

    /* Smooth velocity */
    float accel = 12.0f;
    p->vel.x = lerpf(p->vel.x, target.x, dt * accel);
    p->vel.y = lerpf(p->vel.y, target.y, dt * accel);

    p->pos.x += p->vel.x * dt;
    p->pos.y += p->vel.y * dt;

    /* Clamp to screen */
    if (p->pos.x < p->radius)            p->pos.x = p->radius;
    if (p->pos.x > SCREEN_W - p->radius) p->pos.x = SCREEN_W - p->radius;
    if (p->pos.y < p->radius + 60)       p->pos.y = p->radius + 60;  /* UI bar at top */
    if (p->pos.y > SCREEN_H - p->radius) p->pos.y = SCREEN_H - p->radius;

    /* Trail */
    p->trailTimer += dt;
    if (p->trailTimer >= 0.04f && v2len(p->vel) > 20.0f) {
        p->trailTimer = 0;
        for (int i = 14; i >= 0; i--) p->trail[i+1] = p->trail[i];
        p->trail[0] = p->pos;
        if (p->trailLen < 16) p->trailLen++;
    }
}

/* ─── Draw helpers ──────────────────────────────────────────────────── */

static void drawBackground(Sun *s) {
    /* Sky colour: deep night → warm day */
    Color night = { 15,  18,  35, 255 };
    Color dawn  = { 60,  45,  80, 255 };
    Color day   = { 95, 160, 210, 255 };

    Color bg;
    if (s->intensity < 0.5f) {
        bg = colorLerp(night, dawn, s->intensity * 2.0f);
    } else {
        bg = colorLerp(dawn, day, (s->intensity - 0.5f) * 2.0f);
    }
    ClearBackground(bg);

    /* Ground plane */
    Color grassDark  = colorLerp((Color){20, 55, 25, 255}, (Color){50, 110, 50, 255}, s->intensity);
    Color grassLight = colorLerp((Color){28, 70, 32, 255}, (Color){75, 145, 65, 255}, s->intensity);

    /* Tiled subtle grass stripes */
    for (int y = 60; y < SCREEN_H; y += 22) {
        Color stripe = ((y/22) % 2 == 0) ? grassDark : grassLight;
        DrawRectangle(0, y, SCREEN_W, 22, stripe);
    }

    /* Sunbeam overlay when bright */
    if (s->intensity > 0.5f) {
        float alpha = (s->intensity - 0.5f) * 2.0f;
        for (int i = 0; i < 6; i++) {
            float a = s->beamAlpha[i] * alpha * 22.0f;
            if (a < 1) a = 1;
            Color beam = { 255, 240, 180, (unsigned char)a };
            DrawRectangle(0, 0, SCREEN_W, SCREEN_H, beam);
            break; /* single full-screen soft tint is enough */
        }
    }
}

static void drawPlayer(Player *p, float time) {
    /* Trail */
    for (int i = p->trailLen - 1; i >= 0; i--) {
        float alpha = (1.0f - (float)i / 16.0f) * 80.0f;
        float r     = p->radius * (1.0f - (float)i / 20.0f);
        Color tc    = { 120, 220, 255, (unsigned char)alpha };
        DrawCircleV(p->trail[i], r, tc);
    }

    /* Shadow */
    DrawEllipse((int)p->pos.x + 3, (int)p->pos.y + 6, (int)(p->radius * 1.2f), (int)(p->radius * 0.45f),
                (Color){0, 0, 0, 55});

    /* Body */
    Color bodyOuter = { 240, 200, 100, 255 };
    Color bodyInner = { 255, 240, 160, 255 };
    DrawCircleV(p->pos, p->radius, bodyOuter);
    DrawCircleV(p->pos, p->radius * 0.6f, bodyInner);

    /* Eyes — facing direction of velocity */
    Vector2 fwd = {0, -1};
    if (v2len(p->vel) > 10.0f) fwd = normalizeV2(p->vel);
    Vector2 right = { -fwd.y, fwd.x };
    float eyeOff = p->radius * 0.38f;
    Vector2 eyeL = { p->pos.x + fwd.x*eyeOff*0.55f + right.x*eyeOff, p->pos.y + fwd.y*eyeOff*0.55f + right.y*eyeOff };
    Vector2 eyeR = { p->pos.x + fwd.x*eyeOff*0.55f - right.x*eyeOff, p->pos.y + fwd.y*eyeOff*0.55f - right.y*eyeOff };
    DrawCircleV(eyeL, 2.8f, BLACK);
    DrawCircleV(eyeR, 2.8f, BLACK);

    /* Outline ring */
    DrawCircleLinesV(p->pos, p->radius, (Color){200, 150, 50, 200});

    (void)time;
}

static void drawItems(Item *items, int count, float time) {
    for (int i = 0; i < count; i++) {
        Item *it = &items[i];
        if (!it->active) continue;

        int type = (int)it->glowPulse;
        float bob = sinf(time * 2.2f + it->bobOffset) * 3.0f;
        Vector2 drawPos = { it->pos.x, it->pos.y + bob };

        /* Glow */
        Color glow = it->color;
        glow.a = (unsigned char)(60 + 30 * sinf(time * 3.0f + it->bobOffset));
        DrawCircleV(drawPos, it->radius * 2.0f, glow);

        /* Shadow */
        DrawEllipse((int)drawPos.x + 2, (int)drawPos.y + (int)it->radius + 2,
                    (int)(it->radius * 1.1f), (int)(it->radius * 0.35f),
                    (Color){0, 0, 0, 45});

        /* Shape varies per type */
        if (type == ITEM_CRYSTAL) {
            /* diamond */
            float r = it->radius;
            Vector2 pts[4] = {
                { drawPos.x,   drawPos.y - r*1.5f },
                { drawPos.x + r, drawPos.y        },
                { drawPos.x,   drawPos.y + r*1.5f },
                { drawPos.x - r, drawPos.y        },
            };
            DrawTriangle(pts[0], pts[1], pts[2], it->color);
            DrawTriangle(pts[0], pts[2], pts[3], colorLerp(it->color, WHITE, 0.3f));
        } else if (type == ITEM_MUSHROOM) {
            /* mushroom cap + stem */
            Color stemCol = { 230, 200, 170, 255 };
            DrawRectangle((int)drawPos.x - 3, (int)drawPos.y, 6, (int)(it->radius * 0.9f), stemCol);
            DrawCircleV(drawPos, it->radius * 1.1f, it->color);
            DrawCircleV((Vector2){drawPos.x - 3, drawPos.y - 3}, 2.5f, WHITE);
            DrawCircleV((Vector2){drawPos.x + 2, drawPos.y - 1}, 1.8f, WHITE);
        } else if (type == ITEM_BERRY) {
            /* cluster of 3 circles */
            DrawCircleV((Vector2){drawPos.x,   drawPos.y - 3},  it->radius * 0.75f, it->color);
            DrawCircleV((Vector2){drawPos.x - 5, drawPos.y + 2}, it->radius * 0.75f, it->color);
            DrawCircleV((Vector2){drawPos.x + 5, drawPos.y + 2}, it->radius * 0.75f, it->color);
            /* shine */
            DrawCircleV((Vector2){drawPos.x - 1, drawPos.y - 5}, 1.5f, (Color){255,255,255,160});
        } else {
            /* herb — small leaf shapes */
            Color dark = colorLerp(it->color, BLACK, 0.3f);
            DrawCircleV(drawPos, it->radius, it->color);
            DrawCircleV((Vector2){drawPos.x - 4, drawPos.y - 4}, it->radius * 0.55f, dark);
            DrawCircleV((Vector2){drawPos.x + 4, drawPos.y - 4}, it->radius * 0.55f, dark);
        }

        /* Score label pop */
        (void)itemScores[type];
    }
}

static void drawWindIndicator(Wind *w, float time) {
    /* Panel */
    int px = SCREEN_W - 130, py = 10;
    DrawRectangleRounded((Rectangle){(float)px, (float)py, 118, 52}, 0.3f, 6, (Color){0,0,0,120});
    DrawRectangleRoundedLines((Rectangle){(float)px, (float)py, 118, 52}, 0.3f, 6, (Color){180,220,255,100});

    DrawText("WIND", px + 8, py + 7, 11, (Color){180,220,255,220});

    /* Arrow */
    float arrowBob = sinf(time * 3.0f) * 2.0f;
    Vector2 center = { px + 59.0f, py + 34.0f + arrowBob };
    float arrowLen = 22.0f * w->strength + 4.0f;
    Vector2 tip    = { center.x + w->dir.x * arrowLen, center.y + w->dir.y * arrowLen };
    Vector2 tail   = { center.x - w->dir.x * arrowLen * 0.5f, center.y - w->dir.y * arrowLen * 0.5f };

    /* Arrow shaft */
    DrawLineEx(tail, tip, 2.5f, (Color){140, 210, 255, 220});

    /* Arrowhead */
    Vector2 perp = { -w->dir.y * 5.5f, w->dir.x * 5.5f };
    Vector2 ah1  = { tip.x - w->dir.x*8 + perp.x, tip.y - w->dir.y*8 + perp.y };
    Vector2 ah2  = { tip.x - w->dir.x*8 - perp.x, tip.y - w->dir.y*8 - perp.y };
    DrawTriangle(tip, ah1, ah2, (Color){140, 210, 255, 255});

    /* Wind particles flying across screen */
    (void)time;
}

static void drawSunIndicator(Sun *s) {
    int px = SCREEN_W - 260, py = 10;
    DrawRectangleRounded((Rectangle){(float)px, (float)py, 118, 52}, 0.3f, 6, (Color){0,0,0,120});
    DrawRectangleRoundedLines((Rectangle){(float)px, (float)py, 118, 52}, 0.3f, 6, (Color){255,220,100,100});

    DrawText("SUN", px + 8, py + 7, 11, (Color){255,230,100,220});

    /* Sun circle */
    float sunR = 8.0f + s->intensity * 6.0f;
    Color sunCol = colorLerp((Color){80,80,140,200}, (Color){255,220,80,255}, s->intensity);
    DrawCircle(px + 30, py + 32, sunR, sunCol);

    /* Rays */
    int rays = 8;
    for (int r = 0; r < rays; r++) {
        float angle = (float)r / rays * 2.0f * PI + s->time * 0.5f;
        float inner = sunR + 3.0f;
        float outer = sunR + 5.0f + s->intensity * 5.0f;
        DrawLineEx(
            (Vector2){ px + 30 + cosf(angle)*inner, py + 32 + sinf(angle)*inner },
            (Vector2){ px + 30 + cosf(angle)*outer, py + 32 + sinf(angle)*outer },
            1.5f, sunCol
        );
    }

    /* Bar */
    DrawRectangle(px + 50, py + 26, 60, 10, (Color){30,30,30,160});
    DrawRectangle(px + 50, py + 26, (int)(60 * s->intensity), 10, sunCol);
    DrawRectangleLines(px + 50, py + 26, 60, 10, (Color){255,220,100,120});

    const char *label = s->intensity > 0.7f ? "Bright" : s->intensity > 0.4f ? "Partly" : "Dim";
    DrawText(label, px + 53, py + 38, 10, (Color){255,230,100,200});
}

static void drawHUD(int score, int collected, Wind *w, Sun *s, float time) {
    /* Top bar background */
    DrawRectangle(0, 0, SCREEN_W, 58, (Color){0, 0, 0, 170});
    DrawRectangle(0, 56, SCREEN_W, 2, (Color){255,220,100,60});

    /* Title */
    DrawText("WIND & SUN: FORAGER", 12, 8, 18, (Color){255,230,130,255});

    /* Score */
    char scoreBuf[64];
    snprintf(scoreBuf, sizeof(scoreBuf), "Score: %d", score);
    DrawText(scoreBuf, 12, 32, 16, WHITE);

    /* Collected */
    char collBuf[64];
    snprintf(collBuf, sizeof(collBuf), "Collected: %d", collected);
    DrawText(collBuf, 160, 32, 16, (Color){180,255,180,255});

    /* Wind name */
    float windAngle = atan2f(w->dir.y, w->dir.x) * RAD2DEG;
    const char *windDir;
    if      (windAngle < -157.5f || windAngle >= 157.5f) windDir = "W";
    else if (windAngle < -112.5f) windDir = "NW";
    else if (windAngle <  -67.5f) windDir = "N";
    else if (windAngle <  -22.5f) windDir = "NE";
    else if (windAngle <   22.5f) windDir = "E";
    else if (windAngle <   67.5f) windDir = "SE";
    else if (windAngle <  112.5f) windDir = "S";
    else                          windDir = "SW";

    char windBuf[32];
    snprintf(windBuf, sizeof(windBuf), "Wind: %s (%.0f%%)", windDir, w->strength * 100.0f);
    DrawText(windBuf, 320, 32, 14, (Color){140, 210, 255, 220});

    drawWindIndicator(w, time);
    drawSunIndicator(s);

    (void)s;
}

/* Collect popup */
typedef struct {
    Vector2 pos;
    char    text[32];
    float   life;      /* countdown from 1 */
    Color   color;
} Popup;

#define MAX_POPUPS 16
static Popup popups[MAX_POPUPS];
static int   popupCount = 0;

static void addPopup(Vector2 pos, int pts, Color col, const char *name) {
    if (popupCount >= MAX_POPUPS) return;
    Popup *p  = &popups[popupCount++];
    p->pos    = pos;
    p->life   = 1.0f;
    p->color  = col;
    snprintf(p->text, sizeof(p->text), "+%d %s", pts, name);
}

static void updatePopups(float dt) {
    for (int i = 0; i < popupCount; ) {
        popups[i].life -= dt * 1.6f;
        if (popups[i].life <= 0) {
            popups[i] = popups[--popupCount];
        } else {
            i++;
        }
    }
}

static void drawPopups(void) {
    for (int i = 0; i < popupCount; i++) {
        Popup *p = &popups[i];
        float alpha = p->life > 0.5f ? 1.0f : p->life * 2.0f;
        float rise  = (1.0f - p->life) * 30.0f;
        Color c     = p->color;
        c.a         = (unsigned char)(alpha * 220);
        DrawText(p->text, (int)p->pos.x - 20, (int)p->pos.y - 20 - (int)rise, 15, c);
    }
}

/* Wind particles */
typedef struct {
    Vector2 pos;
    float   life;
    float   speed;
    float   size;
} WParticle;

#define MAX_WPART 60
static WParticle wparts[MAX_WPART];
static int       wpartCount = 0;

static void spawnWindParticle(Wind *w) {
    if (wpartCount >= MAX_WPART) return;
    WParticle *wp = &wparts[wpartCount++];
    /* spawn on edge opposite to wind direction */
    Vector2 edge;
    edge.x = (w->dir.x < 0) ? SCREEN_W + 10.0f : -10.0f;
    edge.y = randf(60, (float)SCREEN_H);
    wp->pos   = edge;
    wp->life  = 1.0f;
    wp->speed = randf(80.0f, 200.0f) * w->strength;
    wp->size  = randf(1.0f, 3.5f);
}

static void updateWindParticles(Wind *w, float dt) {
    /* Spawn */
    static float spawnTimer = 0;
    spawnTimer += dt;
    float rate = 0.04f / (w->strength + 0.1f);
    while (spawnTimer >= rate) {
        spawnTimer -= rate;
        spawnWindParticle(w);
    }

    for (int i = 0; i < wpartCount; ) {
        WParticle *wp = &wparts[i];
        wp->pos.x += w->dir.x * wp->speed * dt;
        wp->pos.y += w->dir.y * wp->speed * dt;
        wp->life  -= dt * 0.7f;

        bool offscreen = (wp->pos.x < -20 || wp->pos.x > SCREEN_W + 20 ||
                          wp->pos.y < 60   || wp->pos.y > SCREEN_H + 20);
        if (wp->life <= 0 || offscreen) {
            wparts[i] = wparts[--wpartCount];
        } else {
            i++;
        }
    }
}

static void drawWindParticles(void) {
    for (int i = 0; i < wpartCount; i++) {
        WParticle *wp = &wparts[i];
        float a = wp->life * 120.0f;
        Color c = { 200, 230, 255, (unsigned char)a };
        DrawCircleV(wp->pos, wp->size, c);
    }
}

/* ─── Main ──────────────────────────────────────────────────────────── */

int main(void) {
    InitWindow(SCREEN_W, SCREEN_H, "Wind & Sun: Forager");
    SetTargetFPS(TARGET_FPS);
    srand((unsigned int)GetTime() * 1000 + 42);

    Player player;
    Wind   wind;
    Sun    sun;

    playerInit(&player);
    windInit(&wind);
    sunInit(&sun);

    /* Items */
    Item items[MAX_ITEMS];
    for (int i = 0; i < MAX_ITEMS; i++) spawnItem(&items[i]);

    int   score     = 0;
    int   collected = 0;
    float time      = 0;

    /* ── Game loop ── */
    while (!WindowShouldClose()) {
        float dt = GetFrameTime();
        if (dt > 0.05f) dt = 0.05f;   /* cap delta to avoid spiral of death */
        time += dt;

        /* Update */
        windUpdate(&wind, dt);
        sunUpdate(&sun, dt);
        playerUpdate(&player, &wind, dt);
        updateWindParticles(&wind, dt);
        updatePopups(dt);

        /* Check collection */
        for (int i = 0; i < MAX_ITEMS; i++) {
            Item *it = &items[i];
            if (!it->active) {
                it->respawnTimer += dt;
                if (it->respawnTimer >= ITEM_RESPAWN_S) spawnItem(it);
                continue;
            }
            float dx   = player.pos.x - it->pos.x;
            float dy   = player.pos.y - it->pos.y;
            float dist = sqrtf(dx*dx + dy*dy);
            if (dist < player.radius + it->radius * 1.3f) {
                /* Collect */
                int type   = (int)it->glowPulse;
                int pts    = itemScores[type];
                score     += pts;
                collected++;
                addPopup(it->pos, pts, it->color, itemNames[type]);
                it->active      = false;
                it->respawnTimer = 0;
            }
        }

        /* ── Draw ── */
        BeginDrawing();

        drawBackground(&sun);
        drawWindParticles();
        drawItems(items, MAX_ITEMS, time);
        drawPlayer(&player, time);
        drawPopups();
        drawHUD(score, collected, &wind, &sun, time);

        /* FPS (small, bottom corner) */
        DrawText(TextFormat("FPS:%d", GetFPS()), 4, SCREEN_H - 16, 11, (Color){255,255,255,80});

        EndDrawing();
    }

    CloseWindow();
    return 0;
}
