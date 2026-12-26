/*
** render.c - 1 画面の描画
**
**   段階        マスター SH-2                     スレーブ SH-2
**   SCENERY     アニメーション、マントの物理、    背景、床の線、影、風の矢印、文字
**               勇者の頂点の変形、面の並べ替え
**   HERO        勇者の下側の行                    勇者の上側の行
**
** 影だけは 1 画面前の姿勢で描く。姿勢の計算を待たずに済み、見た目の差はわからない。
** Z バッファは使わず、四角形を平均の深さで並べて奥から描く。
** HERO の境目の行は、先に終わったほうの仕事が増えるように毎回少しずつ動かす。
*/
#include "hardware.h"
#include "raster.h"
#include "render.h"

#define MAX_VERTICES    (600)
#define MAX_QUADS       (800)
#define NEAR_Z          METER(0.4)
#define FOCAL           (320)               // 焦点距離 (ピクセル)
#define CENTER_X        (SCREEN_WIDTH / 2)
#define CENTER_Y        (SCREEN_HEIGHT / 2)
#define LINING_BIAS     METER(0.12)         // マントの裏地は、並べ替えでこれだけ奥の扱いにする
#define DEPTHS          (512)               // 並べ替えの細かさ。4m を 512 段階に分ける
#define DEPTH_SHIFT     (15)
#define FLOOR_LINES     (7)                 // 床の線は、勇者の前後左右に 7m ずつ

enum { STAGE_SCENERY = 1, STAGE_HERO };
enum { COLOR_TEXT = 1, COLOR_SHADOW, COLOR_ARROW, COLOR_FLOOR = 16, COLOR_LINE = 32 };  // 床と線は、奥から手前へ 16 段階

typedef struct { short top, bottom; const mesh_quad *quad; }    visible_quad;

scene                   view_scene;
int                     render_split;

static const vec3       to_light = {FXC(-0.3245), FXC(0.7211), FXC(0.6129)};

static screen_vertex    hero_screen[MAX_VERTICES];
static screen_vertex    shadow_screen[MAX_VERTICES];
static mat              hero_view[HERO_BONES];
static mat              shadow_view[HERO_BONES];
static visible_quad     visible[MAX_QUADS];         // 奥から手前の順
static int              visible_count;
static int              hero_top;
static int              hero_bottom;
static unsigned char    line_colors[SCREEN_HEIGHT]; // 床の線の、行ごとの色
static int              split_ratio = 128;          // スレーブの分担 (256 で全部)
static unsigned short   stage;                      // マスターが最後に許可した段階の通し番号
static unsigned short   shown;                      // 今、表示しているはずのフレームバッファー

/* ---- 2 基の SH-2 の歩調合わせ ---- */

/** スレーブが、次の段階へ進むのを許可する */
static void             allow_next_stage(void)
{
    REG16(COMM_ORDER) = ++stage;
}

static bool             slave_finished(const unsigned short number)
{
    return ((short)(read_comm(COMM_DONE) - number) >= 0);
}

/* ---- カメラ ---- */

/** 世界 → カメラ (X 右、Y 下、Z 奥)。to_eye: 見る点からカメラへの向き */
static void             camera_matrix(mat * const out, vec3 * const to_eye)
{
    const camera        *cam = &view_scene.cam;
    const fx            s = fx_sin(cam->yaw);
    const fx            c = fx_cos(cam->yaw);
    const fx            sp = fx_sin(cam->pitch);
    const fx            cp = fx_cos(cam->pitch);
    const fx            near = fx_clamp(fx_div(METER(3.4) - cam->distance, METER(2.1)), 0, FX1);
    const vec3          target = v3(0, METER(0.92) + fx_mul(METER(0.62), near), 0);     // 近づくほど顔のあたりを見る
    vec3                eye;
    int                 i;

    *to_eye = v3(fx_mul(s, cp), sp, fx_mul(c, cp));
    eye = v_mad(target, *to_eye, cam->distance);
    out->m[0][0] = c;
    out->m[0][1] = 0;
    out->m[0][2] = -s;
    out->m[1][0] = fx_mul(s, sp);
    out->m[1][1] = -cp;
    out->m[1][2] = fx_mul(c, sp);
    out->m[2][0] = -to_eye->x;
    out->m[2][1] = -to_eye->y;
    out->m[2][2] = -to_eye->z;
    for (i = 0; i < 3; ++i)
        out->m[i][3] = -fx_dot3(out->m[i], &eye.x);
}

