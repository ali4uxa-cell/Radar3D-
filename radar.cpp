// Radar3D 2.7: наклон миникарты. GTA SA 2.00, 32 бита
#include <mod/amlmod.h>
#include <mod/config.h>
#include <stdint.h>

MYMODCFG(my.gtasa.radar3d, Radar3D, 2.7, Me)
NEEDGAME(com.rockstargames.gtasa)

#define BASE_TILT 0.30f   // наклон, когда стоим: 0 - нет
#define SPEED_TILT 0.05f  // добавка к наклону на большой скорости
#define SHADE 0.08f       // дымка вдали: 0 - выключить
#define FLAT 0.90f        // высота радара: 1 - круг, меньше - сплюснутый
#define ICON_DEPTH 0.22f  // насколько дальние значки меньше, а ближние больше
#define SHADOW 0.07f      // сдвиг тени под радаром: 0 - без тени

#define LIFT 0.28f        // толщина значка (доля его высоты): 0 - плоский
#define ICON_SHADOW 0.20f // сдвиг тени значка (доля его высоты)
#define MENU_3D 1         // объёмные значки на большой карте: 0 - выключить
#define LAYERS 10         // слоёв в боковой грани значка

// цвета в формате CRGBA: младший байт - красный, старший - прозрачность
// бок значка: внизу тёмный, к верху светлее (i - номер слоя)
static uint8_t SideByte(uint8_t v, int i) { return (uint8_t)(v * (0.20f + 0.45f * i / LAYERS)); }
static uint32_t Side(uint32_t c, int i)
{
    return (c & 0xFF000000u) | SideByte(c, i) | (SideByte(c >> 8, i) << 8) | ((uint32_t)SideByte(c >> 16, i) << 16);
}
static uint32_t Shade(uint32_t c)  { return ((c >> 25) << 24); }                            // полупрозрачная тень

static float TILT = BASE_TILT;   // текущий наклон
#define CELLS 8      // на сколько клеток по стороне дробить радар: больше - ровнее дороги

struct Vec2 { float x, y; };

// эту функцию только вызываем: игра встроила её код в отрисовку, хук на неё не действует
static void (*ToScreen)(Vec2*, const Vec2*);

static bool inHud = false;    // сейчас рисуется радар на экране (не карта в меню)
static bool inPoly = false;   // сейчас рисуется кусок карты
static bool inBlips = false;  // сейчас рисуются значки
static float spriteScale = 0; // не 0: рисуется картинка-значок такого размера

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
    y = f.cy + v * (1.0f + TILT) / d * f.ry * FLAT;
}

// размер значка по его месту на уже наклонённом радаре
static float Depth(const Frame& f, float y)
{
    float v = (y - f.cy) / (f.ry * FLAT);
    if (v < -1) v = -1;
    if (v > 1) v = 1;
    return 1.0f + ICON_DEPTH * v;
}

// отрезает часть куска карты по прямой a*x + b*y + c >= 0 (координаты радара)
static int Cut(const Vec2* in, int n, Vec2* out, float a, float b, float c)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        Vec2 p = in[i], q = in[(i + 1) % n];
        float dp = a * p.x + b * p.y + c, dq = a * q.x + b * q.y + c;
        if (dp >= 0) out[m++] = p;
        if ((dp >= 0) != (dq >= 0)) {
            float k = dp / (dp - dq);
            out[m].x = p.x + (q.x - p.x) * k;
            out[m].y = p.y + (q.y - p.y) * k;
            m++;
        }
    }
    return m;
}

// Заранее обрезаем кусок так, чтобы после наклона он точно попал в рамку.
// Координаты текстуры игра посчитает сама уже по обрезанным точкам.
static int (*Clip_orig)(Vec2*, const Vec2*);
static int Clip_hook(Vec2* out, const Vec2* in)
{
    int n = Clip_orig(out, in);
    if (!inPoly || n < 3 || n > 8) return n;
    Vec2 a[16], b[16];
    int m = Cut(out, n, a, -(1.0f + TILT), TILT, 1.0f);      // правый край
    m = Cut(a, m, b, 1.0f + TILT, TILT, 1.0f);               // левый край
    m = Cut(b, m, a, 0.0f, 1.0f, 1.0f / (1.0f + 2 * TILT));  // нижний край
    int k = 0;                       // убираем совпавшие соседние точки
    for (int i = 0; i < m; i++) {
        Vec2 q = a[(i + 1) % m];
        float dx = a[i].x - q.x, dy = a[i].y - q.y;
        if (dx*dx + dy*dy > 1e-10f) a[k++] = a[i];
    }
    if (k < 3 || k > 8) return 0;    // игра ждёт не больше 8 точек
    for (int i = 0; i < k; i++) out[i] = a[i];
    return k;
}

