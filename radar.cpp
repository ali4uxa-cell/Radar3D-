// Radar3D 2.6: наклон миникарты. GTA SA 2.00, 32 бита
#include <mod/amlmod.h>
#include <mod/config.h>
#include <stdint.h>

MYMODCFG(my.gtasa.radar3d, Radar3D, 2.6, Me)
NEEDGAME(com.rockstargames.gtasa)

#define BASE_TILT 0.40f   // наклон, когда стоим: 0 - нет
#define SPEED_TILT 0.05f  // добавка к наклону на большой скорости
#define SHADE 0.22f       // дымка вдали: 0 - выключить
#define FLAT 0.90f        // высота радара: 1 - круг, меньше - сплюснутый
#define ICON_DEPTH 0.22f  // насколько дальние значки меньше, а ближние больше
#define SHADOW 0.07f      // сдвиг тени под радаром: 0 - без тени

#define LIFT 0.18f        // толщина значка (доля его высоты): 0 - плоский
#define ICON_SHADOW 0.20f // сдвиг тени значка (доля его высоты)
#define MENU_3D 1         // объёмные значки на большой карте: 0 - выключить
#define LAYERS 5          // слоёв в боковой грани значка

// цвета в формате CRGBA: младший байт - красный, старший - прозрачность
static uint32_t Side(uint32_t c)   { return (c & 0xFF000000u) | ((c >> 2) & 0x003F3F3Fu); } // тёмный бок
static uint32_t Shade(uint32_t c)  { return ((c >> 25) << 24); }                            // полупрозрачная тень

static float TILT = BASE_TILT;   // текущий наклон
#define CELLS 8      // на сколько клеток по стороне дробить радар: больше - ровнее дороги

struct Vec2 { float x, y; };

// эту функцию только вызываем: игра встроила её код в отрисовку, хук на неё не действует
static void (*ToScreen)(Vec2*, const Vec2*);

static bool mapDrawn = false; // в этом кадре игра рисовала карту радара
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
static void Section_hook(int a, int b, int c) { if (inHud) mapDrawn = true; inPoly = inHud; Section_orig(a, b, c); inPoly = false; }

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
    Tilt(f, x, y);
    if (x < f.cx - f.rx) x = f.cx - f.rx;
    if (x > f.cx + f.rx) x = f.cx + f.rx;
    if (y < f.cy - f.ry * FLAT) y = f.cy - f.ry * FLAT;
    if (y > f.cy + f.ry * FLAT) y = f.cy + f.ry * FLAT;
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
    uint32_t color = *col, shade = Shade(color), side = Side(color);
    float d = 2 * size * ICON_SHADOW, h = 2 * size * LIFT;
    Rot_orig(s, x + d, y + d * 0.6f, ang, size, &shade);
    for (int i = 0; i < LAYERS; i++)
        Rot_orig(s, x, y - h * i / LAYERS, ang, size, &side);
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
        Trace_orig(x, y - h * i / LAYERS, size, r / 4, g / 4, b / 4, a, kind);
    Trace_orig(x, y - h, size, r, g, b, a, kind);

}

#define HOUSES 1          // 0 - выключить дома
static void DrawHouses();

