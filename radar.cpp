// Radar3D 6.9: наклон миникарты и свой GPS. GTA SA 2.00, 32 бита
#include <mod/amlmod.h>
#include <mod/config.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

MYMODCFG(my.gtasa.radar3d, Radar3D, 6.9, Me)
NEEDGAME(com.rockstargames.gtasa)

#define BASE_TILT 0.30f   // наклон, когда стоим: 0 - нет
#define SPEED_TILT 0.05f  // добавка к наклону на большой скорости
#define SHADE 0.08f       // дымка вдали: 0 - выключить
#define RECT_FLAT 0.90f   // высота прямоугольного радара: меньше - сплюснутее
#define ICON_DEPTH 0.22f  // насколько дальние значки меньше, а ближние больше
#define SHADOW 0.07f      // сдвиг тени под радаром: 0 - без тени

#define LIFT 0.0f         // толщина значка (доля его высоты): 0 - плоский
#define ICON_SHADOW 0.08f // сдвиг тени значка (доля его высоты)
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
#define CELLS 6      // на сколько клеток по стороне дробить радар: больше - ровнее дороги

struct Vec2 { float x, y; };

// эту функцию только вызываем: игра встроила её код в отрисовку, хук на неё не действует
static void (*ToScreen)(Vec2*, const Vec2*);

static bool inHud = false;    // сейчас рисуется радар на экране (не карта в меню)
static bool inPoly = false;   // сейчас рисуется кусок карты
static bool inBlips = false;  // сейчас рисуются значки
static float spriteScale = 0; // не 0: рисуется картинка-значок такого размера
// Значки радара видны? В меню CLEO радар спрятан - тогда путь и расстояние тоже не рисуем.
static bool iconSeen = false, radarShown = false;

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

static void (*Poly)(float, float, float, float, float, float, float, float, const uint32_t*);
static float BORDER = 0.035f;  // Border в ini: толщина рамки (доля половины высоты)
static float WIDE = 1.4f;   // Width в ini: 1 - квадрат, больше - прямоугольник
// растягиваем вправо: левый край радара остаётся на месте
static float FLAT = RECT_FLAT;            // высота: круг и квадрат - 1
static int SHAPE = 2;                     // 0 - круг, 1 - квадрат, 2 - прямоугольник
static float rectWidth = 1.4f;            // Width из ini, нужен только прямоугольнику
static void SetShape(int v)
{
    SHAPE = v < 0 ? 0 : v > 2 ? 2 : v;
    WIDE = SHAPE == 2 ? rectWidth : 1.0f;
    FLAT = SHAPE == 2 ? RECT_FLAT : 1.0f;
}
// Игра сама обрезает карту круглой маской. Шаг угла этой маски: pi/2 - круг,
// 0 - маски нет, углы видны. Раньше это делал libRadarShape.so (GTA SA 2.00, 32 бита).
static uintptr_t maskStep = 0;
static void ApplyMask()
{
    if (!maskStep) return;
    float* p = (float*)maskStep;
    // другое число по этому адресу - другая версия игры, не трогаем
    if (!(*p == 0.0f || (*p > 1.56f && *p < 1.58f))) return;
    aml->Unprot(maskStep, sizeof(float));
    *p = SHAPE == 0 ? 1.5707964f : 0.0f;
}

static float WideX(const Frame& f, float x) { return f.cx + (WIDE - 1.0f) * f.rx + (x - f.cx) * WIDE; }