static void (*Section_orig)(int, int, int);
static void Section_hook(int a, int b, int c) { inPoly = inHud; Section_orig(a, b, c); inPoly = false; }

static void (*Area_orig)(const void*, const void*, bool);
static void Area_hook(const void* rect, const void* col, bool f) { inPoly = inHud; Area_orig(rect, col, f); inPoly = false; }

struct Pt { float x, y, u, v; };

static void (*Verts_orig)(int, float*, float*, const void*);
typedef void (*Draw_t)(int, void*, int, uint16_t*, int);
static Draw_t Draw_orig;

// последний кусок карты, который игра приготовила к отрисовке
static Pt piece[16];
static int pieceN = 0;
static uint32_t pieceColor;

static void Verts_hook(int n, float* pos, float* uv, const void* col)
{
    pieceN = 0;
    if (inPoly && n >= 3 && n <= 8) {
        for (int i = 0; i < n; i++) piece[i] = { pos[i*2], pos[i*2+1], uv[i*2], uv[i*2+1] };
        pieceColor = *(const uint32_t*)col;
        pieceN = n;
    }
    Verts_orig(n, pos, uv, col);
}

// оставляет часть многоугольника по одну сторону от прямой x = limit (или y = limit)
static int Slice(const Pt* in, int n, Pt* out, bool byY, float sign, float limit)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        Pt a = in[i], b = in[(i + 1) % n];
        float da = sign * ((byY ? a.y : a.x) - limit);
        float db = sign * ((byY ? b.y : b.x) - limit);
        if (da >= 0) out[m++] = a;
        if ((da >= 0) != (db >= 0)) {
            float k = da / (da - db);
            out[m++] = { a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k,
                         a.u + (b.u - a.u) * k, a.v + (b.v - a.v) * k };
        }
    }
    return m;
}

static void Draw_hook(int type, void* verts, int n, uint16_t* idx, int ni)
{
    Frame f;
    if (!inPoly || pieceN == 0 || ni != 3 * pieceN - 6 || !GetFrame(f)) { Draw_orig(type, verts, n, idx, ni); return; }
    int corners = pieceN;    // n от игры всегда 8, настоящее число углов - у нас
    pieceN = 0;

    float w = 2 * f.rx / CELLS, h = 2 * f.ry / CELLS;
    for (int i = 0; i < CELLS; i++)
        for (int j = 0; j < CELLS; j++) {
            float x0 = f.cx - f.rx + i * w, y0 = f.cy - f.ry + j * h;
            Pt a[16], b[16];
            int m = Slice(piece, corners, a, false,  1, x0);
            m = Slice(a, m, b, false, -1, x0 + w);
            m = Slice(b, m, a, true,   1, y0);
            m = Slice(a, m, b, true,  -1, y0 + h);
            if (m < 3 || m > 12) continue;

            // чем дальше ряд клеток от центра вверх, тем он темнее
            float far = 1.0f - 2.0f * (j + 0.5f) / CELLS;   // 1 - верх, 0 и меньше - центр и низ
            float light = far > 0 ? 1.0f - SHADE * far : 1.0f;
            uint32_t color = pieceColor;
            uint8_t* rgb = (uint8_t*)&color;                 // прозрачность (4-й байт) не трогаем
            for (int k = 0; k < 3; k++) rgb[k] = (uint8_t)(rgb[k] * (1.0f - (1.0f - light) * (k == 0 ? 1.0f : k == 1 ? 0.75f : 0.35f)));

            float pos[24], uv[24];
            for (int k = 0; k < m; k++) {
                pos[k*2] = b[k].x; pos[k*2+1] = b[k].y;
                Tilt(f, pos[k*2], pos[k*2+1]);
                uv[k*2] = b[k].u; uv[k*2+1] = b[k].v;
            }
            // в буфере игры (maVertices) всего 8 вершин: большой кусок рисуем за два раза
            for (int first = 1; first < m - 1; first += 6) {
                int count = m - first;           // вершин помимо нулевой
                if (count > 7) count = 7;
                float p[16], t[16];
                for (int k = 0; k <= count; k++) {
                    int src = k == 0 ? 0 : first + k - 1;
                    p[k*2] = pos[src*2]; p[k*2+1] = pos[src*2+1];
                    t[k*2] = uv[src*2];  t[k*2+1] = uv[src*2+1];
                }
                int total = count + 1, c = 0;
                uint16_t ind[18];
                for (int k = 2; k < total; k++) { ind[c++] = 0; ind[c++] = k - 1; ind[c++] = k; }
                Verts_orig(total, p, t, &color);        // вершины записывает сама игра
                Draw_orig(type, verts, total, ind, c);
            }
        }
}

