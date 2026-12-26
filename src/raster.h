/* raster.h - 三角形の塗りつぶし */
#ifndef RASTER_H
# define RASTER_H
# include "fx.h"

/** 画面に投影した頂点。x, y は 1/16 ピクセル単位、shade は明るさ (0〜15.99 の 256 倍) */
typedef struct
{
    fx              z;
    short           x;
    short           y;
    short           shade;
}                   screen_vertex;

/** テクスチャの位置 (テクセルの 256 倍) */
typedef struct { int u, v; }    texcoord;

/** テクスチャ + グーロー。画面の top 行目から bottom 行目の手前までだけを描く */
void                draw_textured(const screen_vertex * const a, const screen_vertex * const b, const screen_vertex * const c,
                                  const texcoord ta, const texcoord tb, const texcoord tc,
                                  const unsigned char * const texels, const int top, const int bottom);
/** 1 色 */
void                draw_flat(const screen_vertex * const a, const screen_vertex * const b, const screen_vertex * const c, const int color);

#endif