static void (*Blips_orig)(float);
static void Blips_hook(float a)
{
    if (HOUSES && inHud && mapDrawn) DrawHouses();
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
        uint32_t shade = Shade(*col), side = Side(*col);
        Rect t = { r.x1 + d, r.y1 + d * 0.6f, r.x2 + d, r.y2 + d * 0.6f };
        Rect_orig(s, &t, &shade);
        for (int i = 0; i < LAYERS; i++) {
            float up = h * i / LAYERS;
            t = { r.x1, r.y1 - up, r.x2, r.y2 - up };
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

// --- здания из пула игры ---
// раскладка по AML PSDK для SA 2.00 (32 бита): CEntity занимает 0x3C байт
#define BUILDING_SIZE 0x3C

struct Pool { uint8_t* objects; uint8_t* flags; int size; };
static Pool** Buildings;
static const float* (*ColModelOf)(void*);   // начало CColModel: min x,y,z, max x,y,z

// позиция объекта: из матрицы, а если её нет - из самого объекта
static const float* Pos(const uint8_t* e)
{
    const uint8_t* m = *(const uint8_t* const*)(e + 0x14);
    return (const float*)(m ? m + 0x30 : e + 0x04);
}

// --- коробки зданий ---

#define HOUSE_H 1.0f      // множитель высоты домов
#define EDGE 1.2f         // толщина светлой кромки крыши в пикселях: 0 - без кромки
#define HOUSE_ALPHA 0xFF  // непрозрачность домов: 0x00 - невидимы, 0xFF - сплошные
#define MAX_HOUSES 160    // сколько блоков домов рисуем
#define MAX_UP 0.30f      // самый высокий дом: доля половины высоты радара
#define GRID 16           // подробность формы здания
#define MIN_TALL 4.0f     // ниже этого (метры) - не дом, а земля, забор, дорога
#define PARTS 10          // блоков на одну модель
#define CACHE 2048

static void (*WorldToRadar)(Vec2*, const Vec2*);
static void (*Quad)(float, float, float, float, float, float, float, float, const uint32_t*);

static void (*RenderState)(int, void*);   // RwRenderStateSet

struct House { Vec2 base[4], roof[4]; float y; };

// точки A B C D идут по кругу; игре нужен порядок A B D C
static void Face(Vec2 a, Vec2 b, Vec2 c, Vec2 d, uint32_t col)
{
    Quad(a.x, a.y, b.x, b.y, d.x, d.y, c.x, c.y, &col);
}

// блок здания в координатах модели (метры)
struct Part { float x0, y0, x1, y1, h; };
struct Shape { const uint8_t* data; int model; int n; Part part[PARTS]; };
static Shape cache[CACHE];
static int builds;   // сколько моделей ещё можно разобрать в этом кадре

static float Min3(float a, float b, float c) { float m = a < b ? a : b; return m < c ? m : c; }
static float Max3(float a, float b, float c) { float m = a > b ? a : b; return m > c ? m : c; }
static int Cell(float v) { int i = (int)v; return i < 0 ? 0 : i >= GRID ? GRID - 1 : i; }

// высота здания в каждой клетке по треугольникам и коробкам столкновений, потом клетки склеиваются в блоки
static void BuildShape(Shape& s, const float* box, const uint8_t* data)
{
    s.n = 0;
    float cw = (box[3] - box[0]) / GRID, cl = (box[4] - box[1]) / GRID;
    if (cw <= 0 || cl <= 0) return;
    float top[GRID][GRID] = {};                       // высота над низом модели

    int boxes = *(const uint16_t*)(data + 2), tris = *(const uint16_t*)(data + 4);
    const uint8_t* bx = *(const uint8_t* const*)(data + 0x0C);
    const int16_t* vert = *(const int16_t* const*)(data + 0x14);
    const uint16_t* tri = *(const uint16_t* const*)(data + 0x18);
    if (boxes > 4000 || tris > 30000) return;         // мусор вместо данных: не читаем

    for (int b = 0; bx && b < boxes; b++) {
        const float* c = (const float*)(bx + b * 28);  // min, max, поверхность
        float z = c[5] - box[2];
        for (int i = Cell((c[0] - box[0]) / cw); i <= Cell((c[3] - box[0]) / cw); i++)
            for (int j = Cell((c[1] - box[1]) / cl); j <= Cell((c[4] - box[1]) / cl); j++) {
                float x = box[0] + (i + 0.5f) * cw, y = box[1] + (j + 0.5f) * cl;
                if (x >= c[0] && x <= c[3] && y >= c[1] && y <= c[4] && z > top[i][j]) top[i][j] = z;
            }
    }
    for (int t = 0; vert && tri && t < tris; t++) {
        float p[3][3];
        for (int k = 0; k < 3; k++) {
            const int16_t* v = vert + tri[t * 4 + k] * 3;   // треугольник - 8 байт
            for (int a = 0; a < 3; a++) p[k][a] = v[a] / 128.0f;
        }
        bool bad = false;                             // вершина далеко за габаритами модели - ошибка
        for (int k = 0; k < 3; k++)
            for (int a = 0; a < 3; a++) bad = bad || p[k][a] < box[a] - 2 || p[k][a] > box[a + 3] + 2;
        if (bad) continue;
        float det = (p[1][1]-p[2][1]) * (p[0][0]-p[2][0]) + (p[2][0]-p[1][0]) * (p[0][1]-p[2][1]);
        if (det < 0.01f && det > -0.01f) continue;     // стена: сверху это линия
        int i1 = Cell((Max3(p[0][0], p[1][0], p[2][0]) - box[0]) / cw);
        int j1 = Cell((Max3(p[0][1], p[1][1], p[2][1]) - box[1]) / cl);
        for (int i = Cell((Min3(p[0][0], p[1][0], p[2][0]) - box[0]) / cw); i <= i1; i++)
            for (int j = Cell((Min3(p[0][1], p[1][1], p[2][1]) - box[1]) / cl); j <= j1; j++) {
                float x = box[0] + (i + 0.5f) * cw, y = box[1] + (j + 0.5f) * cl;
                float a = ((p[1][1]-p[2][1]) * (x-p[2][0]) + (p[2][0]-p[1][0]) * (y-p[2][1])) / det;
                float b = ((p[2][1]-p[0][1]) * (x-p[2][0]) + (p[0][0]-p[2][0]) * (y-p[2][1])) / det;
                if (a < 0 || b < 0 || a + b > 1) continue;
                float z = a * p[0][2] + b * p[1][2] + (1 - a - b) * p[2][2] - box[2];
                if (z > top[i][j]) top[i][j] = z;
            }
    }

    bool used[GRID][GRID] = {};
    while (s.n < PARTS) {
        int bi = -1, bj = 0;                          // начинаем с самой высокой свободной клетки
        for (int i = 0; i < GRID; i++)
            for (int j = 0; j < GRID; j++)
                if (!used[i][j] && top[i][j] >= MIN_TALL && (bi < 0 || top[i][j] > top[bi][bj])) { bi = i; bj = j; }
        if (bi < 0) break;
        float h = top[bi][bj];
        auto fits = [&](int i, int j) { return !used[i][j] && top[i][j] >= MIN_TALL && top[i][j] > h * 0.7f && top[i][j] <= h; };
        int i0 = bi, i1 = bi, j0 = bj, j1 = bj;
        for (bool grown = true; grown; ) {
            grown = false;
            for (int side = 0; side < 4; side++) {
                int ni = side == 0 ? i0 - 1 : side == 1 ? i1 + 1 : -1;
                int nj = side == 2 ? j0 - 1 : side == 3 ? j1 + 1 : -1;
                if (side < 2 ? (ni < 0 || ni >= GRID) : (nj < 0 || nj >= GRID)) continue;
                bool ok = true;
                if (side < 2) for (int j = j0; j <= j1; j++) ok = ok && fits(ni, j);
                else          for (int i = i0; i <= i1; i++) ok = ok && fits(i, nj);
                if (!ok) continue;
                if (side == 0) i0 = ni; else if (side == 1) i1 = ni; else if (side == 2) j0 = nj; else j1 = nj;
                grown = true;
            }
        }
        for (int i = i0; i <= i1; i++)
            for (int j = j0; j <= j1; j++) used[i][j] = true;
        Part part = { box[0] + i0 * cw, box[1] + j0 * cl, box[0] + (i1 + 1) * cw, box[1] + (j1 + 1) * cl, h };
        if (part.x1 - part.x0 >= 2 && part.y1 - part.y0 >= 2) s.part[s.n++] = part;   // столбы не рисуем
    }
}

static const Shape* GetShape(uint8_t* e)
{
    int model = *(const int16_t*)(e + 0x26);
    if (model < 0 || (model >= 615 && model <= 904)) return nullptr;   // деревья, кусты, камни
    const float* box = ColModelOf(e);
    if (!box || box[5] - box[2] < MIN_TALL) return nullptr;
    const uint8_t* data = *(const uint8_t* const*)((const uint8_t*)box + 0x2C);   // CColModel::m_pColData
    if (!data) return nullptr;                                        // столкновения ещё не загружены
    Shape* slot = nullptr;                             // у модели четыре возможных места
    for (int k = 0; k < 4; k++) {
        Shape& c = cache[(model + k) % CACHE];
        if (c.data == data && c.model == model) return &c;
        if (!c.data && !slot) slot = &c;
    }
    if (builds <= 0) return nullptr;                  // остальные разберём в следующих кадрах
    builds--;
    if (!slot) slot = &cache[(model + builds) % CACHE];
    slot->data = data; slot->model = model;
    BuildShape(*slot, box, data);
    return slot;
}

static bool MakeHouse(const Frame& f, const uint8_t* e, const Part& part, float ppm, House& h)
{
    const uint8_t* m = *(const uint8_t* const*)(e + 0x14);
    float rx, ry, fx, fy;                       // оси объекта: вправо и вперёд
    if (m) {
        rx = ((const float*)m)[0];        ry = ((const float*)m)[1];
        fx = ((const float*)(m + 0x10))[0]; fy = ((const float*)(m + 0x10))[1];
    } else {
        float ang = *(const float*)(e + 0x10);
        rx = __builtin_cosf(ang); ry = __builtin_sinf(ang); fx = -ry; fy = rx;
    }
    const float* p = Pos(e);
    float up = part.h * ppm * HOUSE_H;
    if (up > MAX_UP * f.ry) up = MAX_UP * f.ry;   // небоскрёбы укорачиваем
    float top = f.cy - f.ry * FLAT;
    h.y = 0;
    Vec2 flat[4];
    for (int k = 0; k < 4; k++) {
        float lx = (k == 1 || k == 2) ? part.x1 : part.x0;
        float ly = k >= 2 ? part.y1 : part.y0;
        Vec2 world = { p[0] + rx * lx + fx * ly, p[1] + ry * lx + fy * ly }, radar;
        WorldToRadar(&radar, &world);
        // углы за краем прижимаем к видимому краю карты (те же линии, что в Clip_hook)
        if (radar.y > 1) radar.y = 1;
        if (radar.y < -1.0f / (1.0f + 2 * TILT)) radar.y = -1.0f / (1.0f + 2 * TILT);
        float side = (1.0f + TILT * radar.y) / (1.0f + TILT);
        if (radar.x < -side) radar.x = -side;
        if (radar.x > side) radar.x = side;
        flat[k] = radar;
        Vec2& q = h.base[k];
        ToScreen(&q, &radar);
        Tilt(f, q.x, q.y);
        h.y += q.y / 4;
    }
    float area = 0;                                 // дом целиком за краем: углы легли в линию
    for (int k = 0; k < 4; k++) {
        const Vec2 &a = flat[k], &b = flat[(k + 1) % 4];
        area += a.x * b.y - b.x * a.y;
    }
    if (area < 0.0001f && area > -0.0001f) return false;
    for (int k = 0; k < 4; k++) {                   // крыша не выше верхнего края радара
        float d = Depth(f, h.base[k].y), room = (h.base[k].y - top) / d;
        if (up > room) up = room;
    }
    for (int k = 0; k < 4; k++)
        h.roof[k] = { h.base[k].x, h.base[k].y - up * Depth(f, h.base[k].y) };
    return true;
}

static uint32_t Glass(uint32_t rgb) { return ((uint32_t)HOUSE_ALPHA << 24) | rgb; }

static void DrawHouses()
{
    Frame f;
    if (!Buildings || !*Buildings || !ColModelOf || !WorldToRadar || !Quad || !Ped || !GetFrame(f)) return;
    const uint8_t* player = (const uint8_t*)Ped(-1);
    if (!player) return;
    const float* me = Pos(player);

    // сколько пикселей экрана в одном метре при текущем масштабе радара
    Vec2 w0 = { me[0], me[1] }, w1 = { me[0] + 10, me[1] }, r0, r1;
    WorldToRadar(&r0, &w0);
    WorldToRadar(&r1, &w1);
    float ppm = __builtin_sqrtf((r1.x-r0.x)*(r1.x-r0.x) + (r1.y-r0.y)*(r1.y-r0.y)) * f.ry / 10;

    builds = 8;
    House list[MAX_HOUSES];
    float dist[MAX_HOUSES];
    int n = 0;
    Pool* pool = *Buildings;
    for (int i = 0; i < pool->size; i++) {
        if (pool->flags[i] & 0x80) continue;
        uint8_t* e = pool->objects + i * BUILDING_SIZE;
        if (e[0x33] != 0 || (*(const uint32_t*)(e + 0x1C) & 0x100)) continue;   // интерьеры и дальние LOD
        const float* p = Pos(e);
        float dx = p[0] - me[0], dy = p[1] - me[1];
        float d2 = dx*dx + dy*dy;
        if (d2 > 400.0f * 400.0f) continue;

        const Shape* shape = GetShape(e);
        for (int q = 0; shape && q < shape->n; q++) {
            House h;
            if (!MakeHouse(f, e, shape->part[q], ppm, h)) continue;
            int slot = n;
            if (n < MAX_HOUSES) n++;
            else {                                    // мест нет: заменяем самый далёкий блок
                slot = 0;
                for (int k = 1; k < n; k++) if (dist[k] > dist[slot]) slot = k;
                if (d2 >= dist[slot]) break;
            }
            list[slot] = h; dist[slot] = d2;
        }
    }

    for (int i = 1; i < n; i++) {                     // сортировка: дальние на экране рисуем первыми
        House h = list[i];
        int k = i;
        while (k > 0 && list[k-1].y > h.y) { list[k] = list[k-1]; k--; }
        list[k] = h;
    }

    if (n && RenderState) {
        RenderState(1, nullptr);          // 1 - текстура: коробки рисуем без неё
        RenderState(12, (void*)1);        // 12 - прозрачность по цвету вершин
    }

    for (int i = 0; i < n; i++) {
        const House& h = list[i];
        int order[4] = {0, 1, 2, 3};                  // стены тоже от дальней к ближней
        for (int a = 1; a < 4; a++)
            for (int b = a; b > 0; b--) {
                int s0 = order[b-1], s1 = order[b];
                if (h.base[s0].y + h.base[(s0+1)%4].y <= h.base[s1].y + h.base[(s1+1)%4].y) break;
                order[b-1] = s1; order[b] = s0;
            }
        for (int a = 0; a < 4; a++) {
            int k = order[a], next = (k + 1) % 4;
            Face(h.base[k], h.base[next], h.roof[next], h.roof[k], k % 2 ? Glass(0x6E645Fu) : Glass(0x8C827Du));
        }
        Face(h.roof[0], h.roof[1], h.roof[2], h.roof[3], Glass(0xC3BCB9u));
        for (int k = 0; EDGE > 0 && k < 4; k++) {     // кромка: тонкая полоса вдоль каждой стороны крыши
            Vec2 a = h.roof[k], b = h.roof[(k + 1) % 4];
            float dx = b.x - a.x, dy = b.y - a.y, len = __builtin_sqrtf(dx*dx + dy*dy);
            if (len < 3) continue;                    // на крошечных крышах кромка только мешает
            float ox = -dy / len * EDGE / 2, oy = dx / len * EDGE / 2;
            Face({a.x - ox, a.y - oy}, {b.x - ox, b.y - oy}, {b.x + ox, b.y + oy}, {a.x + ox, a.y + oy}, 0xFFF2EEEBu);
        }
    }
}

static void (*Hud_orig)();
static void Hud_hook()
{
    UpdateTilt();

    mapDrawn = false;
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
    Buildings = (Pool**)aml->GetSym(game, "_ZN6CPools16ms_pBuildingPoolE");
    ColModelOf = (const float* (*)(void*))aml->GetSym(game, "_ZN7CEntity11GetColModelEv");
    WorldToRadar = (void (*)(Vec2*, const Vec2*))aml->GetSym(game, "_ZN6CRadar35TransformRealWorldPointToRadarSpaceER9CVector2DRKS0_");
    Quad = (void (*)(float, float, float, float, float, float, float, float, const uint32_t*))
        aml->GetSym(game, "_ZN9CSprite2d13Draw2DPolygonEffffffffRK5CRGBA");
    RenderState = (void (*)(int, void*))aml->GetSym(game, "_Z16RwRenderStateSet13RwRenderStatePv");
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