/** カメラから見た位置を画面へ投影する */
static inline void      project(screen_vertex * const out, const fx x, const fx y, const fx z)
{
    out->z = z;
    if (z >= NEAR_Z)
    {
        const fx        k = fx_div64(FOCAL * 16, 0, z);     // FOCAL * 16 / z

        out->x = (short)(CENTER_X * 16 + (int)(((long long)x * k) >> 32));
        out->y = (short)(CENTER_Y * 16 + (int)(((long long)y * k) >> 32));
    }
}

/* ---- 背景 (スレーブ) ---- */

/** 行 y の床の明るさの段階。0 = 地平線、15 = 手前 */
static int              floor_level(const int y, const int horizon)
{
    return (fx_clamp((y - horizon) >> 3, 0, 15));
}

static void             clear_screen(const int horizon)
{
    unsigned int        *to = (unsigned int *)frame_row(0);
    int                 y;
    int                 i;

    for (y = 0; y < SCREEN_HEIGHT; ++y)
    {
        const int           level = floor_level(y, horizon);
        const unsigned int  color = (unsigned int)(COLOR_FLOOR + level) * 0x01010101u;

        line_colors[y] = (unsigned char)(COLOR_LINE + level);
        for (i = SCREEN_WIDTH / 32; i; --i, to += 8)
        {
            to[0] = color; to[1] = color; to[2] = color; to[3] = color;
            to[4] = color; to[5] = color; to[6] = color; to[7] = color;
        }
    }
}

/** 点 p + d * t (0 <= t <= 1) のうち、distance + slope * t >= 0 の範囲だけを残す */
static bool             clip(fx * const t0, fx * const t1, const int distance, const int slope)
{
    if (slope == 0)
        return (distance >= 0);
    if (slope > 0)
    {
        if (-distance > slope)
            return (false);
        if (distance < 0 && fx_div(-distance, slope) > *t0)
            *t0 = fx_div(-distance, slope);
    }
    else
    {
        if (distance < 0)
            return (false);
        if (distance < -slope && fx_div(distance, -slope) < *t1)
            *t1 = fx_div(distance, -slope);
    }
    return (*t0 < *t1);
}