// игрок остаётся в центре, даль (верх) сужается, ближнее (низ) растягивается
static void Tilt(const Frame& f, float& x, float& y)
{
    float u = (x - f.cx) / f.rx, v = (y - f.cy) / f.ry;
    float d = 1.0f - TILT * v;
    if (d < 0.3f) d = 0.3f;
    x = WideX(f, f.cx + u * (1.0f + TILT) / d * f.rx);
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

#define ROUND_SIDES 40   // круг - это многоугольник с таким числом сторон
static int RoundClip(const Frame& f, Pt* p, int n)
{
    const float step = 6.2831853f / ROUND_SIDES, edge = __builtin_cosf(step * 0.5f);
    Pt tmp[64];
    for (int s = 0; s < ROUND_SIDES && n >= 3; s++) {
        float a = step * (s + 0.5f), nx = __builtin_cosf(a) / f.rx, ny = __builtin_sinf(a) / f.ry;
        int m = 0;
        for (int i = 0; i < n && m < 62; i++) {
            Pt q = p[i], r = p[(i + 1) % n];
            float dq = edge - (nx * (q.x - f.cx) + ny * (q.y - f.cy));
            float dr = edge - (nx * (r.x - f.cx) + ny * (r.y - f.cy));
            if (dq >= 0) tmp[m++] = q;
            if ((dq >= 0) != (dr >= 0)) {
                float k = dq / (dq - dr);
                tmp[m++] = { q.x + (r.x - q.x) * k, q.y + (r.y - q.y) * k, q.u + (r.u - q.u) * k, q.v + (r.v - q.v) * k };
            }
        }
        n = m;
        for (int i = 0; i < n; i++) p[i] = tmp[i];
    }
    return n;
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

            Pt t2[64];
            for (int k = 0; k < m; k++) { t2[k] = b[k]; Tilt(f, t2[k].x, t2[k].y); }
            if (SHAPE == 0) m = RoundClip(f, t2, m);
            if (m < 3) continue;
            float pos[128], uv[128];
            for (int k = 0; k < m; k++) {
                pos[k*2] = t2[k].x; pos[k*2+1] = t2[k].y;
                uv[k*2] = t2[k].u; uv[k*2+1] = t2[k].v;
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
    bool edge = u*u + v*v >= 0.97f * 0.97f;   // игра прижала значок к краю: он далеко
    if (edge && SHAPE != 0) {
        float au = u < 0 ? -u : u, av = v < 0 ? -v : v, m = au > av ? au : av;
        x = f.cx + u / m * f.rx; y = f.cy + v / m * f.ry;
    }
    Tilt(f, x, y);
    // за рамкой: возвращаем на край по лучу от игрока, направление не меняется
    float mid = WideX(f, f.cx);
    float ku = (x - mid) / (f.rx * WIDE), kv = (y - f.cy) / (f.ry * FLAT);
    if (ku < 0) ku = -ku;
    if (kv < 0) kv = -kv;
    float k = ku > kv ? ku : kv;
    if (SHAPE == 0) k = __builtin_sqrtf(ku*ku + kv*kv);
    if (k > 1 || (SHAPE == 0 && edge && k > 0.1f)) { x = mid + (x - mid) / k; y = f.cy + (y - f.cy) / k; }
    // у квадрата и прямоугольника значки на левой стороне (N, Z) не режутся краем экрана
    if (SHAPE != 0) {
        float left = f.cx - f.rx + 0.10f * f.rx;
        if (x < left) x = left;
    }
    return Depth(f, y);
}

static void (*Sprite_orig)(uint16_t, float, float, uint8_t);
static void Sprite_hook(uint16_t id, float x, float y, uint8_t a)
{
    if (inHud && a) iconSeen = true;
    if (inHud) spriteScale = TiltIcon(x, y);
    else if (MENU_3D && inBlips) spriteScale = 1;   // в меню без наклона: метки остаются на местах
    Sprite_orig(id, x, y, a);
    spriteScale = 0;
}

// CRGBA у игры передаётся указателем, хотя в имени функции он "по значению"
static void (*Rot_orig)(void*, float, float, float, float, const uint32_t*);
static void Rot_hook(void* s, float x, float y, float ang, float size, const uint32_t* col)
{
    if (inHud && col && (*col >> 24)) iconSeen = true;
    bool menu = MENU_3D && !inHud && inBlips;
    if (!inHud && !menu) { Rot_orig(s, x, y, ang, size, col); return; }

    if (inHud) size *= TiltIcon(x, y);
    uint32_t color = *col, shade = Shade(color);
    float d = 2 * size * ICON_SHADOW, h = 2 * size * LIFT;
    Rot_orig(s, x + d, y + d * 0.6f, ang, size, &shade);
    for (int i = 0; LIFT > 0 && i < LAYERS; i++) {
        uint32_t side = Side(color, i);
        Rot_orig(s, x, y - h * i / LAYERS, ang, size, &side);
    }
    Rot_orig(s, x, y - h, ang, size, &color);
}

// квадратные и треугольные метки (цели, люди, машины) игра рисует отдельной функцией
static void (*Trace_orig)(float, float, uint32_t, uint8_t, uint8_t, uint8_t, uint8_t, uint8_t);
static void Trace_hook(float x, float y, uint32_t size, uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint8_t kind)
{
    if (inHud && a) iconSeen = true;
    bool menu = MENU_3D && !inHud && inBlips;
    if (!inHud && !menu) { Trace_orig(x, y, size, r, g, b, a, kind); return; }

    if (inHud) size = (uint32_t)(size * TiltIcon(x, y) + 0.5f);
    float d = 2 * size * ICON_SHADOW, h = 2 * size * LIFT;
    Trace_orig(x + d, y + d * 0.6f, size, 0, 0, 0, a / 2, kind);
    for (int i = 0; LIFT > 0 && i < LAYERS; i++)
        Trace_orig(x, y - h * i / LAYERS, size, SideByte(r, i), SideByte(g, i), SideByte(b, i), a, kind);
    Trace_orig(x, y - h, size, r, g, b, a, kind);
}

struct Rect { float x1, y1, x2, y2; };

static float Abs(float a) { return a < 0 ? -a : a; }

// Авиагоризонт самолёта: свой для всех трёх форм. (ax, ay) - вправо вдоль горизонта, (bx, by) - вниз, к земле.
static bool IsHorizon(const Frame& f, float cx, float cy, float w, float h)
{
    return Abs(cx - f.cx) < 0.15f * f.rx && Abs(cy - f.cy) < 0.15f * f.ry
        && w > 1.6f * f.rx && w < 2.8f * f.rx && h > 1.6f * f.ry && h < 2.8f * f.ry;
}

// Зелёную землю игра рисует сама и всегда ровно. Ловим её, не даём нарисовать
// и запоминаем цвет и высоту (тангаж), чтобы нарисовать повёрнутой вместе с белой линией.
static float groundOff = 0;        // насколько край земли ниже центра радара
static uint32_t groundColor = 0;
static int groundAge = 100;        // сколько кадров назад видели землю
static bool TakeGround(float x1, float y1, float x2, float y2, uint32_t c)
{
    int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, a = c >> 24;
    if (!inHud || inBlips || !a || g < 60 || g < r + 30 || g < b + 30) return false;
    Frame f;
    if (!GetFrame(f)) return false;
    float l = x1 < x2 ? x1 : x2, rt = x1 < x2 ? x2 : x1, t = y1 < y2 ? y1 : y2, bt = y1 < y2 ? y2 : y1;
    float right = WideX(f, f.cx + f.rx), h = f.ry * FLAT;
    // только большая заливка внутри радара, доходящая до нижней части
    if (rt - l < 0.7f * f.rx || l > right || rt < f.cx - f.rx) return false;
    if (bt < f.cy + 0.6f * h || t > f.cy + 1.2f * h || t < f.cy - 1.2f * h) return false;
    groundOff = t - f.cy;
    groundColor = c;
    groundAge = 0;
    return true;
}

static void Horizon(const Frame& f, float ax, float ay, float bx, float by)
{
    float al = __builtin_sqrtf(ax*ax + ay*ay), bl = __builtin_sqrtf(bx*bx + by*by);
    if (!Poly || al < 1 || bl < 1) return;
    ax /= al; ay /= al; bx /= bl; by /= bl;

    float l = f.cx - f.rx, r = WideX(f, f.cx + f.rx), t = f.cy - f.ry * FLAT, b = f.cy + f.ry * FLAT;
    float mx = (l + r) / 2, my = f.cy;
    // контур рамки: 4 угла или многоугольник по кругу
    Pt box[ROUND_SIDES] = { {l,t,0,0}, {r,t,0,0}, {r,b,0,0}, {l,b,0,0} }, part[ROUND_SIDES + 2];
    int sides = 4;
    if (SHAPE == 0) {
        sides = ROUND_SIDES;
        for (int i = 0; i < sides; i++) {
            float a = 6.2831853f * i / sides;
            box[i] = { mx + f.rx * __builtin_cosf(a), my + f.ry * __builtin_sinf(a), 0, 0 };
        }
    }

    // линия и земля смещаются вверх-вниз вместе (тангаж) и крутятся вместе (крен)
    bool ground = groundAge <= 1;
    float off = ground ? groundOff : 0, lim = 0.7f * f.ry * FLAT;
    if (off > lim) off = lim;
    if (off < -lim) off = -lim;
    float ox = mx + bx * off, oy = my + by * off;

    // часть рамки ниже линии горизонта
    int n = 0;
    for (int i = 0; i < sides; i++) {
        Pt p = box[i], q = box[(i + 1) % sides];
        float dp = (p.x - ox) * bx + (p.y - oy) * by, dq = (q.x - ox) * bx + (q.y - oy) * by;
        if (dp >= 0) part[n++] = p;
        if ((dp >= 0) != (dq >= 0)) {
            float k = dp / (dp - dq);
            part[n++] = { p.x + (q.x - p.x) * k, p.y + (q.y - p.y) * k, 0, 0 };
        }
    }
    uint32_t fill = ground ? groundColor : 0x60000000u, white = 0xFFFFFFFFu;
    for (int i = 1; i + 1 < n; i++)
        Poly(part[0].x, part[0].y, part[i].x, part[i].y, part[0].x, part[0].y, part[i+1].x, part[i+1].y, &fill);

    // белая линия с "уголком" в центре, обрезанная по рамке
    float R = f.rx * WIDE * 1.5f, c = f.rx * 0.22f, th = f.ry * 0.025f;
    float line[5][2] = { {-R,0}, {-c,0}, {0,-c}, {c,0}, {R,0} };
    for (int i = 0; i < 4; i++) {
        float x0 = ox + ax*line[i][0] + bx*line[i][1],   y0 = oy + ay*line[i][0] + by*line[i][1];
        float x1 = ox + ax*line[i+1][0] + bx*line[i+1][1], y1 = oy + ay*line[i+1][0] + by*line[i+1][1];
        float dx = x1 - x0, dy = y1 - y0, k0 = 0, k1 = 1;
        float pp[4] = { -dx, dx, -dy, dy }, qq[4] = { x0 - l, r - x0, y0 - t, b - y0 };
        bool out = false;
        for (int e = 0; e < 4; e++) {
            if (pp[e] == 0) { if (qq[e] < 0) out = true; continue; }
            float k = qq[e] / pp[e];
            if (pp[e] < 0) { if (k > k0) k0 = k; } else if (k < k1) k1 = k;
        }
        if (SHAPE == 0) {                       // у круга режем по окружности
            float px = (x0 - mx) / f.rx, py = (y0 - my) / f.ry, ux = dx / f.rx, uy = dy / f.ry;
            float A = ux*ux + uy*uy, B = px*ux + py*uy, D = B*B - A * (px*px + py*py - 0.96f);
            if (A < 1e-9f || D <= 0) continue;
            float root = __builtin_sqrtf(D), c0 = (-B - root) / A, c1 = (-B + root) / A;
            out = false; k0 = c0 > 0 ? c0 : 0; k1 = c1 < 1 ? c1 : 1;
        }
        if (out || k0 >= k1) continue;
        float sx = x0 + dx*k0, sy = y0 + dy*k0, ex = x0 + dx*k1, ey = y0 + dy*k1;
        Poly(sx - bx*th, sy - by*th, ex - bx*th, ey - by*th, sx + bx*th, sy + by*th, ex + bx*th, ey + by*th, &white);
    }
}

// повёрнутая картинка по четырём углам: 1 - низ-лево, 2 - низ-право, 3 - верх-лево
static void (*Quad_orig)(void*, float, float, float, float, float, float, float, float, const uint32_t*);
static void Quad_hook(void* s, float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, const uint32_t* col)
{
    // ровный четырёхугольник зелёного цвета - это земля
    if (col && Abs(y1 - y2) < 1 && Abs(y3 - y4) < 1 && TakeGround(x1, y1, x4, y4, *col)) return;
    Frame f;
    if (inHud && !inBlips && GetFrame(f)) {
        float ax = x2 - x1, ay = y2 - y1, bx = x1 - x3, by = y1 - y3;   // вниз: от верхнего угла к нижнему
        if (IsHorizon(f, (x1+x2+x3+x4) / 4, (y1+y2+y3+y4) / 4,
                      __builtin_sqrtf(ax*ax + ay*ay), __builtin_sqrtf(bx*bx + by*by))) {
            Horizon(f, ax, ay, bx, by);
            return;
        }
    }
    Quad_orig(s, x1, y1, x2, y2, x3, y3, x4, y4, col);
}

// шкала высоты стоит справа от радара: отодвигаем её за широкую рамку
static void (*Bar_orig)(const Rect*, const uint32_t*);
static void Bar_hook(const Rect* in, const uint32_t* col)
{
    if (col && TakeGround(in->x1, in->y1, in->x2, in->y2, *col)) return;
    Frame f;
    if (inHud && !inBlips && WIDE > 1.0f && GetFrame(f)) {
        float u = ((in->x1 + in->x2) / 2 - f.cx) / f.rx, v = ((in->y1 + in->y2) / 2 - f.cy) / f.ry;
        if (u > 1.05f && u < 1.7f && Abs(v) < 1.2f && Abs(in->x2 - in->x1) < 0.4f * f.rx) {
            Rect r = *in;
            float shift = 2 * (WIDE - 1.0f) * f.rx;
            r.x1 += shift; r.x2 += shift;
            Bar_orig(&r, col);
            return;
        }
    }
    Bar_orig(in, col);
}

// землю игра может рисовать и многоугольником
static void Poly_hook(float x1, float y1, float x2, float y2, float x3, float y3, float x4, float y4, const uint32_t* col)
{
    if (col && Abs(y1 - y2) < 1 && Abs(y3 - y4) < 1 && TakeGround(x1, y1, x4, y4, *col)) return;
    Poly(x1, y1, x2, y2, x3, y3, x4, y4, col);   // после хука Poly - это оригинал
}

// картинки-значки и четыре четверти рамки радара
static void (*Rect_orig)(void*, const Rect*, const uint32_t*);
static void Rect_hook(void* s, const Rect* in, const uint32_t* col)
{
    Frame f;
    bool menuIcon = !inHud && spriteScale > 0;
    if (spriteScale == 0 && col && TakeGround(in->x1, in->y1, in->x2, in->y2, *col)) return;
    if (!menuIcon && (!inHud || !GetFrame(f))) { Rect_orig(s, in, col); return; }
    Rect r = *in;
    if (spriteScale == 0 && inHud && !inBlips
        && IsHorizon(f, (r.x1 + r.x2) / 2, (r.y1 + r.y2) / 2, Abs(r.x2 - r.x1), Abs(r.y2 - r.y1))) {
        Horizon(f, 1, 0, 0, 1);
        return;
    }
    if (spriteScale > 0) {
        float mx = (r.x1 + r.x2) / 2, my = (r.y1 + r.y2) / 2;
        r.x1 = mx + (r.x1 - mx) * spriteScale; r.x2 = mx + (r.x2 - mx) * spriteScale;
        r.y1 = my + (r.y1 - my) * spriteScale; r.y2 = my + (r.y2 - my) * spriteScale;
        float size = Abs(r.y2 - r.y1), d = size * ICON_SHADOW, h = size * LIFT;
        uint32_t shade = Shade(*col);
        Rect t = { r.x1 + d, r.y1 + d * 0.6f, r.x2 + d, r.y2 + d * 0.6f };
        Rect_orig(s, &t, &shade);
        for (int i = 0; LIFT > 0 && i < LAYERS; i++) {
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
            r.x1 = WideX(f, r.x1);
            r.x2 = WideX(f, r.x2);
            if (Poly) {
                // вместо картинки рамки рисуем две внешние стороны этой четверти
                float mid = WideX(f, f.cx), t = f.ry * BORDER;
                float ox = Abs(r.x1 - mid) > Abs(r.x2 - mid) ? r.x1 : r.x2;
                float oy = Abs(r.y1 - f.cy) > Abs(r.y2 - f.cy) ? r.y1 : r.y2;
                float ix = ox < mid ? ox + t : ox - t, iy = oy < f.cy ? oy + t : oy - t;
                uint32_t black = *col & 0xFF000000u;
                if (SHAPE == 0) {                // четверть кольца
                    float sx = ox < mid ? -1.0f : 1.0f, sy = oy < f.cy ? -1.0f : 1.0f;
                    float ax = f.rx, ay = f.ry, bx = f.rx - t, by = f.ry - t, c0 = 1, s0 = 0;
                    for (int i = 1; i <= ROUND_SIDES / 4; i++) {
                        float a = 6.2831853f * i / ROUND_SIDES, c1 = __builtin_cosf(a), s1 = __builtin_sinf(a);
                        Poly(mid + sx*ax*c0, f.cy + sy*ay*s0, mid + sx*ax*c1, f.cy + sy*ay*s1,
                             mid + sx*bx*c0, f.cy + sy*by*s0, mid + sx*bx*c1, f.cy + sy*by*s1, &black);
                        c0 = c1; s0 = s1;
                    }
                    return;
                }
                Poly(ox, oy, mid, oy, ox, iy, mid, iy, &black);      // верх или низ
                Poly(ox, oy, ix, oy, ox, f.cy, ix, f.cy, &black);    // бок
                return;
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

// ===================== СВОЙ GPS =====================
// Дороги читаем сами из gta3.img (nodes0..63.dat), поэтому длина пути не ограничена.
struct Node { float x, y, z; int first, count; bool water; };
static Node* nodes; static int* links;
static int nodeN, linkN;
static int gpsState;                 // 0 - не грузили, 1 - готово, -1 - дороги не найдены
static int* route; static int routeN, routeFrom;
static bool direct;                   // метка рядом, а дороги петляют: ведём прямо
static bool onLast;                   // уже едем по прямому куску от дороги к метке
static float fromX, fromY;              // откуда построен маршрут
static float tgtX, tgtY, meX, meY, meZ, lastRx = 100;
// видно ли из точки в точку (стены и объекты), функция самой игры
static bool (*Sight)(const float*, const float*, bool, bool, bool, bool, bool, bool, bool);
static bool hasTarget;
static uint8_t* traces;            // CRadar::ms_RadarTrace, по 0x28 байт
static int* currArea;              // номер помещения, 0 - улица
static void (*ToRadar)(Vec2*, const Vec2*);

static int  (*FOpen)(int, void**, const char*, int);
static int  (*FRead)(void*, void*, int);
static int  (*FSeek)(void*, int);
static int  (*FClose)(void*);
static void (*ClearBlip)(int);
static bool ReadAll(void* f, void* to, uint32_t n) { return FRead(f, to, (int)n) == 0; }

// Куски дорог, не соединённые с основной сетью (дворы, перрон аэропорта), выключаем:
// маршрут, начатый на таком куске, никуда не выезжал и обрывался у стрелки.
static int Root(int* up, int i)
{
    while (up[i] != i) { up[i] = up[up[i]]; i = up[i]; }
    return i;
}
static void DropIslands()
{
    int* up = (int*)malloc(nodeN * sizeof(int));
    int* size = (int*)calloc(nodeN, sizeof(int));
    if (up && size) {
        for (int i = 0; i < nodeN; i++) up[i] = i;
        for (int i = 0; i < nodeN; i++)
            for (int k = 0; k < nodes[i].count; k++) {
                int x = Root(up, i), y = Root(up, links[nodes[i].first + k]);
                if (x != y) up[x] = y;
            }
        int biggest = 0;
        for (int i = 0; i < nodeN; i++) {
            int r = Root(up, i);
            size[r]++;
            if (!nodes[r].water && size[r] > biggest) biggest = size[r];
        }
        int need = biggest < 1000 ? biggest : 1000;   // на суше - только большая сеть
        for (int i = 0; i < nodeN; i++)
            if (size[Root(up, i)] < (nodes[i].water ? 10 : need)) nodes[i].count = 0;
    }
    free(up); free(size);
}


// ===== свои дороги: проезды, которых нет в игре =====
// Файл configs/radar3d_roads.txt: строка "x y z начало" на каждую точку.
struct Rec { float x, y, z; int start; };
#define REC_MAX 3000
static Rec rec[REC_MAX];
static int recN = 0;
static bool recording = false;
static char recPath[512];

static void LoadRecorded()
{
    recN = 0;
    FILE* f = recPath[0] ? fopen(recPath, "r") : nullptr;
    if (!f) return;
    Rec r;
    while (recN < REC_MAX && fscanf(f, "%f %f %f %d", &r.x, &r.y, &r.z, &r.start) == 4) rec[recN++] = r;
    fclose(f);
}

// новая точка каждые 8 метров; после прыжка (телепорт, перерыв) начинаем новый кусок
static void Record(float x, float y, float z, bool fresh)
{
    if (recN >= REC_MAX) return;
    float d = 0;
    if (recN > 0) d = __builtin_sqrtf((x - rec[recN-1].x) * (x - rec[recN-1].x) + (y - rec[recN-1].y) * (y - rec[recN-1].y));
    if (!fresh && recN > 0 && d < 8.0f) return;
    Rec r = { x, y, z, (fresh || recN == 0 || d > 40.0f) ? 1 : 0 };
    rec[recN++] = r;
    FILE* f = recPath[0] ? fopen(recPath, "a") : nullptr;
    if (f) { fprintf(f, "%.1f %.1f %.1f %d\n", r.x, r.y, r.z, r.start); fclose(f); }
}

// добавляем записанные точки в граф дорог игры
static void AddRecorded()
{
    LoadRecorded();
    if (recN < 2) return;
    int total = nodeN + recN;
    int maxEdges = recN * 8;
    int* ea = (int*)malloc(maxEdges * sizeof(int));
    int* eb = (int*)malloc(maxEdges * sizeof(int));
    Node* nn = (Node*)calloc(total, sizeof(Node));
    int* nl = (int*)malloc((linkN + maxEdges * 2 + 1) * sizeof(int));
    int* nr = (int*)malloc(total * sizeof(int));
    int* fill = (int*)calloc(total, sizeof(int));
    if (ea && eb && nn && nl && nr && fill) {
        int e = 0;
        auto edge = [&](int a, int b) { if (e < maxEdges) { ea[e] = a; eb[e] = b; e++; } };
        for (int i = 0; i < recN; i++) {
            const Rec& r = rec[i];
            bool end = r.start || i + 1 >= recN || rec[i + 1].start;
            if (!r.start && i > 0) edge(nodeN + i, nodeN + i - 1);
            // соединяем с ближайшей дорогой игры: концы куска ищут дальше
            float reach = end ? 20.0f : 6.0f, bd = reach * reach;
            int best = -1;
            for (int k = 0; k < nodeN; k++) {
                const Node& n = nodes[k];
                if (n.water || !n.count || __builtin_fabsf(n.z - r.z) > 4.0f) continue;
                float dx = n.x - r.x, dy = n.y - r.y, d = dx*dx + dy*dy;
                if (d < bd) { bd = d; best = k; }
            }
            if (best >= 0) edge(nodeN + i, best);
            // и с другими записанными кусками там, где они пересекаются
            for (int k = 0; k < i - 2; k++) {
                float dx = rec[k].x - r.x, dy = rec[k].y - r.y;
                if (dx*dx + dy*dy < 81.0f && __builtin_fabsf(rec[k].z - r.z) < 3.0f) { edge(nodeN + i, nodeN + k); break; }
            }
        }
        for (int i = 0; i < nodeN; i++) { nn[i] = nodes[i]; }
        for (int i = 0; i < recN; i++) { nn[nodeN + i].x = rec[i].x; nn[nodeN + i].y = rec[i].y; nn[nodeN + i].z = rec[i].z; }
        for (int k = 0; k < e; k++) { nn[ea[k]].count++; nn[eb[k]].count++; }
        int used = 0;
        for (int i = 0; i < total; i++) {
            nn[i].first = used;
            if (i < nodeN) {
                for (int k = 0; k < nodes[i].count; k++) nl[used + k] = links[nodes[i].first + k];
                fill[i] = nodes[i].count;
            }
            used += nn[i].count;
        }
        for (int k = 0; k < e; k++) {
            int a = ea[k], b = eb[k];
            nl[nn[a].first + fill[a]++] = b;
            nl[nn[b].first + fill[b]++] = a;
        }
        free(nodes); free(links); free(route);
        nodes = nn; links = nl; route = nr; nodeN = total; linkN = used;
    } else { free(nn); free(nl); free(nr); }
    free(ea); free(eb); free(fill);
}

static bool LoadNodes()
{
    if (!FOpen || !FRead || !FSeek || !FClose) return false;
    void* f = nullptr;
    if (FOpen(0, &f, "TEXDB/GTA3.IMG", 0) != 0 || !f) return false;

    uint8_t* data[64] = {};
    char magic[4]; uint32_t entries = 0;
    if (!ReadAll(f, magic, 4) || memcmp(magic, "VER2", 4) || !ReadAll(f, &entries, 4) || entries > 100000) { FClose(f); return false; }
    struct Entry { uint32_t off; uint16_t size, size2; char name[24]; };
    Entry* dir = (Entry*)malloc(entries * sizeof(Entry));
    if (!dir || !ReadAll(f, dir, entries * sizeof(Entry))) { free(dir); FClose(f); return false; }
    for (uint32_t i = 0; i < entries; i++) {
        char name[25] = {}; memcpy(name, dir[i].name, 24);
        int area = -1; char tail[8] = {};
        if ((name[0] != 'n' && name[0] != 'N') || sscanf(name + 1, "%*4c%d.%3s", &area, tail) != 2) continue;
        if (area < 0 || area > 63 || data[area]) continue;
        uint32_t bytes = (dir[i].size ? dir[i].size : dir[i].size2) * 2048u;
        data[area] = (uint8_t*)malloc(bytes);
        if (data[area] && (bytes < 20 || FSeek(f, (int)(dir[i].off * 2048)) != 0 || !ReadAll(f, data[area], bytes))) { free(data[area]); data[area] = nullptr; }
        if (data[area]) {   // размеры из заголовка должны помещаться в файл
            const uint32_t* h = (const uint32_t*)data[area];
            uint64_t need = 20 + (uint64_t)h[0] * 28 + (uint64_t)h[3] * 14 + (uint64_t)h[4] * 4;
            if (h[1] > h[0] || need > bytes) { free(data[area]); data[area] = nullptr; }
        }
    }
    free(dir); FClose(f);

    // берём только узлы для транспорта (они идут первыми)
    int base[65] = {}, linkTotal = 0;
    for (int a = 0; a < 64; a++) {
        const uint32_t* h = (const uint32_t*)data[a];   // всего, машинных, пеших, navi, связей
        base[a + 1] = base[a] + (h ? (int)h[1] : 0);
        if (h) linkTotal += h[4];
    }
    nodeN = base[64];
    if (nodeN > 0) {
        nodes = (Node*)calloc(nodeN, sizeof(Node));
        links = (int*)malloc((linkTotal + 1) * sizeof(int));
        route = (int*)malloc(nodeN * sizeof(int));
    }
    bool ok = nodes && links && route;
    for (int a = 0; ok && a < 64; a++) {
        if (!data[a]) continue;
        const uint32_t* h = (const uint32_t*)data[a];
        const uint8_t* n = data[a] + 20;
        const uint8_t* l = n + h[0] * 28 + h[3] * 14;
        for (uint32_t i = 0; i < h[1]; i++, n += 28) {
            int16_t x, y, z; uint16_t first; uint32_t flags;
            memcpy(&x, n + 8, 2); memcpy(&y, n + 10, 2); memcpy(&z, n + 12, 2); memcpy(&first, n + 16, 2); memcpy(&flags, n + 24, 4);
            Node& nd = nodes[base[a] + i];
            nd.x = x / 8.0f; nd.y = y / 8.0f; nd.z = z / 8.0f; nd.water = (flags & 0x80) != 0; nd.first = linkN;
            for (uint32_t k = 0; k < (flags & 0xF) && first + k < h[4] && linkN < linkTotal; k++) {
                uint16_t la, ln;
                memcpy(&la, l + (first + k) * 4, 2); memcpy(&ln, l + (first + k) * 4 + 2, 2);
                if (la < 64 && ln < base[la + 1] - base[la]) links[linkN++] = base[la] + ln;
            }
            nd.count = linkN - nd.first;
        }
    }
    for (int a = 0; a < 64; a++) free(data[a]);
    if (ok) { AddRecorded(); DropIslands(); }
    return ok;
}

// нет ли стены между точками (игра знает стены только рядом с игроком)
static bool Clear(float ax, float ay, float az, float bx, float by, float bz)
{
    float from[3] = { ax, ay, az }, to[3] = { bx, by, bz };
    return !Sight || Sight(from, to, true, false, false, true, false, false, false);
}

static float Dist(float ax, float ay, float bx, float by) { return __builtin_sqrtf((ax-bx)*(ax-bx) + (ay-by)*(ay-by)); }

static int Nearest(float x, float y, bool water)
{
    int best = -1; float bd = 1e18f;
    for (int i = 0; i < nodeN; i++) {
        if (nodes[i].water != water || !nodes[i].count) continue;
        float dx = nodes[i].x - x, dy = nodes[i].y - y, d = dx*dx + dy*dy;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

// Откуда можно начать: ближайшие дороги с учётом высоты, до которых не мешает стена.
static int Starts(bool water, int* out)
{
    const int K = 16;
    int near[K]; float score[K]; int n = 0;
    for (int i = 0; i < nodeN; i++) {
        if (nodes[i].water != water || !nodes[i].count) continue;
        float dx = nodes[i].x - meX, dy = nodes[i].y - meY, dz = (nodes[i].z - meZ) * 4;   // этаж выше - это далеко
        float d = dx*dx + dy*dy + dz*dz;
        if (n == K && d >= score[K-1]) continue;
        int j = n < K ? n++ : K - 1;
        while (j > 0 && score[j-1] > d) { score[j] = score[j-1]; near[j] = near[j-1]; j--; }
        score[j] = d; near[j] = i;
    }
    int m = 0;
    for (int i = 0; i < n; i++) {
        const Node& nd = nodes[near[i]];
        float from[3] = { meX, meY, meZ + 0.5f }, to[3] = { nd.x, nd.y, nd.z + 1.0f };
        if (!Sight || Sight(from, to, true, false, false, true, false, false, false)) out[m++] = near[i];
    }
    if (!m && n) out[m++] = near[0];       // ничего не видно (тоннель, дом) - берём ближайшую
    return m;
}

// Мелкие изломы (смена полосы, развязки): точки, что лежат почти на прямой, выкидываем
static void Straighten()
{
    const float maxOff = 3.0f;    // насколько (м) дорога может отходить от прямой
    if (routeN < 3) return;
    int out = 0, i = 0;
    while (i < routeN - 1) {
        route[out++] = route[i];
        const Node& s = nodes[route[i]];
        int next = i + 1;
        for (int j = i + 2; j < routeN && j <= i + 16; j++) {
            const Node& e = nodes[route[j]];
            float dx = e.x - s.x, dy = e.y - s.y, len = dx*dx + dy*dy;
            if (len < 1.0f || len > 200.0f * 200.0f) break;
            bool flat = true;
            for (int k = i + 1; flat && k < j; k++) {
                const Node& p = nodes[route[k]];
                float t = ((p.x - s.x) * dx + (p.y - s.y) * dy) / len;
                if (t < 0 || t > 1 || Dist(p.x, p.y, s.x + dx * t, s.y + dy * t) > maxOff ||
                    __builtin_fabsf(p.z - (s.z + (e.z - s.z) * t)) > 3.0f) flat = false;
            }
            if (!flat) break;
            next = j;
        }
        i = next;
    }
    route[out++] = route[routeN - 1];
    routeN = out;
}

// Убираем "петлю назад" в начале: если до первой точки надо ехать в одну сторону,
// а потом сразу разворачиваться, эту точку пропускаем.
static void TrimStart()
{
    int skip = 0;
    while (skip + 1 < routeN) {   // последнюю точку не выбрасываем
        const Node& a = nodes[route[skip]];
        const Node& b = nodes[route[skip + 1]];
        float nx = b.x, ny = b.y;
        float ux = a.x - meX, uy = a.y - meY, vx = nx - a.x, vy = ny - a.y;
        float len = __builtin_sqrtf((ux*ux + uy*uy) * (vx*vx + vy*vy));
        if (len < 1.0f || (ux*vx + uy*vy) / len > -0.5f || Dist(meX, meY, nx, ny) > 150.0f ||
            __builtin_fabsf(a.z - meZ) > 6.0f) break;
        if (!Clear(meX, meY, meZ + 0.5f, b.x, b.y, b.z + 1.0f)) break;   // напрямую мешает стена
        skip++;
    }
    for (int i = skip; skip && i < routeN; i++) route[i - skip] = route[i];
    routeN -= skip;
}

// Срез: если дальнюю точку маршрута видно напрямую и так заметно короче,
// ведём сразу к ней, а точки до неё пропускаем.
static void Shortcut()
{
    const float reach = 150.0f;   // дальше стены проверяются ненадёжно
    float len = 0, x = meX, y = meY;
    int to = 0;
    for (int i = 0; i < routeN; i++) {
        const Node& n = nodes[route[i]];
        len += Dist(x, y, n.x, n.y); x = n.x; y = n.y;
        float d = Dist(meX, meY, n.x, n.y);
        if (d < reach && len > d * 1.25f && len - d > 20.0f && __builtin_fabsf(n.z - meZ) < 4.0f &&
            Clear(meX, meY, meZ + 0.5f, n.x, n.y, n.z + 1.0f)) to = i;
    }
    for (int i = to; to && i < routeN; i++) route[i - to] = route[i];
    routeN -= to;
}

// A*: кратчайший путь по всей карте
static void FindRoute()
{
    routeN = routeFrom = 0; onLast = direct = false;
    fromX = meX; fromY = meY;
    int road = Nearest(meX, meY, false), sea = Nearest(meX, meY, true);
    if (road < 0) return;
    bool water = sea >= 0 && Dist(meX, meY, nodes[sea].x, nodes[sea].y) < 40.0f &&
                 Dist(meX, meY, nodes[sea].x, nodes[sea].y) < Dist(meX, meY, nodes[road].x, nodes[road].y);
    int goal = Nearest(tgtX, tgtY, water);
    int starts[16], startN = Starts(water, starts);
    if (goal < 0 || !startN) return;

    struct Item { float key; int node; };
    float* cost = (float*)malloc(nodeN * sizeof(float));
    int* prev = (int*)malloc(nodeN * sizeof(int));
    Item* heap = (Item*)malloc((linkN + 32) * sizeof(Item));
    if (cost && prev && heap) {
        for (int i = 0; i < nodeN; i++) { cost[i] = 1e18f; prev[i] = -1; }
        int size = 0;
        auto push = [&](float key, int node) {
            int j = size++;
            while (j > 0 && heap[(j-1)/2].key > key) { heap[j] = heap[(j-1)/2]; j = (j-1)/2; }
            heap[j] = { key, node };
        };
        for (int i = 0; i < startN; i++) {      // до дороги по бездорожью "дороже", чем по ней
            int v = starts[i];
            cost[v] = 2.5f * Dist(meX, meY, nodes[v].x, nodes[v].y) + 6.0f * __builtin_fabsf(nodes[v].z - meZ);
            // едем - дорогу позади считаем дороже, чтобы не звало резко назад
            float* vel = Speed ? Speed(-1) : nullptr;
            if (vel) {
                float sp = __builtin_sqrtf(vel[0]*vel[0] + vel[1]*vel[1]);
                float dx = nodes[v].x - meX, dy = nodes[v].y - meY, dl = __builtin_sqrtf(dx*dx + dy*dy);
                if (sp > 0.08f && dl > 1.0f) cost[v] += 60.0f * (1.0f - (dx * vel[0] + dy * vel[1]) / (dl * sp));
            }
            push(cost[v] + Dist(nodes[v].x, nodes[v].y, tgtX, tgtY), v);
        }
        // Годится любая точка дороги почти так же близко к метке, как самая близкая:
        // берём ту, до которой короче ехать, и не делаем крюк ради пары метров.
        float nearest = Dist(nodes[goal].x, nodes[goal].y, tgtX, tgtY);
        float limit = nearest * 1.25f > nearest + 15.0f ? nearest * 1.25f : nearest + 15.0f;
        int end = -1, closest = -1; float closestD = 1e18f;
        while (size > 0) {
            Item top = heap[0], last = heap[--size];
            int i = 0;
            while (2*i + 1 < size) {
                int c = 2*i + 1;
                if (c + 1 < size && heap[c+1].key < heap[c].key) c++;
                if (last.key <= heap[c].key) break;
                heap[i] = heap[c]; i = c;
            }
            heap[i] = last;
            int u = top.node;
            float left = Dist(nodes[u].x, nodes[u].y, tgtX, tgtY);
            if (left < closestD) { closestD = left; closest = u; }
            if (left <= limit) { end = u; break; }
            if (top.key > cost[u] + left + 0.5f) continue;
            for (int k = 0; k < nodes[u].count; k++) {
                int v = links[nodes[u].first + k];
                float c = cost[u] + Dist(nodes[u].x, nodes[u].y, nodes[v].x, nodes[v].y);
                if (c >= cost[v] || size >= linkN + 31) continue;
                cost[v] = c; prev[v] = u;
                push(c + Dist(nodes[v].x, nodes[v].y, tgtX, tgtY), v);
            }
        }
        goal = end >= 0 ? end : closest;   // дороги не соединены - как можно ближе
        if (goal >= 0) {
            for (int u = goal; u >= 0 && routeN < nodeN; u = prev[u]) route[routeN++] = u;
            for (int i = 0; i < routeN / 2; i++) { int t = route[i]; route[i] = route[routeN-1-i]; route[routeN-1-i] = t; }
            Straighten();
            TrimStart();
            Shortcut();
            // Напрямик к самой метке: если она недалеко, стен нет, а по дороге заметно дальше.
            float straight = Dist(meX, meY, tgtX, tgtY), len = 0, x = meX, y = meY;
            for (int i = 0; i < routeN; i++) { len += Dist(x, y, nodes[route[i]].x, nodes[route[i]].y); x = nodes[route[i]].x; y = nodes[route[i]].y; }
            len += Dist(x, y, tgtX, tgtY);
            // Крюк в 3 раза длиннее прямой - нелепо: тогда напрямик и на расстоянии до 400 м.
            if (((straight < 60.0f && len > straight * 1.25f) || (straight < 150.0f && len > straight * 3.0f)) && __builtin_fabsf(nodes[goal >= 0 ? goal : road].z - meZ) < 4.0f) {
                if (Clear(meX, meY, meZ + 0.7f, tgtX, tgtY, meZ + 0.7f)) { direct = true; routeN = 0; }
            }
        }
    }
    free(cost); free(prev); free(heap);
}

// расстояние от игрока до отрезка маршрута i..i+1; t - какая часть отрезка пройдена
static float ToPart(int i, float& t)
{
    const Node& a = nodes[route[i]];
    const Node& b = nodes[route[i + 1 < routeN ? i + 1 : i]];
    float dx = b.x - a.x, dy = b.y - a.y, len = dx*dx + dy*dy;
    t = len > 0 ? ((meX - a.x) * dx + (meY - a.y) * dy) / len : 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return Dist(meX, meY, a.x + dx * t, a.y + dy * t);
}

// первая точка маршрута впереди игрока
static int Ahead()
{
    if (direct || onLast || routeFrom >= routeN) return routeN;   // дорога уже позади
    // пропускаем всё, что уже проехали или оставили за спиной
    float* v = (Speed && Ped && Ped(-1)) ? Speed(-1) : nullptr;
    bool moving = v && v[0]*v[0] + v[1]*v[1] > 0.08f * 0.08f;
    int i = routeFrom;
    for (int k = 0; k < 6 && i < routeN; k++, i++) {
        const Node& n = nodes[route[i]];
        if (__builtin_fabsf(n.z - meZ) > 8.0f) break;
        float d = Dist(meX, meY, n.x, n.y);
        float nx = i + 1 < routeN ? nodes[route[i + 1]].x : tgtX;
        float ny = i + 1 < routeN ? nodes[route[i + 1]].y : tgtY;
        float t = 0, side = 1e9f;
        if (i + 1 < routeN) side = ToPart(i, t);
        else {          // у последней точки дороги следующий кусок - прямая до метки
            float dx = tgtX - n.x, dy = tgtY - n.y, len = dx*dx + dy*dy;
            t = len > 0 ? ((meX - n.x) * dx + (meY - n.y) * dy) / len : 0;
            if (t > 1) t = 1;
            if (t > 0) side = Dist(meX, meY, n.x + dx * t, n.y + dy * t);
        }
        // проехали точку по ходу дороги, которая к ней ведёт (широкая дорога, дальняя полоса)
        float px = i > 0 ? nodes[route[i - 1]].x : fromX, py = i > 0 ? nodes[route[i - 1]].y : fromY;
        bool beyond = d < 30.0f && (meX - n.x) * (n.x - px) + (meY - n.y) * (n.y - py) > 0;
        bool passed = d < 7.0f || (t > 0 && side < 30.0f) || beyond ||
                      (moving && d < 35.0f && (n.x - meX) * v[0] + (n.y - meY) * v[1] < 0 &&
                                               (nx - meX) * v[0] + (ny - meY) * v[1] > 0);
        if (!passed) break;
    }
    return i;
}

// высота земли в точке (функция игры)
static float (*GroundZ)(float, float);

static void UpdateGps(bool canArrive)
{
    hasTarget = false;
    uint8_t* ped = (Ped && traces) ? (uint8_t*)Ped(-1) : nullptr;
    if (!ped) return;
    static bool wasRecording = false;
    if (canArrive && recording) {
        float* m0 = *(float**)(ped + 0x14);
        float* p0 = m0 ? m0 + 12 : (float*)(ped + 4);
        // в полёте и прыжке не пишем, иначе GPS считает это дорогой
        if ((!currArea || *currArea == 0) && p0[2] < 950.0f && (!GroundZ || p0[2] - GroundZ(p0[0], p0[1]) < 3.0f)) {
            Record(p0[0], p0[1], p0[2], !wasRecording);
            wasRecording = true;
        } else wasRecording = false;
    } else if (canArrive) wasRecording = false;
    // метка игрока на карте: значок 41, слот занят.
    // Метка должна быть одна: когда появляется новая, все старые удаляем.
    static int known[175];
    int fresh = -1, freshN = 0, count = 0, last = -1;
    for (int i = 0; i < 175; i++) {
        uint8_t* t = traces + i * 0x28;
        int id = 0;
        if (t[0x24] == 41 && (t[0x25] & 2)) { uint16_t c; memcpy(&c, t + 0x14, 2); id = (c << 16) | i; count++; last = i; }
        if (id && id != known[i]) { fresh = i; freshN++; }
        known[i] = id;
    }
    int keep = fresh >= 0 ? fresh : last;
    // после загрузки сейва все метки "новые" сразу - тогда не гадаем и не удаляем
    if (count > 1 && freshN == 1 && ClearBlip)
        for (int i = 0; i < 175; i++)
            if (i != keep && known[i]) { ClearBlip(known[i]); known[i] = 0; }
    if (keep >= 0) { memcpy(&tgtX, traces + keep * 0x28 + 8, 4); memcpy(&tgtY, traces + keep * 0x28 + 12, 4); hasTarget = true; }
    if (!hasTarget) { routeN = 0; return; }
    if (!gpsState) gpsState = LoadNodes() ? 1 : -1;
    float* m = *(float**)(ped + 0x14);
    float* pos = m ? m + 12 : (float*)(ped + 4);
    meX = pos[0]; meY = pos[1]; meZ = pos[2];
    // все помещения игры лежат высоко в небе (z около 1000)
    if ((currArea && *currArea != 0) || meZ > 950.0f) { hasTarget = false; routeN = 0; return; }
    // ближе 20 метров - приехали: убираем метку и маршрут (не во время меню)
    if (canArrive && ClearBlip && Dist(meX, meY, tgtX, tgtY) < 20.0f) {
        ClearBlip(known[keep]); known[keep] = 0;
        hasTarget = false; routeN = 0; return;
    }
    if (gpsState != 1) return;

    static float oldX, oldY; static int wait;
    bool changed = oldX != tgtX || oldY != tgtY;
    // в меню игра на паузе: без новой метки маршрут не трогаем, чтобы линия не прыгала
    if (!canArrive && !changed && (routeN > 0 || direct)) return;
    // где мы на маршруте: ближайший отрезок (на трассе точки стоят далеко друг от друга)
    float best = 1e9f; int at = routeFrom;
    for (int i = routeFrom; i < routeN && i < routeFrom + 12; i++) {
        float t, d = ToPart(i, t);
        if (d < best) { best = d; at = i; }
    }
    routeFrom = at;
    onLast = false;
    if (routeN > 0 && routeFrom == 0) {      // ещё едем к первой точке (например срезаем)
        const Node& n = nodes[route[0]];
        float dx = n.x - fromX, dy = n.y - fromY, len = dx*dx + dy*dy;
        float t = len > 0 ? ((meX - fromX) * dx + (meY - fromY) * dy) / len : 0;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        float d = Dist(meX, meY, fromX + dx * t, fromY + dy * t);
        if (d < best) best = d;
    }
    // прямой кусок от конца дороги до метки - тоже часть маршрута, на нём не пересчитываем
    if (routeN > 0) {
        const Node& e = nodes[route[routeN - 1]];
        float dx = tgtX - e.x, dy = tgtY - e.y, len = dx*dx + dy*dy;
        float t = len > 0 ? ((meX - e.x) * dx + (meY - e.y) * dy) / len : 0;
        if (t > 0) {
            if (t > 1) t = 1;
            float d = Dist(meX, meY, e.x + dx * t, e.y + dy * t);
            if (d < best) { best = d; if (d < 12) { routeFrom = routeN - 1; onLast = true; } }
        }
    }
    if (wait > 0) { wait--; if (!changed) return; }
    // Метка недалеко: два раза в секунду смотрим, не открылся ли прямой путь (ворота, угол дома)
    float far = Dist(meX, meY, tgtX, tgtY);
    bool near = far < 150.0f;
    bool open = near && Clear(meX, meY, meZ + 0.7f, tgtX, tgtY, meZ + 0.7f);
    static int blocked;
    static bool wasOpen;
    bool redo;
    if (direct) {                       // столб на миг не должен разворачивать линию: ждём 3 проверки
        blocked = open ? 0 : blocked + 1;
        redo = !near || blocked >= 3;
    } else {   // открывшийся путь пересчитываем один раз, а не каждые полсекунды
        blocked = 0;
        redo = routeN == 0 || best > 28.0f || (open && !wasOpen && far < 60.0f);
    }
    wasOpen = open;
    wait = 30;
    if (changed || redo) { oldX = tgtX; oldY = tgtY; blocked = 0; FindRoute(); }
}

static void Line(float ax, float ay, float bx, float by, float w, uint32_t color)
{
    float dx = bx - ax, dy = by - ay, len = __builtin_sqrtf(dx*dx + dy*dy);
    if (len < 0.01f) return;
    dx *= w / len; dy *= w / len;
    dx *= 0.5f; dy *= 0.5f;                   // w - полная ширина линии
    Poly(ax - dy, ay + dx, ax + dy, ay - dx, bx - dy, by + dx, bx + dy, by - dx, &color);
}

// круглый стык (восьмиугольник), чтобы на поворотах не было зубцов и щелей
static void Dot(float x, float y, float w, uint32_t color)
{
    const float r = w * 0.5f, a = r * 0.383f, b = r * 0.924f;
    Poly(x - a, y - b, x + a, y - b, x - b, y - a, x + b, y - a, &color);
    Poly(x - b, y - a, x + b, y - a, x - b, y + a, x + b, y + a, &color);
    Poly(x - b, y + a, x + b, y + a, x - a, y + b, x + a, y + b, &color);
}

// На большой карте линию кладём квадратиками в координатах мира через функцию игры,
// которой она рисует районы банд: сдвиг и масштаб карты игра учитывает сама.
static void MapSegment(float x0, float y0, float x1, float y1)
{
    if (!Area_orig) return;
    const float half = 9.0f, step = 3.5f;     // в метрах мира
    float dx = x1 - x0, dy = y1 - y0;
    int n = (int)(__builtin_sqrtf(dx*dx + dy*dy) / step) + 1;
    if (n > 1500) n = 1500;
    uint32_t color = 0xFF1E1EDCu;
    for (int i = 0; i <= n; i++) {
        float x = x0 + dx * i / n, y = y0 + dy * i / n;
        float rect[4] = { x - half, y - half, x + half, y + half };
        Area_orig(rect, &color, true);
    }
}

// отрезок в мировых координатах; на радаре режется точно по рамке
static void Segment(float x0, float y0, float x1, float y1)
{
    if (!inHud) { MapSegment(x0, y0, x1, y1); return; }   // большая карта
    Vec2 wa = {x0, y0}, wb = {x1, y1}, a, b;
    ToRadar(&a, &wa); ToRadar(&b, &wb);
    {
        const float m = 0.025f;   // отступ на толщину линии, чтобы она не вылезала за рамку
        const float planes[4][3] = { { -(1 + TILT), TILT, 1 - m * (1 + TILT) }, { 1 + TILT, TILT, 1 - m * (1 + TILT) },
                                     { 0, 1, 1 / (1 + 2 * TILT) - m }, { 0, -1, 1 - m } };
        float t0 = 0, t1 = 1;
        for (int i = 0; i < 4; i++) {
            float p = planes[i][0]*a.x + planes[i][1]*a.y + planes[i][2];
            float q = planes[i][0]*b.x + planes[i][1]*b.y + planes[i][2];
            if (p < 0 && q < 0) return;
            if (p < 0) { float k = p / (p - q); if (k > t0) t0 = k; }
            if (q < 0) { float k = p / (p - q); if (k < t1) t1 = k; }
        }
        if (t0 >= t1) return;
        Vec2 s = a, e = b;
        a = { s.x + (e.x - s.x) * t0, s.y + (e.y - s.y) * t0 };
        b = { s.x + (e.x - s.x) * t1, s.y + (e.y - s.y) * t1 };
    }
    Vec2 p, q;
    ToScreen(&p, &a); ToScreen(&q, &b);
    Frame f;
    if (!GetFrame(f)) return;
    lastRx = f.rx; Tilt(f, p.x, p.y); Tilt(f, q.x, q.y);
    if (SHAPE == 0) {                         // режем отрезок по кругу
        float px = (p.x - f.cx) / f.rx, py = (p.y - f.cy) / f.ry;
        float dx = (q.x - p.x) / f.rx, dy = (q.y - p.y) / f.ry;
        const float R = 0.95f;
        float A = dx*dx + dy*dy, B = px*dx + py*dy, C = px*px + py*py - R*R, D = B*B - A*C;
        if (A < 1e-9f || D <= 0) { if (C > 0) return; }
        else {
            float root = __builtin_sqrtf(D), t0 = (-B - root) / A, t1 = (-B + root) / A;
            if (t0 < 0) t0 = 0;
            if (t1 > 1) t1 = 1;
            if (t0 >= t1) return;
            Vec2 s0 = p, e = q;
            p = { s0.x + (e.x - s0.x) * t0, s0.y + (e.y - s0.y) * t0 };
            q = { s0.x + (e.x - s0.x) * t1, s0.y + (e.y - s0.y) * t1 };
        }
    }
    float w = lastRx * 0.045f;
    Line(p.x, p.y, q.x, q.y, w, 0xFF1E1EDCu);
    Dot(q.x, q.y, w, 0xFF1E1EDCu);
}

// Поворот в точке b рисуем дугой. (x, y) - где кончилась нарисованная линия.
static void Corner(float& x, float& y, float bx, float by, float cx, float cy)
{
    float in = Dist(x, y, bx, by), out = Dist(bx, by, cx, cy);
    float r = 6.0f;                           // радиус скругления, м
    if (r > in) r = in;
    if (r > out * 0.5f) r = out * 0.5f;
    float cross = (bx - x) * (cy - by) - (by - y) * (cx - bx);
    float ahead = (bx - x) * (cx - bx) + (by - y) * (cy - by);
    bool straight = ahead > 0 && __builtin_fabsf(cross) < 0.15f * in * out;
    if (r < 0.5f || straight) { Segment(x, y, bx, by); x = bx; y = by; return; }
    float px = bx + (x - bx) * r / in, py = by + (y - by) * r / in;
    float qx = bx + (cx - bx) * r / out, qy = by + (cy - by) * r / out;
    Segment(x, y, px, py);
    x = px; y = py;
    for (int k = 1; k <= 4; k++) {
        float t = k / 4.0f, u = 1 - t;
        float nx = u*u*px + 2*u*t*bx + t*t*qx, ny = u*u*py + 2*u*t*by + t*t*qy;
        Segment(x, y, nx, ny);
        x = nx; y = ny;
    }
}

static void DrawRoute()
{
    if (!hasTarget || gpsState != 1) return;
    // от игрока к дороге, по дорогам, потом от дороги к самой метке
    float x = meX, y = meY;
    for (int i = Ahead(); i < routeN; i++) {
        const Node& n = nodes[route[i]];
        float cx = i + 1 < routeN ? nodes[route[i + 1]].x : tgtX;
        float cy = i + 1 < routeN ? nodes[route[i + 1]].y : tgtY;
        Corner(x, y, n.x, n.y, cx, cy);
    }
    // последний кусок до метки: только короткий и без стены, иначе линия кончается на дороге
    float tail = Dist(x, y, tgtX, tgtY);
    // с крыши луч на высоте игрока всегда "чистый", поэтому сверяем высоту с дорогой
    bool level = routeN > 0 && __builtin_fabsf(nodes[route[routeN - 1]].z - meZ) < 4.0f;
    if (direct || ((tail < 40.0f || (level && tail < 250.0f && Dist(meX, meY, tgtX, tgtY) < 400.0f)) &&
                   Clear(x, y, meZ + 0.7f, tgtX, tgtY, meZ + 0.7f)))
        Segment(x, y, tgtX, tgtY);
    else if (tail > 1.0f) {
        // дороги до метки нет или мешает стена: доводим пунктиром
        float dash = inHud ? 8.0f : 30.0f, step = dash * 2.0f;
        int n = (int)(tail / step) + 1;
        if (n > 150) n = 150;
        float part = tail / n;
        for (int i = 0; i < n; i++) {
            float a = i * part / tail, b = (i * part + part * 0.55f) / tail;
            Segment(x + (tgtX - x) * a, y + (tgtY - y) * a, x + (tgtX - x) * b, y + (tgtY - y) * b);
        }
    }
}

// шрифт самой игры
static void  (*FontScale)(float);
static void  (*FontStyle)(uint8_t);
static void  (*FontColor)(const uint32_t*);
static void  (*FontDrop)(const uint32_t*);
static void  (*FontEdge)(int8_t);
static void  (*FontAlign)(uint8_t);
static void  (*FontProp)(uint8_t);
static void  (*FontBack)(uint8_t, uint8_t);
static void  (*FontCentre)(float);
static void  (*FontPrint)(float, float, uint16_t*);
static float (*FontHeight)(bool);
static void  (*FontRender)();
static int fontChoice = 2;   // TextFont в ini: 1 - как часы и деньги, 2 - как субтитры (как на карте), 3 - как меню

static void Text(const char* s, float cx, float y, float height)
{
    if (!FontScale || !FontStyle || !FontColor || !FontPrint) return;
    uint16_t w[48]; int n = 0;
    while (s[n] && n < 47) { w[n] = (uint8_t)s[n]; n++; }
    w[n] = 0;
    uint32_t white = 0xFFFFFFFFu, black = 0xFF000000u;
    FontStyle(fontChoice == 2 ? 1 : fontChoice == 3 ? 2 : 3);
    if (FontBack) FontBack(0, 0);
    if (FontProp) FontProp(1);
    if (FontAlign) FontAlign(0);              // по центру
    if (FontCentre) FontCentre(10000.0f);     // без переноса строки
    FontScale(1.0f);
    float one = FontHeight ? FontHeight(false) : 0;   // высота букв при масштабе 1
    float scale = one > 1 ? height / one : 0.6f;
    if (scale < 0.1f) scale = 0.1f;           // защита от гигантского или невидимого текста
    if (scale > 4.0f) scale = 4.0f;
    FontScale(scale);
    if (FontDrop) FontDrop(&black);
    if (FontEdge) FontEdge(1);                // тонкая чёрная обводка
    FontColor(&white);
    FontPrint(cx, y, w);
    if (FontRender) FontRender();
}

static bool showDist = true;   // расстояние под радаром (пункт меню Show Distance)

static void DrawDistance()
{
    Frame f;
    inHud = true;
    bool frame = GetFrame(f);
    inHud = false;
    if (!showDist || !frame || !hasTarget) return;
    char s[48] = "";
    if (hasTarget) {
        float d = 0, x = meX, y = meY;
        for (int i = Ahead(); i < routeN; i++) { d += Dist(x, y, nodes[route[i]].x, nodes[route[i]].y); x = nodes[route[i]].x; y = nodes[route[i]].y; }
        d += Dist(x, y, tgtX, tgtY);
        if (gpsState != 1) strcpy(s, "E1");                       // дороги не прочитались
        else if (d >= 1000) snprintf(s, sizeof(s), "%.2f km", d / 1000);
        else snprintf(s, sizeof(s), "%d m", (int)d);
    }
    Text(s, WideX(f, f.cx), f.cy + f.ry * FLAT + f.ry * 0.12f, f.ry * 0.28f * 0.975f);
}

static void (*Blips_orig)(float);
static void Blips_hook(float a)
{
    if (Poly && ToRadar) {
        if (!inHud) UpdateGps(false);  // метку ставят в меню - строим сразу
        if (!inHud || radarShown) DrawRoute();   // линия под значками
    }
    inBlips = true; Blips_orig(a); inBlips = false;
}

static void (*Hud_orig)();
static void Hud_hook()
{
    UpdateTilt();
    if (groundAge < 100) groundAge++;
    if (Poly && ToRadar) UpdateGps(true);

    iconSeen = false;
    inHud = true; Hud_orig(); inHud = false;
    radarShown = iconSeen;   // ни одного видимого значка - радара на экране нет
    if (radarShown && Poly && ToRadar) DrawDistance();
}

// ===== переключатель в меню "Mods Settings" (мод SAUtils) =====
// Только начало интерфейса из isautils.h: порядок функций менять нельзя.
class ISAUtils
{
public:
    virtual uintptr_t IsFLALoaded() = 0;
    virtual int AddSettingsItem(unsigned char type, const char* name, int init, int min, int max, void (*fn)(int, int, void*), bool slider, void* names) = 0;
    virtual int ValueOfSettingsItem(int id) = 0;
    virtual int AddClickableItem(unsigned char type, const char* name, int init, int min, int max, const char** names, void (*fn)(int, int, void*)) = 0;
};
static bool active = false;
static const char* shapeNames[] = { "Circle", "Square", "Rectangle" };
static void ShapeChanged(int, int v, void*)
{
    SetShape(v);
    ApplyMask();
    cfg->Bind("Shape", 2)->SetInt(SHAPE);
    cfg->Save();
}
static const char* recNames[] = { "Off", "On" };
// выключили запись - перечитываем дороги вместе с новыми
static void RecordChanged(int, int v, void*)
{
    bool on = v != 0;
    if (on == recording) return;
    if (on) LoadRecorded();
    recording = on;
    cfg->Bind("Record", 1)->SetInt(on ? 1 : 0);
    cfg->Save();
    if (!on && gpsState == 1) {
        free(nodes); free(links); free(route);
        nodes = nullptr; links = nullptr; route = nullptr;
        nodeN = linkN = routeN = routeFrom = 0;
        direct = onLast = false;
        gpsState = 0;
    }
}
static void DistChanged(int, int v, void*)
{
    showDist = v != 0;
    cfg->Bind("ShowDist", 1)->SetInt(showDist ? 1 : 0);
    cfg->Save();
}
extern "C" void OnAllModsLoaded()
{
    ISAUtils* utils = (ISAUtils*)GetInterface("SAUtils");
    if (active && utils) utils->AddClickableItem(5 /* Mods Settings */, "Radar Shape", SHAPE, 0, 2, shapeNames, ShapeChanged);
    if (active && utils && ToRadar) {
        snprintf(recPath, sizeof(recPath), "%s/radar3d_roads.txt", aml->GetConfigPath());
        recording = cfg->Bind("Record", 0)->GetInt() != 0;   // по умолчанию Off
        if (recording) LoadRecorded();
        cfg->Save();
        utils->AddClickableItem(5, "Record Road", recording ? 1 : 0, 0, 1, recNames, RecordChanged);
        showDist = cfg->Bind("ShowDist", 1)->GetInt() != 0;
        cfg->Save();
        utils->AddClickableItem(5, "Show Distance", showDist ? 1 : 0, 0, 1, recNames, DistChanged);
    }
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
    active = true;
    Ped = (void* (*)(int))aml->GetSym(game, "_Z13FindPlayerPedi");
    Speed = (float* (*)(int))aml->GetSym(game, "_Z15FindPlayerSpeedi");
    BORDER = cfg->Bind("Border", 0.035f)->GetFloat();
    Poly = (void (*)(float, float, float, float, float, float, float, float, const uint32_t*))aml->GetSym(game, "_ZN9CSprite2d13Draw2DPolygonEffffffffRK5CRGBA");
    if (BORDER < 0.0f) BORDER = 0.0f;
    if (BORDER > 0.1f) BORDER = 0.1f;
    rectWidth = cfg->Bind("Width", 1.4f)->GetFloat();
    if (rectWidth < 1.0f) rectWidth = 1.0f;
    if (rectWidth > 2.0f) rectWidth = 2.0f;
    SetShape(cfg->Bind("Shape", 2)->GetInt());
    if (cfg->Bind("GPS", true)->GetBool()) {
        traces = (uint8_t*)aml->GetSym(game, "_ZN6CRadar13ms_RadarTraceE");
        ToRadar = (void (*)(Vec2*, const Vec2*))aml->GetSym(game, "_ZN6CRadar35TransformRealWorldPointToRadarSpaceER9CVector2DRKS0_");
    }
    FOpen  = (int (*)(int, void**, const char*, int))aml->GetSym(game, "_Z11OS_FileOpen14OSFileDataAreaPPvPKc16OSFileAccessType");
    FRead  = (int (*)(void*, void*, int))aml->GetSym(game, "_Z11OS_FileReadPvS_i");
    FSeek  = (int (*)(void*, int))aml->GetSym(game, "_Z18OS_FileSetPositionPvi");
    FClose = (int (*)(void*))aml->GetSym(game, "_Z12OS_FileClosePv");
    ClearBlip = (void (*)(int))aml->GetSym(game, "_ZN6CRadar9ClearBlipEi");
    currArea = (int*)aml->GetSym(game, "_ZN5CGame8currAreaE");
    *(void**)&Sight = (void*)aml->GetSym(game, "_ZN6CWorld21GetIsLineOfSightClearERK7CVectorS2_bbbbbbb");
    *(void**)&GroundZ = (void*)aml->GetSym(game, "_ZN6CWorld19FindGroundZForCoordEff");
    fontChoice = cfg->Bind("TextFont", 2)->GetInt();
    cfg->Save();
#define SYM(var, name) *(void**)&var = (void*)aml->GetSym(game, name)
    SYM(FontScale,  "_ZN5CFont8SetScaleEf");
    SYM(FontStyle,  "_ZN5CFont12SetFontStyleEh");
    SYM(FontColor,  "_ZN5CFont8SetColorE5CRGBA");
    SYM(FontDrop,   "_ZN5CFont12SetDropColorE5CRGBA");
    SYM(FontEdge,   "_ZN5CFont7SetEdgeEa");
    SYM(FontAlign,  "_ZN5CFont14SetOrientationEh");
    SYM(FontProp,   "_ZN5CFont15SetProportionalEh");
    SYM(FontBack,   "_ZN5CFont13SetBackgroundEhh");
    SYM(FontCentre, "_ZN5CFont13SetCentreSizeEf");
    SYM(FontPrint,  "_ZN5CFont11PrintStringEffPt");
    SYM(FontHeight, "_ZN5CFont9GetHeightEb");
    SYM(FontRender, "_ZN5CFont16RenderFontBufferEv");
    HOOK("_ZN9CSprite2d13Draw2DPolygonEffffffffRK5CRGBA", Poly_hook, Poly);
    HOOK("_ZN6CRadar9DrawBlipsEf", Blips_hook, Blips_orig);
    HOOK("_ZN9CSprite2d4DrawERK5CRectRK5CRGBA", Rect_hook, Rect_orig);
    HOOK("_ZN4CHud9DrawRadarEv", Hud_hook, Hud_orig);
    HOOK("_ZN9CSprite2d4DrawEffffffffRK5CRGBA", Quad_hook, Quad_orig);
    HOOK("_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA", Bar_hook, Bar_orig);
    HOOK("_ZN6CRadar16DrawRadarSectionEiii", Section_hook, Section_orig);
    HOOK("_ZN6CRadar15DrawAreaOnRadarERK5CRectRK5CRGBAb", Area_hook, Area_orig);
    HOOK("_ZN6CRadar13ClipRadarPolyEP9CVector2DPKS0_", Clip_hook, Clip_orig);
    // SetVertices не патчим, а подменяем ссылку на неё
    uintptr_t base = aml->GetLib("libGTASA.so");
    if (base) maskStep = base + 0x4444C0;
    ApplyMask();
    if (base) aml->HookPLT((void*)(base + 0x66E654), (void*)Verts_hook, (void**)&Verts_orig);
    if (base) aml->HookPLT((void*)(base + 0x67053C), (void*)Draw_hook, (void**)&Draw_orig);
    HOOK("_ZN6CRadar15DrawRadarSpriteEtffh", Sprite_hook, Sprite_orig);
    HOOK("_ZN6CRadar23DrawRotatingRadarSpriteEP9CSprite2dffff5CRGBA", Rot_hook, Rot_orig);
    HOOK("_ZN6CRadar24ShowRadarTraceWithHeightEffjhhhhh", Trace_hook, Trace_orig);
}
