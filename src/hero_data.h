/* hero_data.h - 変換済みの勇者データの形 (hero_data.c は tools/convert.py が作る) */
#ifndef HERO_DATA_H
# define HERO_DATA_H
# include "fx.h"

# define HERO_BONES         (35)
# define HERO_PALETTE_FIRST (48)        // 画面のパレットのうち、勇者が使う最初の番号

/** SDRAM (256KB) に置かず、カートリッジから直接読むデータ */
# ifdef __sh__
#  define ROM_DATA          __attribute__((section(".romdata")))
# else
#  define ROM_DATA
# endif

/** ボーン 1 本の影響。p = ボーンから見た位置 x 重み なので、行列との内積を足すだけで変形できる */
typedef struct { fx x, y, z, weight; }                              mesh_influence;
typedef struct
{
    vec3                    normal;     // bone[0] から見た法線
    unsigned char           count;      // 影響するボーンの数 (1〜3)
    unsigned char           bone[3];
}                           mesh_vertex;
/** v: 左上、右上、右下、左下。三角形は、左上、右上、左下、左下 */
typedef struct
{
    unsigned short          v[4];
    int                     texel;      // hero_texels[] の中の左上
    unsigned char           width;
    unsigned char           height;
}                           mesh_quad;
typedef struct
{
    int                     vertex_count;
    int                     quad_count;
    int                     triangle_count;
    int                     lining_count;   // 先頭からこの数だけは、マントの裏地
    const mesh_vertex       *vertices;
    const mesh_influence    *influences;    // 頂点の順に count 個ずつ並ぶ
    const mesh_quad         *quads;
}                           mesh;

typedef struct
{
    char                    name[16];
    int                     parent;         // 親は必ず自分より前にある
    vec3                    offset;         // 親から見た位置
    mat                     inverse_bind;
}                           model_bone;

typedef struct { short x, y, z, w; }                                quat16;     // 32767 = 1.0
typedef struct { vec3 hip; quat16 rot[HERO_BONES]; }                model_frame;
typedef struct { int frame_count; const model_frame *frames; }      model_clip;     // 24fps

extern const mesh           hero_mesh;
extern const mesh           shadow_mesh;    // 影専用の、さらに粗いモデル
extern const unsigned char  hero_texels[];              // 幅 256。値はテクスチャの色番号
extern const unsigned char  hero_shades[16 * 256];      // [明るさ][テクスチャの色番号 ^ 128] → 画面のパレット番号
extern const unsigned short hero_palette[256 - HERO_PALETTE_FIRST];
extern const model_bone     hero_bones[HERO_BONES];
extern const model_clip     hero_clips[];

#endif