/** 床の線。色は行ごとに変え、地平線に近いほど床にとけ込ませる */
static void             draw_floor_line(const mat * const view, const vec3 from, const vec3 to)
{
    vec3                a = m_point(view, from);
    const vec3          b = m_point(view, to);
    vec3                d = v_sub(b, a);
    fx                  t0 = 0;
    fx                  t1 = FX1;
    fx                  k;
    unsigned char       *to_row;
    int                 x0, y0, x1, y1, dx, dy, i, x, y, step;

    if (!clip(&t0, &t1, a.z - METER(0.5), d.z))
        return;
    if (t0 > 0 || t1 < FX1)
    {
        const vec3      start = v_mad(a, d, t0);

        d = v_mul(d, t1 - t0);
        a = start;
    }
    k = fx_div64(FOCAL, 0, a.z);
    x0 = CENTER_X * 16 + (int)(((long long)a.x * k) >> 28);     // 画面からはみ出すので short に入れない
    y0 = CENTER_Y * 16 + (int)(((long long)a.y * k) >> 28);
    k = fx_div64(FOCAL, 0, a.z + d.z);
    x1 = CENTER_X * 16 + (int)(((long long)(a.x + d.x) * k) >> 28);
    y1 = CENTER_Y * 16 + (int)(((long long)(a.y + d.y) * k) >> 28);

    dx = x1 - x0;
    dy = y1 - y0;
    t0 = 0;
    t1 = FX1;
    if (!clip(&t0, &t1, x0 - 8, dx) || !clip(&t0, &t1, SCREEN_WIDTH * 16 - 9 - x0, -dx)
        || !clip(&t0, &t1, y0 - 8, dy) || !clip(&t0, &t1, SCREEN_HEIGHT * 16 - 9 - y0, -dy))
        return;
    x1 = x0 + fx_mul(dx, t1);
    y1 = y0 + fx_mul(dy, t1);
    x0 += fx_mul(dx, t0);
    y0 += fx_mul(dy, t0);

    if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy))
    {
        if (x0 > x1) { i = x0; x0 = x1; x1 = i; i = y0; y0 = y1; y1 = i; }
        if (x1 - x0 < 16)
            return;
        step = fx_div(y1 - y0, x1 - x0);
        for (x = x0 >> 4, y = y0 << 12; x <= x1 >> 4; ++x, y += step)
        {
            const int   row = fx_clamp(y >> 16, 0, SCREEN_HEIGHT - 1);

            frame_row(row)[x] = line_colors[row];
        }
    }
    else
    {
        if (y0 > y1) { i = x0; x0 = x1; x1 = i; i = y0; y0 = y1; y1 = i; }
        if (y1 - y0 < 16)
            return;
        step = fx_div(x1 - x0, y1 - y0);
        to_row = frame_row(y0 >> 4);
        for (y = y0 >> 4, x = x0 << 12; y <= y1 >> 4; ++y, x += step, to_row += SCREEN_WIDTH)
            to_row[fx_clamp(x >> 16, 0, SCREEN_WIDTH - 1)] = line_colors[y];
    }
}

static void             draw_text(const char *text, int x, const int y, const int color)
{
    static const char   letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:-!/+";
    static const unsigned char  font[][7] = {
        {14,17,17,31,17,17,17},{30,17,17,30,17,17,30},{14,17,16,16,16,17,14},{30,17,17,17,17,17,30},{31,16,16,30,16,16,31},
        {31,16,16,30,16,16,16},{14,17,16,23,17,17,15},{17,17,17,31,17,17,17},{14,4,4,4,4,4,14},{7,2,2,2,18,18,12},
        {17,18,20,24,20,18,17},{16,16,16,16,16,16,31},{17,27,21,21,17,17,17},{17,25,21,19,17,17,17},{14,17,17,17,17,17,14},
        {30,17,17,30,16,16,16},{14,17,17,17,21,18,13},{30,17,17,30,20,18,17},{15,16,16,14,1,1,30},{31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14},{17,17,17,17,17,10,4},{17,17,17,21,21,21,10},{17,17,10,4,10,17,17},{17,17,10,4,4,4,4},
        {31,1,2,4,8,16,31},{14,17,19,21,25,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},{30,1,1,14,1,1,30},{2,6,10,18,31,2,2},
        {31,16,16,30,1,1,30},{14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},{14,17,17,15,1,1,14},
        {0,4,4,0,4,4,0},{0,0,0,31,0,0,0},{4,4,4,4,4,0,4},{1,1,2,4,8,16,16},{0,4,4,31,4,4,0}};
    int                 i;
    int                 row;

    for (; *text; ++text, x += 6)
    {
        unsigned char   *to = frame_row(y) + x;

        if (*text >= 'A' && *text <= 'Z')
            i = *text - 'A';
        else if (*text >= '0' && *text <= '9')
            i = *text - '0' + 26;
        else
            for (i = 36; letters[i] && letters[i] != *text; ++i)
                ;
        if (*text == ' ' || !letters[i])
            continue;
        for (row = 0; row < 7; ++row, to += SCREEN_WIDTH)
        {
            const int   bits = font[i][row];

            if (bits & 16) to[0] = (unsigned char)color;
            if (bits & 8) to[1] = (unsigned char)color;
            if (bits & 4) to[2] = (unsigned char)color;
            if (bits & 2) to[3] = (unsigned char)color;
            if (bits & 1) to[4] = (unsigned char)color;
        }
    }
}

