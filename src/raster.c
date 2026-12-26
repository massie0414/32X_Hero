/*
** raster.c - 三角形の塗りつぶし
**
** 32X には図形を描くハードウェアがないので、SH-2 が 1 ピクセルずつフレームバッファーへ書く。
** 明るさをかけた色は表 (hero_shades) に用意してあるので、1 ピクセルにかけ算はいらない。
** テクスチャ付きの行ループは span.S にある。
*/
#include "hardware.h"
#include "raster.h"

#define ALWAYS_INLINE   static inline __attribute__((always_inline))
#define MIN_AREA        (33)    // これより小さい三角形 (約 0.06 ピクセル) は割り算があふれるので描かない

/** span.S と同じ並びにすること。X は 16.16 ピクセルで、切り上げ用の 0x7fff を足してある */
typedef struct
{
    int             left;
    int             left_step;
    int             right;
    int             right_step;
    unsigned char   *row;
    int             count;
    int             uv;                 // 画面の左端 (X = 0) でのテクスチャの位置。詰め方は span.S を参照
    int             uv_dy;
    int             uv_dx;
    int             shade;              // 8.8
    int             shade_dy;
    int             shade_dx;
    const unsigned char     *texels;
}                   triangle_rows;

typedef struct { int start, dx, dy; }   gradient;       // 8.8

void                textured_rows(triangle_rows * const r);

/** 上から順に並べる */
ALWAYS_INLINE void  sort_by_y(const screen_vertex ** const t, const screen_vertex ** const m, const screen_vertex ** const l)
{
    const screen_vertex *swap;

    if ((*m)->y < (*t)->y) { swap = *t; *t = *m; *m = swap; }
    if ((*l)->y < (*m)->y) { swap = *m; *m = *l; *l = swap; }
    if ((*m)->y < (*t)->y) { swap = *t; *t = *m; *m = swap; }
}

/** 値が三角形の上で直線的に変わるように、傾きと、行 y の左端での値を求める。inverse = 2^36 / 面積、va 〜 vc は 256 倍した値 */
ALWAYS_INLINE void  set_gradient(gradient * const g, const int bx, const int by, const int cx, const int cy, const int inverse,
                                 const int off_x, const int off_y, const int va, const int vb, const int vc)
{
    const int       p = vb - va;
    const int       q = vc - va;

    g->dx = (int)(((long long)(p * cy - q * by) * inverse + 0x80000000LL) >> 32);
    g->dy = (int)(((long long)(q * bx - p * cx) * inverse + 0x80000000LL) >> 32);
    // 整数と端数に分けてかけると、画面の外まで伸ばした値があふれても、三角形の中では正しい値に戻る
    g->start = va + (off_x >> 4) * g->dx + ((off_x & 15) * g->dx >> 4) + (off_y >> 4) * g->dy + ((off_y & 15) * g->dy >> 4);
}