// значки и стрелка игрока; возвращает их размер
static float TiltIcon(float& x, float& y)
{
    Frame f;
    if (!GetFrame(f)) return 1.0f;
    // игра держит далёкие значки на круге, а радар квадратный: переносим их на край рамки
    float u = (x - f.cx) / f.rx, v = (y - f.cy) / f.ry;
    if (u*u + v*v >= 0.97f * 0.97f) {
        float au = u < 0 ? -u : u, av = v < 0 ? -v : v, m = au > av ? au : av;
        x = f.cx + u / m * f.rx; y = f.cy + v / m * f.ry;
    }
    Tilt(f, x, y);
    // за рамкой: возвращаем на край по лучу от игрока, направление не меняется
    float ku = (x - f.cx) / f.rx, kv = (y - f.cy) / (f.ry * FLAT);
    if (ku < 0) ku = -ku;
    if (kv < 0) kv = -kv;
    float k = ku > kv ? ku : kv;
    if (k > 1) { x = f.cx + (x - f.cx) / k; y = f.cy + (y - f.cy) / k; }
    return Depth(f, y);
}

static void (*Sprite_orig)(uint16_t, float, float, uint8_t);
static void Sprite_hook(uint16_t id, float x, float y, uint8_t a)
{

    if (inHud) spriteScale = TiltIcon(x, y);
    else if (MENU_3D && inBlips) spriteScale = 1;   // в меню без наклона: метки остаются на местах
    Sprite_orig(id, x, y, a);
    spriteScale = 0;

}

// CRGBA у игры передаётся указателем, хотя в имени функции он "по значению"
static void (*Rot_orig)(void*, float, float, float, float, const uint32_t*);
static void Rot_hook(void* s, float x, float y, float ang, float size, const uint32_t* col)
{
    bool menu = MENU_3D && !inHud && inBlips;
    if (!inHud && !menu) { Rot_orig(s, x, y, ang, size, col); return; }

    if (inHud) size *= TiltIcon(x, y);
    uint32_t color = *col, shade = Shade(color);
    float d = 2 * size * ICON_SHADOW, h = 2 * size * LIFT;
    Rot_orig(s, x + d, y + d * 0.6f, ang, size, &shade);
    for (int i = 0; i < LAYERS; i++) {
        uint32_t side = Side(color, i);
        Rot_orig(s, x, y - h * i / LAYERS, ang, size, &side);
    }
    Rot_orig(s, x, y - h, ang, size, &color);

}

// квадратные и треугольные метки (цели, люди, машины) игра рисует отдельной функцией
static void (*Trace_orig)(float, float, uint32_t, uint8_t, uint8_t, uint8_t, uint8_t, uint8_t);
static void Trace_hook(float x, float y, uint32_t size, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t kind)
{
    bool menu = MENU_3D && !inHud && inBlips;
    if (!inHud && !menu) { Trace_orig(x, y, size, r, g, b, a, kind); return; }

    if (inHud) size = (uint32_t)(size * TiltIcon(x, y) + 0.5f);
    float d = 2 * size * ICON_SHADOW, h = 2 * size * LIFT;
    Trace_orig(x + d, y + d * 0.6f, size, 0, 0, 0, a / 2, kind);
    for (int i = 0; i < LAYERS; i++)
        Trace_orig(x, y - h * i / LAYERS, size, SideByte(r, i), SideByte(g, i), SideByte(b, i), a, kind);
    Trace_orig(x, y - h, size, r, g, b, a, kind);

}

static void (*Blips_orig)(float);
static void Blips_hook(float a)
{
    inBlips = true; Blips_orig(a); inBlips = false;

}

struct Rect { float x1, y1, x2, y2; };

static float Abs(float a) { return a < 0 ? -a : a; }