static void             draw_floor(const mat * const view)
{
    const vec3          offset = view_scene.position;
    const fx            reach = FLOOR_LINES * METER(1);
    const int           horizon = CENTER_Y - fx_mul(FOCAL, fx_div(fx_sin(view_scene.cam.pitch), fx_cos(view_scene.cam.pitch)));
    const fx            x0 = -(offset.x & (METER(1) - 1));      // 線の間隔は 1m
    const fx            z0 = -(offset.z & (METER(1) - 1));
    int                 i;

    clear_screen(horizon);
    for (i = -FLOOR_LINES; i <= FLOOR_LINES; ++i)
    {
        draw_floor_line(view, v3(x0 + i * METER(1), 0, -reach), v3(x0 + i * METER(1), 0, reach));
        draw_floor_line(view, v3(-reach, 0, z0 + i * METER(1)), v3(reach, 0, z0 + i * METER(1)));
    }
}

static void             draw_hud(void)
{
    static const short  text_y[HUD_LINES] = {6, 17, 200, 211};
    int                 i;

    for (i = 0; i < HUD_LINES; ++i)
        draw_text(view_scene.hud[i], 6, text_y[i], COLOR_TEXT);
}

/* ---- 勇者と影 ---- */

/** ボーンの影響を足し合わせて変形し、画面に投影する */
static void             transform(const mesh * const m, const mat * const view, const vec3 * const light, screen_vertex *out)
{
    const mesh_influence    *inf = m->influences;
    const mesh_vertex       *v = m->vertices;
    int                     i;
    int                     n;

    for (i = m->vertex_count; i; --i, ++v, ++out)
    {
        const mat       *b = &view[v->bone[0]];
        fx              x = fx_dot4(b->m[0], &inf->x);
        fx              y = fx_dot4(b->m[1], &inf->x);
        fx              z = fx_dot4(b->m[2], &inf->x);

        ++inf;
        for (n = 1; n < v->count; ++n, ++inf)
        {
            b = &view[v->bone[n]];
            x += fx_dot4(b->m[0], &inf->x);
            y += fx_dot4(b->m[1], &inf->x);
            z += fx_dot4(b->m[2], &inf->x);
        }
        project(out, x, y, z);
        if (light)
        {
            // 法線を回す代わりに、光の向きをボーンから見た向きに直してある。明るさ 8 でテクスチャのままの色
            const fx    d = fx_dot3(&v->normal.x, &light[v->bone[0]].x);

            out->shade = (short)(8 * 256 + (d * 6 >> 8));
        }
    }
}

/** 対角線の外積の符号で表裏を判定する */
static inline bool      is_front(const screen_vertex * const a, const screen_vertex * const b, const screen_vertex * const c, const screen_vertex * const d)
{
    return ((c->x - a->x) * (d->y - b->y) - (c->y - a->y) * (d->x - b->x) < 0);
}

static inline bool      too_near(const screen_vertex * const a, const screen_vertex * const b, const screen_vertex * const c, const screen_vertex * const d)
{
    return (a->z < NEAR_Z || b->z < NEAR_Z || c->z < NEAR_Z || d->z < NEAR_Z);
}

