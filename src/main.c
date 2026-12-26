/*
** main.c - スーパー32X 揺れもの (マント) サンプル
**
** 起動すると自動デモ。何か操作すると手動に切り替わる。
**   左 / 右 : 勇者の向き    下 : 一気に振り向く    上 : 歩く / 止まる
**   A : 手を振る    B : 風の強さ    START : 自動デモに戻る
**   C を押しながら  左 / 右 : カメラを回す   上 / 下 : 寄る / 引く   A : マントの物理 ON / OFF   B : 風の向き
**
** 座標系: X 左 (勇者から見て), Y 上, Z 勇者の正面。角度は 1 周 = 65536
*/
#include "anim.h"
#include "cape.h"
#include "hardware.h"
#include "render.h"

#define ANGLE(DEGREE)       ((int)((DEGREE) * 65536 / 360))
#define PER_SECOND(X)       ((X) / 60)              // 1/60 秒あたりの量
#define COUNT_OF(X)         ((int)(sizeof(X) / sizeof((X)[0])))
#define MAX_TICKS           (4)                     // 処理落ちしたときに 1 回で進める時間の上限

static const fx             wind_speeds[] = {0, METER(5), METER(11), METER(20)};
static const char *const    wind_names[] = {"OFF", "LOW", "MID", "HIGH"};
static const char *const    anim_names[] = {"IDLE", "WAVE", "WALK"};
static const camera         first_camera = {ANGLE(140), ANGLE(7), METER(4.1)};

/** 検証ツール (tools/smoke_picodrive.py) が、この名前と並びで読む */
struct
{
    int                     frames;                 // 描いた画面の数
    int                     fps;
    int                     clip;
    int                     wind;
    int                     wind_angle;
    int                     physics;
    int                     demo;
    int                     yaw;
    int                     camera_yaw;
    int                     distance;
    int                     triangles;
    int                     tail;                   // すその中央が、根元からどれだけ背中側にあるか (m x UNIT)
}                           app_state;

static animator             anim;
static cape                 cloth;
static int                  yaw;
static int                  target_yaw;
static int                  wind_angle;
static int                  wind;
static bool                 physics;
static bool                 demo;
static fx                   demo_time;
static unsigned int         demo_next;

static int                  approach(const int x, const int to, const int step)
{
    return (x + fx_clamp(to - x, -step, step));
}

static void                 set_physics(const bool on)
{
    physics = on;
    cape_reset(&cloth);
}

static void                 start_demo(void)
{
    demo = true;
    demo_time = 0;
    demo_next = 0;
    view_scene.cam = first_camera;
    wind = 0;
    wind_angle = yaw + ANGLE(180);      // 風は最初、正面から吹く
    set_physics(true);
    anim_play(&anim, ANIM_IDLE);
}

/** 自動デモ。マントの反応がわかる順に見せる */
static void                 update_demo(const int ticks)
{
    static const struct
    {
        int                 at;         // 秒
        int                 event;
    }                       script[] = {{3, 1}, {8, 2}, {11, 3}, {14, 3}, {17, 4}, {19, 5}, {22, 6}, {25, 6}, {28, 7}, {33, 8}, {36, 0}};

    view_scene.cam.yaw += ticks * PER_SECOND(ANGLE(12.6));
    demo_time += ticks * PER_SECOND(FX1);
    if (demo_time < script[demo_next].at * FX1)
        return;
    switch (script[demo_next++].event)
    {
        case 0: demo_time = 0; demo_next = 0; wind_angle = yaw + ANGLE(180); break;
        case 1: wind = 2; break;
        case 2: wind = 0; anim_play(&anim, ANIM_WALK); break;
        case 3: target_yaw += ANGLE(180); break;
        case 4: anim_play(&anim, ANIM_IDLE); break;
        case 5: wind = 3; anim_play(&anim, ANIM_WAVE); break;
        case 6: wind_angle += ANGLE(45); break;
        case 7: wind = 1; set_physics(false); break;    // 見比べ用
        case 8: wind = 0; set_physics(true); break;
    }
}