// картинки-значки и четыре четверти рамки радара
static void (*Rect_orig)(void*, const Rect*, const uint32_t*);
static void Rect_hook(void* s, const Rect* in, const uint32_t* col)
{
    Frame f;
    bool menuIcon = !inHud && spriteScale > 0;
    if (!menuIcon && (!inHud || !GetFrame(f))) { Rect_orig(s, in, col); return; }
    Rect r = *in;
    if (spriteScale > 0) {
        float mx = (r.x1 + r.x2) / 2, my = (r.y1 + r.y2) / 2;
        r.x1 = mx + (r.x1 - mx) * spriteScale; r.x2 = mx + (r.x2 - mx) * spriteScale;
        r.y1 = my + (r.y1 - my) * spriteScale; r.y2 = my + (r.y2 - my) * spriteScale;
        float size = Abs(r.y2 - r.y1), d = size * ICON_SHADOW, h = size * LIFT;
        uint32_t shade = Shade(*col);
        Rect t = { r.x1 + d, r.y1 + d * 0.6f, r.x2 + d, r.y2 + d * 0.6f };
        Rect_orig(s, &t, &shade);
        for (int i = 0; i < LAYERS; i++) {
            float up = h * i / LAYERS;
            t = { r.x1, r.y1 - up, r.x2, r.y2 - up };
            uint32_t side = Side(*col, i);
            Rect_orig(s, &t, &side);
        }
        r.y1 -= h; r.y2 -= h;
    } else if (!inBlips) {
        // четверть рамки: один угол в центре радара
        bool cornerX = Abs(r.x1 - f.cx) < 0.15f * f.rx || Abs(r.x2 - f.cx) < 0.15f * f.rx;
        bool cornerY = Abs(r.y1 - f.cy) < 0.15f * f.ry || Abs(r.y2 - f.cy) < 0.15f * f.ry;
        if (cornerX && cornerY && Abs(r.x2 - r.x1) < 1.6f * f.rx && Abs(r.y2 - r.y1) < 1.6f * f.ry) {
            r.y1 = f.cy + (r.y1 - f.cy) * FLAT;
            r.y2 = f.cy + (r.y2 - f.cy) * FLAT;
            if (SHADOW > 0 && (r.y1 + r.y2) / 2 > f.cy) {   // тень только под нижней половиной
                Rect sh = r;
                sh.y1 += SHADOW * f.ry; sh.y2 += SHADOW * f.ry;
                uint32_t black = (*col & 0xFF000000u) / 2 & 0xFF000000u;
                Rect_orig(s, &sh, &black);
            }
        }
    }
    Rect_orig(s, &r, col);
}

// наклон плавно растёт со скоростью
static float* (*Speed)(int);
static void* (*Ped)(int);
static void UpdateTilt()
{
    float k = 0;
    float* v = (Speed && Ped && Ped(-1)) ? Speed(-1) : nullptr;   // без игрока скорость не спрашиваем
    if (v) k = __builtin_sqrtf(v[0]*v[0] + v[1]*v[1]) / 0.8f;   // 0.8 - примерно 140 км/ч
    if (k > 1) k = 1;
    TILT += (BASE_TILT + SPEED_TILT * k - TILT) * 0.04f;
}

static void (*Hud_orig)();
static void Hud_hook()
{
    UpdateTilt();

    inHud = true; Hud_orig(); inHud = false;

}

#define HOOK(name, fn, orig) do { void* p = (void*)aml->GetSym(game, name); \
    if (p) aml->Hook(p, (void*)fn, (void**)&orig); } while (0)

ON_MOD_LOAD()
{
    // выключатель: configs/my.gtasa.radar3d.ini, Enabled = 0 или 1, затем перезапуск игры
    bool enabled = cfg->Bind("Enabled", true)->GetBool();
    cfg->Save();
    if (!enabled) return;
    void* game = aml->GetLibHandle("libGTASA.so");
    if (!game) return;
    ToScreen = (void (*)(Vec2*, const Vec2*))aml->GetSym(game, "_ZN6CRadar32TransformRadarPointToScreenSpaceER9CVector2DRKS0_");
    if (!ToScreen) return;
    Ped = (void* (*)(int))aml->GetSym(game, "_Z13FindPlayerPedi");
    Speed = (float* (*)(int))aml->GetSym(game, "_Z15FindPlayerSpeedi");
    HOOK("_ZN6CRadar9DrawBlipsEf", Blips_hook, Blips_orig);
    HOOK("_ZN9CSprite2d4DrawERK5CRectRK5CRGBA", Rect_hook, Rect_orig);
    HOOK("_ZN4CHud9DrawRadarEv", Hud_hook, Hud_orig);
    HOOK("_ZN6CRadar16DrawRadarSectionEiii", Section_hook, Section_orig);
    HOOK("_ZN6CRadar15DrawAreaOnRadarERK5CRectRK5CRGBAb", Area_hook, Area_orig);
    HOOK("_ZN6CRadar13ClipRadarPolyEP9CVector2DPKS0_", Clip_hook, Clip_orig);
    // SetVertices не патчим, а подменяем ссылку на неё
    uintptr_t base = aml->GetLib("libGTASA.so");
    if (base) aml->HookPLT((void*)(base + 0x66E654), (void*)Verts_hook, (void**)&Verts_orig);
    if (base) aml->HookPLT((void*)(base + 0x67053C), (void*)Draw_hook, (void**)&Draw_orig);
    HOOK("_ZN6CRadar15DrawRadarSpriteEtffh", Sprite_hook, Sprite_orig);
    HOOK("_ZN6CRadar23DrawRotatingRadarSpriteEP9CSprite2dffff5CRGBA", Rot_hook, Rot_orig);
    HOOK("_ZN6CRadar24ShowRadarTraceWithHeightEffjhhhhh", Trace_hook, Trace_orig);
}