/** 影専用の粗いモデルを、光の向きに沿って床へつぶして描く (スレーブ) */
static void             draw_shadow(const mat * const view)
{
    static const mat    flatten = {{{FX1, FXC(0.3245 / 0.7211), 0, 0}, {0, 0, 0, 0}, {0, FXC(-0.6129 / 0.7211), FX1, 0}}};
    const pose          *p = &view_scene.poses[view_scene.current ^ 1];
    const mesh_quad     *q = shadow_mesh.quads;
    mat                 m;
    int                 i;

    m_yaw(&m, p->yaw, v3(0, 0, 0));
    m_mul(&m, &m, &flatten);
    m_mul(&m, &m, view);
    for (i = 0; i < HERO_BONES; ++i)
        m_mul(&shadow_view[i], &p->bones[i], &m);
    transform(&shadow_mesh, shadow_view, 0, shadow_screen);
    for (i = shadow_mesh.quad_count; i; --i, ++q)
    {
        const screen_vertex *a = &shadow_screen[q->v[0]];
        const screen_vertex *b = &shadow_screen[q->v[1]];
        const screen_vertex *c = &shadow_screen[q->v[2]];
        const screen_vertex *d = &shadow_screen[q->v[3]];

        if (!is_front(a, b, c, d) || too_near(a, b, c, d))      // 光に向いた面だけで影の形は埋まる
            continue;
        draw_flat(a, b, c, COLOR_SHADOW);
        if (c != d)
            draw_flat(a, c, d, COLOR_SHADOW);
    }
}

/** 風の向きの矢印。いつも画面の左側、勇者の斜め後ろの床に出す (スレーブ) */
static void             draw_arrow(const mat * const view)
{
    static const signed char    shape[7][2] = {{-1, 1}, {-1, -1}, {1, -1}, {1, 1}, {1, 4}, {1, -4}, {0, 0}};
    const vec3          dir = view_scene.wind_dir;
    const vec3          side = v3(-dir.z, 0, dir.x);
    const fx            s = fx_sin(view_scene.cam.yaw);
    const fx            c = fx_cos(view_scene.cam.yaw);
    const fx            length = METER(0.18) + fx_mul(METER(0.22), view_scene.wind_level);
    const vec3          center = v_mad(v_mul(v3(-c, 0, s), METER(1.1)), v3(s, 0, c), -METER(0.8));
    screen_vertex       p[7];
    int                 i;

    for (i = 0; i < 7; ++i)
    {
        vec3            w = v_mad(center, dir, i == 6 ? length + METER(0.2) : shape[i][0] * length);

        w = m_point(view, v_mad(w, side, shape[i][1] * METER(0.035)));
        if (w.z < NEAR_Z)
            return;
        project(&p[i], w.x, w.y, w.z);
    }
    draw_flat(&p[0], &p[1], &p[2], COLOR_ARROW);
    draw_flat(&p[0], &p[2], &p[3], COLOR_ARROW);
    draw_flat(&p[4], &p[5], &p[6], COLOR_ARROW);
}

/** 勇者の頂点を画面へ投影する (マスター) */
static void             transform_hero(const mat * const view, const vec3 to_eye)
{
    static vec3         light[HERO_BONES];
    const pose          *p = &view_scene.poses[view_scene.current];
    mat                 root;
    mat                 root_view;
    vec3                l;
    int                 i;

    m_yaw(&root, p->yaw, v3(0, 0, 0));
    m_mul(&root_view, &root, view);
    // どこから見ても暗くなりすぎないように、光をカメラの側へ少し寄せる
    l = v_norm(v_mad(v_mul(to_light, FXC(0.75)), to_eye, FXC(0.5)));
    l = v3(v_dot(l, v3(root.m[0][0], root.m[1][0], root.m[2][0])), l.y, v_dot(l, v3(root.m[0][2], root.m[1][2], root.m[2][2])));
    for (i = 0; i < HERO_BONES; ++i)
    {
        const mat       *b = &p->bones[i];

        m_mul(&hero_view[i], b, &root_view);
        light[i] = v3(v_dot(l, v3(b->m[0][0], b->m[1][0], b->m[2][0])),
                      v_dot(l, v3(b->m[0][1], b->m[1][1], b->m[2][1])),
                      v_dot(l, v3(b->m[0][2], b->m[1][2], b->m[2][2])));
    }
    transform(&hero_mesh, hero_view, light, hero_screen);
}