void                draw_textured(const screen_vertex * const a, const screen_vertex * const b, const screen_vertex * const c,
                                  const texcoord ta, const texcoord tb, const texcoord tc,
                                  const unsigned char * const texels, const int top, const int bottom)
{
    const int               ax = a->x;
    const int               ay = a->y;
    const int               bx = b->x - ax;
    const int               by = b->y - ay;
    const int               cx = c->x - ax;
    const int               cy = c->y - ay;
    const int               area = bx * cy - cx * by;
    const screen_vertex     *t = a;
    const screen_vertex     *m = b;
    const screen_vertex     *l = c;
    triangle_rows           r;
    gradient                g;
    int                     inverse;
    int                     y;
    int                     middle;
    int                     end;
    int                     off_x;
    int                     off_y;
    int                     long_step;
    int                     step;
    int                     long_x;
    int                     long_is_left;

    if (area < MIN_AREA && area > -MIN_AREA)
        return;
    sort_by_y(&t, &m, &l);
    y = (t->y + 7) >> 4;                    // 中心が三角形に入る最初の行
    end = (l->y + 7) >> 4;
    if (y < top) y = top;
    if (end > bottom) end = bottom;
    if (y >= end)
        return;
    middle = (m->y + 7) >> 4;
    if (middle > end) middle = end;

    inverse = fx_div64(16, 0, area);
    off_x = 8 - ax;                         // ピクセルの中心で計算する
    off_y = y * 16 + 8 - ay;
    set_gradient(&g, bx, by, cx, cy, inverse, off_x, off_y, ta.v, tb.v, tc.v);
    r.uv = g.start << 16;
    r.uv_dx = g.dx << 16;
    r.uv_dy = g.dy << 16;
    set_gradient(&g, bx, by, cx, cy, inverse, off_x, off_y, ta.u, tb.u, tc.u);
    r.uv += g.start;
    r.uv_dx += g.dx;
    r.uv_dy += g.dy;
    set_gradient(&g, bx, by, cx, cy, inverse, off_x, off_y, a->shade, b->shade, c->shade);
    r.shade = g.start;
    r.shade_dx = g.dx;
    r.shade_dy = g.dy;
    r.texels = texels;
    r.row = frame_row(y);

    // 上から下までの長い辺と、中の頂点で折れる短い辺の間を塗る
    long_is_left = (l->x - t->x) * (m->y - t->y) < (m->x - t->x) * (l->y - t->y);
    long_step = fx_div(l->x - t->x, l->y - t->y);
    long_x = (t->x << 12) + ((y * 16 + 8 - t->y) * long_step >> 4) + 0x7fff;
    if (long_is_left)
    {
        r.left = long_x;
        r.left_step = long_step;
    }
    else
    {
        r.right = long_x;
        r.right_step = long_step;
    }
    if (y < middle)
    {
        step = fx_div(m->x - t->x, m->y - t->y);
        *(long_is_left ? &r.right : &r.left) = (t->x << 12) + ((y * 16 + 8 - t->y) * step >> 4) + 0x7fff;
        *(long_is_left ? &r.right_step : &r.left_step) = step;
        r.count = middle - y;
        textured_rows(&r);
        y = middle;
    }
    if (y < end)
    {
        step = fx_div(l->x - m->x, l->y - m->y);
        *(long_is_left ? &r.right : &r.left) = (m->x << 12) + ((y * 16 + 8 - m->y) * step >> 4) + 0x7fff;
        *(long_is_left ? &r.right_step : &r.left_step) = step;
        r.count = end - y;
        textured_rows(&r);
    }
}

ALWAYS_INLINE void  flat_span(unsigned char *to, int count, const unsigned int color)
{
    for (; count && ((int)to & 3); --count)
        *to++ = (unsigned char)color;
    for (; count >= 4; count -= 4, to += 4)
        *(unsigned int *)to = color;
    while (count--)
        *to++ = (unsigned char)color;
}

void                draw_flat(const screen_vertex * const a, const screen_vertex * const b, const screen_vertex * const c, const int color)
{
    const unsigned int      color4 = (unsigned int)color * 0x01010101u;
    const screen_vertex     *t = a;
    const screen_vertex     *m = b;
    const screen_vertex     *l = c;
    unsigned char           *row;
    int                     long_step;
    int                     long_x;
    int                     y;
    int                     end;
    int                     half;

    sort_by_y(&t, &m, &l);
    y = (t->y + 7) >> 4;
    end = (l->y + 7) >> 4;
    if (y < 0) y = 0;
    if (end > SCREEN_HEIGHT) end = SCREEN_HEIGHT;
    if (y >= end)
        return;
    long_step = fx_div(l->x - t->x, l->y - t->y);
    long_x = (t->x << 12) + ((y * 16 + 8 - t->y) * long_step >> 4) + 0x7fff;
    row = frame_row(y);
    for (half = 0; half < 2; ++half)
    {
        const screen_vertex * const from = half ? m : t;
        const screen_vertex * const to = half ? l : m;
        int                 stop = (to->y + 7) >> 4;
        int                 step;
        int                 x;

        if (stop > end) stop = end;
        if (y >= stop)
            continue;
        step = fx_div(to->x - from->x, to->y - from->y);
        x = (from->x << 12) + ((y * 16 + 8 - from->y) * step >> 4) + 0x7fff;
        for (; y < stop; ++y, row += SCREEN_WIDTH, long_x += long_step, x += step)
        {
            int             left = (long_x < x ? long_x : x) >> 16;
            int             right = (long_x < x ? x : long_x) >> 16;

            if (left < 0) left = 0;
            if (right > SCREEN_WIDTH) right = SCREEN_WIDTH;
            if (left < right)
                flat_span(row + left, right - left, color4);
        }
    }
}
