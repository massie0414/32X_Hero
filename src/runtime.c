/* runtime.c - 標準ライブラリーをリンクしないので、コンパイラーが暗黙に呼ぶ関数だけを用意する */
#include <stddef.h>

/* ループを memcpy 自身の呼び出しに戻されないようにする */
#define NO_LOOP_TO_CALL     __attribute__((optimize("no-tree-loop-distribute-patterns")))

NO_LOOP_TO_CALL void        *memcpy(void * const to, const void * const from, size_t size)
{
    unsigned char           *d = to;
    const unsigned char     *s = from;

    if ((((unsigned int)d | (unsigned int)s) & 3) == 0)
        for (; size >= 4; size -= 4, d += 4, s += 4)
            *(unsigned int *)d = *(const unsigned int *)s;
    while (size--)
        *d++ = *s++;
    return (to);
}

NO_LOOP_TO_CALL void        *memset(void * const to, const int value, size_t size)
{
    unsigned char           *d = to;

    while (size--)
        *d++ = (unsigned char)value;
    return (to);
}