/** 表を向いた四角形を、奥から手前の順に visible[] へ並べる (マスター)。戻り値: 三角形の数 */
static int              sort_hero(void)
{
    static short        first[DEPTHS];
    static short        next[MAX_QUADS];
    const fx            nearest = 4 * (view_scene.cam.distance - METER(2));
    const mesh_quad     *q = hero_mesh.quads;
    int                 triangles = 0;
    int                 i;
    int                 k;

    for (i = 0; i < DEPTHS; ++i)
        first[i] = -1;
    for (i = 0; i < hero_mesh.quad_count; ++i, ++q)
    {
        const screen_vertex *a = &hero_screen[q->v[0]];
        const screen_vertex *b = &hero_screen[q->v[1]];
        const screen_vertex *c = &hero_screen[q->v[2]];
        const screen_vertex *d = &hero_screen[q->v[3]];
        fx              z;

        if (!is_front(a, b, c, d) || too_near(a, b, c, d))
            continue;
        z = a->z + b->z + c->z + d->z - nearest;
        if (i < hero_mesh.lining_count)     // 折れ目で、裏地が表地や体を突き抜けて見えるのを防ぐ
            z += 4 * LINING_BIAS;
        k = fx_clamp(z >> DEPTH_SHIFT, 0, DEPTHS - 1);
        next[i] = first[k];
        first[k] = (short)i;
    }

    visible_count = 0;
    hero_top = SCREEN_HEIGHT;
    hero_bottom = 0;
    for (k = DEPTHS - 1; k >= 0; --k)
        for (i = first[k]; i >= 0; i = next[i])
        {
            visible_quad * const to = &visible[visible_count++];
            int         top;
            int         bottom;
            int         y;

            q = &hero_mesh.quads[i];
            top = bottom = hero_screen[q->v[0]].y;
            y = hero_screen[q->v[1]].y;
            if (y < top) top = y; else bottom = y;
            y = hero_screen[q->v[2]].y;
            if (y < top) top = y; else if (y > bottom) bottom = y;
            y = hero_screen[q->v[3]].y;
            if (y < top) top = y; else if (y > bottom) bottom = y;
            to->quad = q;
            to->top = (short)(top >> 4);
            to->bottom = (short)((bottom >> 4) + 1);
            if (to->top < hero_top) hero_top = to->top;
            if (to->bottom > hero_bottom) hero_bottom = to->bottom;
            triangles += q->v[2] == q->v[3] ? 1 : 2;
        }
    hero_top = fx_clamp(hero_top, 0, SCREEN_HEIGHT);
    hero_bottom = fx_clamp(hero_bottom, hero_top, SCREEN_HEIGHT);
    return (triangles);
}

static void             draw_hero(const int top, const int bottom)
{
    const visible_quad  *p = visible;
    int                 i;

    for (i = visible_count; i; --i, ++p)
    {
        const mesh_quad * const q = p->quad;
        const screen_vertex *a = &hero_screen[q->v[0]];
        const screen_vertex *c = &hero_screen[q->v[2]];
        // となりの絵を拾わないように、ふちから半テクセル内側を使う
        const int       u0 = 0x80;
        const int       v0 = 0x80;
        const int       u1 = q->width * 256 - 0x80;
        const int       v1 = q->height * 256 - 0x80;
        const unsigned char * const texels = hero_texels + q->texel;

        if (p->top >= bottom || p->bottom <= top)
            continue;
        if (q->v[2] == q->v[3])
            draw_textured(a, &hero_screen[q->v[1]], c, (texcoord){u0, v0}, (texcoord){u1, v0}, (texcoord){u0, v1}, texels, top, bottom);
        else
        {
            draw_textured(a, &hero_screen[q->v[1]], c, (texcoord){u0, v0}, (texcoord){u1, v0}, (texcoord){u1, v1}, texels, top, bottom);
            draw_textured(a, c, &hero_screen[q->v[3]], (texcoord){u0, v0}, (texcoord){u1, v1}, (texcoord){u0, v1}, texels, top, bottom);
        }
    }
}

/* ---- 進行 ---- */

static void             request_flip(void)
{
    shown ^= 1;
    FRAME_CONTROL = shown;      // 実際に切り替わるのは次の VBlank
}

