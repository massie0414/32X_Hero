/* render.h - 1 画面の描画。マスターとスレーブの 2 基の SH-2 で分担する */
#ifndef RENDER_H
# define RENDER_H
# include "hero_data.h"

# define HUD_LINES          (4)
# define HUD_COLUMNS        (52)

typedef struct
{
    int             yaw;            // 1 周 = 65536
    int             pitch;
    fx              distance;       // m x UNIT
}                   camera;

/** 勇者の姿勢。スレーブが前の画面の姿勢で影を描く間に、マスターが次の姿勢を計算する */
typedef struct
{
    mat             bones[HERO_BONES];                  // 勇者から見た各ボーンの行列
    int             yaw;                                // 勇者の向き
}                   pose;

/** 1 画面に必要なもの。render_begin() から render_end() までは、変えてよいのは戻り値の姿勢だけ */
typedef struct
{
    camera          cam;
    vec3            position;                           // 床の模様をずらす量
    vec3            wind_dir;
    fx              wind_level;                         // 0〜1。0 なら矢印を出さない
    char            hud[HUD_LINES][HUD_COLUMNS + 1];
    pose            poses[2];
    int             current;                            // 今、計算しているほうの poses[]
}                   scene;

extern scene        view_scene;
extern int          render_split;       // 上下の分担の境目 (検証用)

void                render_init(void);
/** スレーブに背景と影を描き始めさせる。この間にマスターは、戻り値の姿勢を書き込む */
pose                *render_begin(void);
/** 勇者を描き、画面を切り替える。戻り値: 描いた三角形の数 */
int                 render_end(void);
/** スレーブの処理。戻らない */
void                slave_main(void);

#endif
