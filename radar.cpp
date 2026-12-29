// Radar3D 0.4: наклон миникарты. GTA SA 2.00, 32 бита
#include <mod/amlmod.h>
#include <stdint.h>

MYMOD(my.gtasa.radar3d, Radar3D, 0.4, Me)
NEEDGAME(com.rockstargames.gtasa)

#define TILT 0.35f   // сила наклона: 0 - нет, 0.45 - очень сильный
#define CUTS 6       // на сколько частей дробить кусок карты, чтобы дороги не ломались

struct Vec2 { float x, y; };

// эту функцию только вызываем: игра встроила её код в отрисовку, хук на неё не действует
static void (*ToScreen)(Vec2*, const Vec2*);

static bool inHud = false;    // сейчас рисуется радар на экране (не карта в меню)
static bool inPoly = false;   // сейчас рисуется кусок карты

struct Vert { float x, y, z, rhw; uint32_t color; float u, v; };   // так вершину хранит игра

struct Frame { float cx, cy, rx, ry; };   // центр и половина размера радара на экране

static bool GetFrame(Frame& f)
{
    Vec2 z = {0, 0}, r = {1, 0}, t = {0, 1}, c, ex, ey;
    ToScreen(&c, &z);
    ToScreen(&ex, &r);
    ToScreen(&ey, &t);
    f.cx = c.x; f.cy = c.y; f.rx = ex.x - c.x; f.ry = c.y - ey.y;
    return f.rx >= 1.0f && f.ry >= 1.0f;
}

// игрок остаётся в центре, даль (верх) сужается, ближнее (низ) растягивается
static void Tilt(const Frame& f, float& x, float& y)
{
    float u = (x - f.cx) / f.rx, v = (y - f.cy) / f.ry;
    float d = 1.0f - TILT * v;
    if (d < 0.3f) d = 0.3f;
    x = f.cx + u * (1.0f + TILT) / d * f.rx;
    y = f.cy + v * (1.0f + TILT) / d * f.ry;
}

// отрезает от многоугольника всё, что вышло за одну сторону рамки
static int Cut(const Vert* in, int n, Vert* out, bool byY, float sign, float limit)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        const Vert &a = in[i], &b = in[(i + 1) % n];
        float da = limit - sign * (byY ? a.y : a.x);
        float db = limit - sign * (byY ? b.y : b.x);
        if (da >= 0) out[m++] = a;
        if ((da >= 0) != (db >= 0)) {
            float k = da / (da - db);
            Vert p = a;
            p.x += (b.x - a.x) * k; p.y += (b.y - a.y) * k;
            p.u += (b.u - a.u) * k; p.v += (b.v - a.v) * k;
            out[m++] = p;
        }
    }
    return m;
}

static void (*Hud_orig)();
static void Hud_hook() { inHud = true; Hud_orig(); inHud = false; }

static void (*Section_orig)(int, int, int);
static void Section_hook(int a, int b, int c) { inPoly = inHud; Section_orig(a, b, c); inPoly = false; }

static void (*Area_orig)(const void*, const void*, bool);
static void Area_hook(const void* rect, const void* col, bool f) { inPoly = inHud; Area_orig(rect, col, f); inPoly = false; }

typedef void (*Draw_t)(int, Vert*, int, uint16_t*, int);
static Draw_t Draw_orig;

static Vert Mix(const Vert& a, const Vert& b, const Vert& c, float i, float j)
{
    Vert p = a;
    p.x += (b.x - a.x) * i + (c.x - a.x) * j;
    p.y += (b.y - a.y) * i + (c.y - a.y) * j;
    p.u += (b.u - a.u) * i + (c.u - a.u) * j;
    p.v += (b.v - a.v) * i + (c.v - a.v) * j;
    return p;
}

static void Draw_hook(int type, Vert* v, int n, uint16_t* idx, int ni)
{
    Frame f;
    if (!inPoly || n < 3 || n > 16 || !GetFrame(f)) { Draw_orig(type, v, n, idx, ni); return; }

    static Vert out[CUTS * CUTS * 8];
    static uint16_t ind[CUTS * CUTS * 18];
    for (int t = 1; t + 1 < n; t++) {          // кусок карты - веер треугольников
        int nv = 0, nind = 0;
        for (int i = 0; i < CUTS; i++)
            for (int j = 0; i + j < CUTS; j++)
                for (int half = 0; half < 2; half++) {
                    if (half && i + j + 1 >= CUTS) break;
                    const float s = 1.0f / CUTS;
                    Vert poly[12], tmp[12];
                    poly[0] = Mix(v[0], v[t], v[t+1], (i + half) * s, j * s);
                    poly[1] = Mix(v[0], v[t], v[t+1], (i + 1) * s, (j + half) * s);
                    poly[2] = Mix(v[0], v[t], v[t+1], i * s, (j + 1) * s);
                    for (int k = 0; k < 3; k++) Tilt(f, poly[k].x, poly[k].y);
                    int m = Cut(poly, 3, tmp, false,  1.0f,   f.cx + f.rx);
                    m = Cut(tmp, m, poly, false, -1.0f, -(f.cx - f.rx));
                    m = Cut(poly, m, tmp, true,   1.0f,   f.cy + f.ry);
                    m = Cut(tmp, m, poly, true,  -1.0f, -(f.cy - f.ry));
                    if (m < 3 || nv + m > CUTS * CUTS * 8) continue;
                    for (int k = 2; k < m; k++) {
                        ind[nind++] = nv; ind[nind++] = nv + k - 1; ind[nind++] = nv + k;
                    }
                    for (int k = 0; k < m; k++) out[nv++] = poly[k];
                }
        if (nind) Draw_orig(3, out, nv, ind, nind);   // 3 = список треугольников
    }
}

// значки и стрелка игрока
static void TiltIcon(float& x, float& y)
{
    Frame f;
    if (!GetFrame(f)) return;
    Tilt(f, x, y);
    if (x < f.cx - f.rx) x = f.cx - f.rx;
    if (x > f.cx + f.rx) x = f.cx + f.rx;
    if (y < f.cy - f.ry) y = f.cy - f.ry;
    if (y > f.cy + f.ry) y = f.cy + f.ry;
}

static void (*Sprite_orig)(uint16_t, float, float, uint8_t);
static void Sprite_hook(uint16_t id, float x, float y, uint8_t a)
{
    if (inHud) TiltIcon(x, y);
    Sprite_orig(id, x, y, a);
}

static void (*Rot_orig)(void*, float, float, float, float, uint32_t);
static void Rot_hook(void* s, float x, float y, float ang, float size, uint32_t col)
{
    if (inHud) TiltIcon(x, y);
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
    // отрисовку треугольников перехватываем подменой ссылки на неё, код игры не патчим
    uintptr_t base = aml->GetLib("libGTASA.so");
    if (base) aml->HookPLT((void*)(base + 0x67053C), (void*)Draw_hook, (void**)&Draw_orig);
    HOOK("_ZN6CRadar15DrawRadarSpriteEtffh", Sprite_hook, Sprite_orig);
    HOOK("_ZN6CRadar23DrawRotatingRadarSpriteEP9CSprite2dffff5CRGBA", Rot_hook, Rot_orig);
}