static void                 read_input(const int ticks)
{
    static unsigned short   last;
    const unsigned short    pad = read_comm(COMM_PAD);
    const unsigned short    pressed = pad & (unsigned short)~last;
    camera                  *cam = &view_scene.cam;

    last = pad;
    if (pressed & PAD_START)
    {
        start_demo();
        return;
    }
    if (demo)
    {
        if (!pressed)
            return;
        demo = false;
        if (!physics)
            set_physics(true);
    }

    if (pad & PAD_C)
    {
        if (pad & PAD_LEFT)
            cam->yaw -= ticks * PER_SECOND(ANGLE(120));
        if (pad & PAD_RIGHT)
            cam->yaw += ticks * PER_SECOND(ANGLE(120));
        if (pad & PAD_UP)
            cam->distance = fx_clamp(cam->distance - ticks * PER_SECOND(METER(2)), METER(1.5), METER(5.5));
        if (pad & PAD_DOWN)
            cam->distance = fx_clamp(cam->distance + ticks * PER_SECOND(METER(2)), METER(1.5), METER(5.5));
        if (pressed & PAD_A)
            set_physics(!physics);
        if (pressed & PAD_B)
            wind_angle += ANGLE(45);
        return;
    }
    if (pad & PAD_LEFT)
        target_yaw = yaw -= ticks * PER_SECOND(ANGLE(240));
    if (pad & PAD_RIGHT)
        target_yaw = yaw += ticks * PER_SECOND(ANGLE(240));
    if (pressed & PAD_DOWN)
        target_yaw += ANGLE(180);
    if (pressed & PAD_UP)
        anim_play(&anim, anim.clip == ANIM_WALK ? ANIM_IDLE : ANIM_WALK);
    if (pressed & PAD_A)
        anim_play(&anim, ANIM_WAVE);
    if (pressed & PAD_B)
        wind = (wind + 1) % COUNT_OF(wind_speeds);
}

/** 歩いた分だけ位置を進める */
static void                 move_hero(const int ticks)
{
    vec3                    *position = &view_scene.position;
    const fx                go = fx_mul(anim.walk, ticks * PER_SECOND(METER(1.1)));
    vec3                    d = {0, 0, 0};

    yaw = approach(yaw, target_yaw, ticks * PER_SECOND(ANGLE(540)));
    *position = v_mad(*position, v3(fx_sin(yaw), 0, fx_cos(yaw)), go);
    // 数字が大きくなりすぎないように戻す。床の線は 1m ごとなので、50m ずらしても見た目は同じ
    if (position->x > METER(50)) d.x = -METER(50);
    if (position->x < -METER(50)) d.x = METER(50);
    if (position->z > METER(50)) d.z = -METER(50);
    if (position->z < -METER(50)) d.z = METER(50);
    if (d.x || d.z)
    {
        cape_shift(&cloth, d);
        *position = v_add(*position, d);
    }
}

static void                 update_wind(const int ticks)
{
    cloth.wind_dir = v3(fx_sin(wind_angle), 0, fx_cos(wind_angle));
    cloth.wind_speed = approach(cloth.wind_speed, wind_speeds[wind], ticks * PER_SECOND(METER(14)));    // 風は少しずつ変わる
    view_scene.wind_dir = cloth.wind_dir;
    view_scene.wind_level = fx_div(cloth.wind_speed, wind_speeds[3]);
}

/** 姿勢とマントを計算する */
static void                 update_hero(const int ticks, pose * const out)
{
    mat                     root;

    anim_update(&anim, ticks * PER_SECOND(FX1));
    anim_bones(&anim, out->bones);
    out->yaw = yaw;
    if (physics)
    {
        m_yaw(&root, yaw, view_scene.position);
        cape_update(&cloth, ticks, out->bones, &root);
    }
}