static void             wait_flip(const unsigned short buffer)
{
    while ((FRAME_CONTROL & 1) != buffer)
        ;
}

void                    slave_main(void)
{
    unsigned short      done = 0;
    unsigned short      buffer = 0;
    vec3                to_eye;
    mat                 view;

    purge_cache();
    REG16(COMM_DONE) = 0;
    for (;;)
    {
        while (read_comm(COMM_ORDER) == done)
            ;
        purge_cache();
        if (done % 2 + 1 == STAGE_SCENERY)
        {
            wait_flip(buffer);              // 表示中の画面には描かない
            buffer ^= 1;
            camera_matrix(&view, &to_eye);
            draw_floor(&view);
            draw_shadow(&view);
            if (view_scene.wind_level > FXC(0.01))
                draw_arrow(&view);
            draw_hud();
        }
        else
            draw_hero(hero_top, render_split);
        REG16(COMM_DONE) = ++done;
    }
}

void                    render_init(void)
{
    int                 n;
    int                 i;

    ADAPTER_CONTROL = 0x8000;               // 32X の VDP を SH-2 側で使う
    while (!(ADAPTER_CONTROL & 0x8000))
        ;
    for (i = 0x20004014; i <= 0x2000401c; i += 2)       // 割り込み要因をすべて消す
    {
        REG16(i) = 0;
        REG16(i) = 0;
    }
    BITMAP_MODE = 0;                        // 準備中は画面を消す
    SCREEN_SHIFT = 0;
    while (!(FRAME_CONTROL & 0x2000))       // パレットに書けるまで待つ
        ;
    PALETTE[0] = 0;
    PALETTE[COLOR_TEXT] = RGB555(31, 31, 31);
    PALETTE[COLOR_SHADOW] = RGB555(8, 9, 10);
    PALETTE[COLOR_ARROW] = RGB555(29, 30, 31);
    for (i = 0; i < 16; ++i)
    {
        PALETTE[COLOR_FLOOR + i] = RGB555(18 - i * 5 / 16, 19 - i * 5 / 16, 20 - i * 5 / 16);
        PALETTE[COLOR_LINE + i] = RGB555(18 - i * 9 / 16, 19 - i * 9 / 16, 20 - i * 9 / 16);
    }
    for (i = HERO_PALETTE_FIRST; i < 256; ++i)
        PALETTE[i] = hero_palette[i - HERO_PALETTE_FIRST];
    for (n = 0; n < 2; ++n)
    {
        shown = (unsigned short)n;
        FRAME_CONTROL = shown;              // 画面を消しているので、すぐに切り替わる
        wait_flip(shown);
        for (i = 0; i < 256; ++i)
            ((volatile unsigned short *)FRAME_BUFFER)[i] = (unsigned short)(256 + (i < SCREEN_HEIGHT ? i : 0) * (SCREEN_WIDTH / 2));
        clear_screen(CENTER_Y);
    }
    request_flip();
    wait_flip(shown);
    BITMAP_MODE = 1;                        // 256 色、224 ライン
}

pose                    *render_begin(void)
{
    view_scene.current ^= 1;
    allow_next_stage();                     // STAGE_SCENERY
    return (&view_scene.poses[view_scene.current]);
}

int                     render_end(void)
{
    vec3                to_eye;
    mat                 view;
    int                 triangles;

    camera_matrix(&view, &to_eye);
    transform_hero(&view, to_eye);
    triangles = sort_hero();
    render_split = hero_top + ((hero_bottom - hero_top) * split_ratio >> 8);

    while (!slave_finished(stage))          // 影の上に勇者を描くので、影が終わるまで待つ
        ;
    allow_next_stage();                     // STAGE_HERO
    draw_hero(render_split, hero_bottom);
    split_ratio = fx_clamp(split_ratio + (slave_finished(stage) ? 3 : -3), 32, 224);
    while (!slave_finished(stage))
        ;
    request_flip();
    return (triangles);
}
