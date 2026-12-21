#ifndef __HSBENCH_COMMON_H__
#define __HSBENCH_COMMON_H__

#include <stddef.h>
#include <stdint.h>

#include <hs.h>

typedef struct ptn_ctx {
    char **exps;       /* 规则表达式数组（字符串由本结构持有） */
    uint32_t *ids;     /* 每条规则的 id */
    uint32_t *flags;   /* 每条规则的 HS_FLAG_*（当前规则文件没有 flags 列，统一为 0） */
    uint32_t count;    /* 已加载规则数 */
    uint32_t cap;      /* 数组容量 */
} ptn_ctx_t;

typedef struct match_ctx {
    char *data;
    size_t data_len;
    uint32_t match_count;
} match_ctx_t;

void *zq_alloc(size_t size);
void zq_free(void *ptr);

#endif
