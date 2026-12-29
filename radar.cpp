// Radar3D 0.3: наклон миникарты. GTA SA 2.00, 32 бита
#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(my.gtasa.radar3d, Radar3D, 0.3, Me)
NEEDGAME(com.rockstargames.gtasa)

#define TILT 0.20f   // сила наклона: 0 - нет, 0.3 - сильный

struct Vec2 { float x, y; };

// эту функцию только вызываем: игра встроила её код в отрисовку, хук на неё не действует
static void (*ToScreen)(Vec2*, const Vec2*);

static bool inHud = false;    // сейчас рисуется радар на экране (не карта в меню)
static bool inPoly = false;   // сейчас рисуется кусок карты

static float Clamp(float a) { return a < -1.0f ? -1.0f : (a > 1.0f ? 1.0f : a); }

static void Tilt(float& x, float& y, bool clamp)
{
    Vec2 z = {0, 0}, r = {1, 0}, t = {0, 1}, c, ex, ey;
    ToScreen(&c, &z);
    ToScreen(&ex, &r);
    ToScreen(&ey, &t);
    float rx = ex.x - c.x, ry = c.y - ey.y;
    if (rx < 1.0f || ry < 1.0f) return;

    float u = (x - c.x) / rx, v = (y - c.y) / ry;
    float d = 1.0f - TILT * v;
    if (d < 0.5f) d = 0.5f;
    float nu = u * (1.0f + TILT) / d;
    float nv = (v - TILT) / d;
    if (clamp) { nu = Clamp(nu); nv = Clamp(nv); }   // чтобы карта не вылезала за рамку
    x = c.x + nu * rx;
    y = c.y + nv * ry;
}

static void (*Hud_orig)();
static void Hud_hook() { inHud = true; Hud_orig(); inHud = false; }

static void (*Section_orig)(int, int, int);
static void Section_hook(int a, int b, int c) { inPoly = inHud; Section_orig(a, b, c); inPoly = false; }

static void (*Area_orig)(const void*, const void*, bool);
static void Area_hook(const void* rect, const void* col, bool f) { inPoly = inHud; Area_orig(rect, col, f); inPoly = false; }

static void (*Verts_orig)(int, float*, float*, const void*);
static void Verts_hook(int n, float* pos, float* uv, const void* col)
{
    if (!inPoly || n < 1 || n > 16) { Verts_orig(n, pos, uv, col); return; }
    float p[32];
    for (int i = 0; i < n; i++) {
        p[i*2] = pos[i*2];
        p[i*2+1] = pos[i*2+1];
        Tilt(p[i*2], p[i*2+1], true);
    }
    Verts_orig(n, p, uv, col);
}

// значки и стрелка игрока
static void (*Sprite_orig)(uint16_t, float, float, uint8_t);
static void Sprite_hook(uint16_t id, float x, float y, uint8_t a)
{
    if (inHud) Tilt(x, y, false);
    Sprite_orig(id, x, y, a);
}

static void (*Rot_orig)(void*, float, float, float, float, uint32_t);
static void Rot_hook(void* s, float x, float y, float ang, float size, uint32_t col)
{
    if (inHud) Tilt(x, y, false);
    Rot_orig(s, x, y, ang, size, col);
}

#define HOOK(name, fn, orig) do { void* p = (void*)aml->GetSym(game, name); \
    if (p) aml->Hook(p, (void*)fn, (void**)&orig); } while (0)

ON_MOD_LOAD()
{
    void* game = aml->GetLibHandle("libGTASA.so");
    if (!game) return;
    ToScreen = (void (*)(Vec2*, const Vec2*))aml->GetSym(game, "_ZN6CRadar32TransformRadarPointToScreenSpaceER9CVector2DRKS0_");
    if (!ToScreen) return;
    HOOK("_ZN4CHud9DrawRadarEv", Hud_hook, Hud_orig);
    HOOK("_ZN6CRadar16DrawRadarSectionEiii", Section_hook, Section_orig);
    HOOK("_ZN6CRadar15DrawAreaOnRadarERK5CRectRK5CRGBAb", Area_hook, Area_orig);
    // SetVertices нельзя патчить по началу (там условный выход), поэтому подменяем ссылку на неё
    uintptr_t base = aml->GetLib("libGTASA.so");
    if (base) aml->HookPLT((void*)(base + 0x66E654), (void*)Verts_hook, (void**)&Verts_orig);
    HOOK("_ZN6CRadar15DrawRadarSpriteEtffh", Sprite_hook, Sprite_orig);
    HOOK("_ZN6CRadar23DrawRotatingRadarSpriteEP9CSprite2dffff5CRGBA", Rot_hook, Rot_orig);
}
