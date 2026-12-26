/* hardware.h - 32X のレジスターとフレームバッファー (0x2....... はキャッシュを通さないアドレス) */
#ifndef HARDWARE_H
# define HARDWARE_H
# include <stdbool.h>

# define REG8(A)            (*(volatile unsigned char *)(A))
# define REG16(A)           (*(volatile unsigned short *)(A))
# define REG32(A)           (*(volatile unsigned int *)(A))

# define ADAPTER_CONTROL    REG16(0x20004000)
# define MASTER_STATUS      REG32(0x20004020)   // COMM0-1: 起動時の "M_OK"
# define SLAVE_STATUS       REG32(0x20004024)   // COMM2-3: 起動時の "S_OK"
# define COMM_PAD           0x20004028          // COMM4: 68000 → SH-2 パッド (押すと 1)
# define COMM_VBLANK        0x2000402a          // COMM5: 68000 → SH-2 VBlank の回数
# define COMM_ORDER         0x2000402c          // COMM6: マスター → スレーブ。ここまで進めてよい段階の番号
# define COMM_DONE          0x2000402e          // COMM7: スレーブ → マスター。終わった段階の番号
# define BITMAP_MODE        REG16(0x20004100)
# define SCREEN_SHIFT       REG16(0x20004102)
# define FRAME_CONTROL      REG16(0x2000410a)
# define PALETTE            ((volatile unsigned short *)0x20004200)
# define FRAME_BUFFER       0x24000000

# define SCREEN_WIDTH       (320)
# define SCREEN_HEIGHT      (224)
# define RGB555(R, G, B)    ((unsigned short)((R) | (G) << 5 | (B) << 10))

enum { PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_B = 16, PAD_C = 32, PAD_A = 64, PAD_START = 128 };

/** 通信レジスターは、相手の書き込みと重なった読み出しが不定になるので、2 回続けて同じになるまで読む */
static inline unsigned short    read_comm(const unsigned int address)
{
    unsigned short              a = REG16(address);
    unsigned short              b;

    while ((b = REG16(address)) != a)
        a = b;
    return (a);
}

/** 2 基の SH-2 のキャッシュは、互いの書き込みに気付かない。相手が書いた SDRAM を読む前に、全体を捨てる。
**  書き込みはいつもメモリまで届く (ライトスルー) ので、捨てても自分の書いたものは失われない */
static inline void              purge_cache(void)
{
    REG8(0xfffffe92) = 0x11;
    __asm__ volatile ("" : : : "memory");
}

/** 8bit (256 色) の画面。先頭 512 バイトは、行ごとの開始位置の表 */
static inline unsigned char     *frame_row(const int y)
{
    return ((unsigned char *)(FRAME_BUFFER + 512) + y * SCREEN_WIDTH);
}

#endif