static char                 *put_text(char *to, const char *text)
{
    while (*text)
        *to++ = *text++;
    *to = 0;
    return (to);
}

static char                 *put_number(char *to, int value)
{
    char                    digits[11];
    int                     i = 10;

    digits[10] = 0;
    do
        digits[--i] = (char)('0' + value % 10);
    while (value /= 10);
    return (put_text(to, digits + i));
}

/** 文字を用意する。描くのはスレーブ */
static void                 write_hud(const int triangles, const int fps)
{
    char                    *p;

    p = put_text(view_scene.hud[0], anim_names[anim.clip]);
    p = put_text(p, "  WIND:");
    p = put_text(p, wind_names[wind]);
    p = put_text(p, "  CAPE PHYSICS:");
    put_text(p, physics ? "ON" : "OFF");
    p = put_number(view_scene.hud[1], triangles);
    p = put_text(p, "/");
    p = put_number(p, hero_mesh.triangle_count);
    p = put_text(p, " POLYGONS  ");
    p = put_number(p, fps);
    put_text(p, " FPS");
    put_text(view_scene.hud[2], demo ? "AUTO DEMO" : "UP:WALK DOWN/LEFT/RIGHT:TURN A:WAVE B:WIND");
    put_text(view_scene.hud[3], demo ? "PRESS ANY BUTTON TO PLAY" : "C + LEFT/RIGHT/UP/DOWN:CAMERA A:PHYSICS B:WIND DIR");
}

static void                 publish_state(const int triangles, const int fps)
{
    const vec3              d = v_sub(cloth.col[1].pos[CAPE_ROWS], cloth.col[1].pos[0]);

    app_state.fps = fps;
    app_state.clip = anim.clip;
    app_state.wind = wind;
    app_state.wind_angle = wind_angle;
    app_state.physics = physics;
    app_state.demo = demo;
    app_state.yaw = yaw;
    app_state.camera_yaw = view_scene.cam.yaw;
    app_state.distance = view_scene.cam.distance;
    app_state.triangles = triangles;
    app_state.tail = -(fx_mul(d.x, fx_sin(yaw)) + fx_mul(d.z, fx_cos(yaw)));
    ++app_state.frames;
}

int                         main(void)
{
    unsigned short          last;
    unsigned short          fps_from;
    int                     fps = 0;
    int                     fps_frames = 0;
    int                     triangles = 0;

    while (MASTER_STATUS == 0x4d5f4f4b)     // 68000 側の準備を待つ
        ;
    REG16(COMM_ORDER) = 0;
    REG16(COMM_DONE) = 0xffff;
    render_init();
    SLAVE_STATUS = 0;                       // スレーブを slave_main() へ進める
    while (read_comm(COMM_DONE) != 0)
        ;

    // 68000 が最初にパッドを読むまで、COMM4 の中身は決まっていない
    last = read_comm(COMM_VBLANK);
    while ((unsigned short)(read_comm(COMM_VBLANK) - last) < 2)
        ;
    anim_init(&anim);
    cape_init(&cloth);
    start_demo();
    last = fps_from = read_comm(COMM_VBLANK);
    for (;;)
    {
        const unsigned short    now = read_comm(COMM_VBLANK);
        int                     ticks = (unsigned short)(now - last);   // 前の画面からの時間 (1/60 秒単位)

        last = now;
        if (ticks > MAX_TICKS)
            ticks = MAX_TICKS;
        if ((unsigned short)(now - fps_from) >= 60)
        {
            fps = (fps_frames * 60 + 30) / (unsigned short)(now - fps_from);
            fps_frames = 0;
            fps_from = now;
        }
        read_input(ticks);
        if (demo)
            update_demo(ticks);
        move_hero(ticks);
        update_wind(ticks);
        write_hud(triangles, fps);
        update_hero(ticks, render_begin());
        triangles = render_end();
        publish_state(triangles, fps);
        ++fps_frames;
    }
}
