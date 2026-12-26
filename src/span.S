/*
 * span.S - テクスチャ付き三角形の行ループ (描画時間の大半がここなので、アセンブリで書く)
 *
 *   void textured_rows(triangle_rows *r)    構造体の並びは raster.c と同じ
 *
 * テクスチャの位置は 1 つのレジスターに詰める。
 *   P = [V の整数 8bit][V の小数 8bit][U の整数 8bit][U の小数 8bit]
 * 足し算 1 回で U と V が同時に進む。番地は V の整数 * 256 + U の整数 (テクスチャの幅は 256)。
 */
#define LEFT        0
#define LEFT_STEP   4
#define RIGHT       8
#define RIGHT_STEP  12
#define ROW         16
#define COUNT       20
#define UV          24
#define UV_DY       28
#define UV_DX       32
#define SHADE       36
#define SHADE_DY    40
#define SHADE_DX    44
#define TEXELS      48

    .section .text
    .align 4
    .global _textured_rows
_textured_rows:
    mov.l r8,@-r15
    mov.l r9,@-r15
    mov.l r10,@-r15
    mov.l r11,@-r15
    mov.l r12,@-r15
    mov.l r13,@-r15
    mov.l r14,@-r15
    mov r4,r14
    mov.l @(LEFT,r14),r9
    mov.l @(RIGHT,r14),r10
    mov.l @(ROW,r14),r11
    mov.l @(COUNT,r14),r12
    mov.l @(UV_DX,r14),r5
    mov.l @(UV,r14),r4
    mov.l @(TEXELS,r14),r7
    mov.w v_mask,r6
    mov.w screen_width,r13

next_row:
    swap.w r9,r1
    exts.w r1,r1                /* r1 = 左端 */
    swap.w r10,r2
    cmp/pz r1
    bt/s 1f
    exts.w r2,r2                /* r2 = 右端 (この手前まで) */
    mov #0,r1
1:  cmp/gt r13,r2
    bf 2f
    mov r13,r2
2:  sub r1,r2                   /* r2 = ピクセル数 */
    cmp/pl r2
    bf row_done

    /* 明るさは区間の中央の値で代表する */
    mov r2,r0
    mov.l @(SHADE_DX,r14),r3
    shlr r0
    add r1,r0
    mul.l r3,r0
    mov.l @(SHADE,r14),r8
    mov.w shade_mask,r3
    sts macl,r0
    mul.l r5,r1
    add r0,r8
    mov.l shades,r0
    and r3,r8
    add r0,r8                   /* r8 = この明るさの色の表 */
    sts macl,r3
    add r11,r1                  /* r1 = 書き込み先 */
    add r4,r3                   /* r3 = P */

    .align 2
pixel:
    swap.b r3,r12
    mov r3,r0
    shlr16 r0
    extu.b r12,r12
    and r6,r0
    add r5,r3
    or r12,r0
    mov.b @(r0,r7),r0
    dt r2
    mov.b @(r0,r8),r0
    mov.b r0,@r1
    bf/s pixel
    add #1,r1

row_done:
    mov.l @(LEFT_STEP,r14),r0
    mov.l @(RIGHT_STEP,r14),r1
    add r0,r9
    add r1,r10
    mov.l @(UV_DY,r14),r2
    mov.l @(SHADE,r14),r0
    mov.l @(SHADE_DY,r14),r1
    add r2,r4
    add r1,r0
    mov.l r0,@(SHADE,r14)
    mov.l @(COUNT,r14),r12
    add r13,r11
    dt r12
    bf/s next_row
    mov.l r12,@(COUNT,r14)

    mov.l r4,@(UV,r14)
    mov.l r9,@(LEFT,r14)
    mov.l r10,@(RIGHT,r14)
    mov.l r11,@(ROW,r14)
    mov.l @r15+,r14
    mov.l @r15+,r13
    mov.l @r15+,r12
    mov.l @r15+,r11
    mov.l @r15+,r10
    mov.l @r15+,r9
    rts
    mov.l @r15+,r8

screen_width: .word 320
shade_mask: .word 0x0f00
v_mask: .word 0xff00         /* 符号が付くが、shlr16 の後なので上位は 0 */
    .align 2
shades: .long _hero_shades + 128
