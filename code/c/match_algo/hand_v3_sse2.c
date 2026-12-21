/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common.h"

#include <string.h>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

#define ZQ_OK 0

#define ZQ_E_DISSECT_INVALID    (-12001) /* 参数无效 */
#define ZQ_E_DISSECT_INCOMPLETE (-12002) /* 数据不足，需更多字节 */

/* 找 \r\n，返回指向 \r 的指针；未找到返回 end */
static const char *find_crlf(const char *p, const char *end) {
    const char *r = memchr(p, '\r', (size_t)(end - p));
    while (r != NULL) {
        if (r + 1 < end && r[1] == '\n') {
            return r;
        }
        r = memchr(r + 1, '\r', (size_t)(end - r - 1));
    }
    return end;
}

/* 去首尾空白，原地收缩指针与长度 */
static void trim(const char **pp, size_t *plen) {
    const char *s = *pp;
    size_t n = *plen;
    while (n > 0 && (s[0] == ' ' || s[0] == '\t')) {
        s++;
        n--;
    }
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) {
        n--;
    }
    *pp = s;
    *plen = n;
}

#if defined(__SSE2__)
/* 一次 SIMD 扫描同时找 ':' 和 '\r'，返回行尾 \r；找到冒号时写入 colon_out */
static const char *find_line_sse2(const char *p, const char *end, const char **colon_out) {
    const __m128i v_colon = _mm_set1_epi8(':');
    const __m128i v_cr = _mm_set1_epi8('\r');
    const char *colon = NULL;

    while (end - p >= 16) {
        __m128i v = _mm_loadu_si128((const __m128i *)p);
        unsigned mask = (unsigned)_mm_movemask_epi8(
            _mm_or_si128(_mm_cmpeq_epi8(v, v_colon),
                         _mm_cmpeq_epi8(v, v_cr)));
        while (mask) {
            int k = __builtin_ctz(mask);
            const char *q = p + k;
            if (*q == '\r') {
                if (q + 1 >= end || q[1] != '\n')
                    return NULL;
                *colon_out = colon;
                return q;
            }
            if (colon == NULL)
                colon = q;
            mask &= mask - 1;
        }
        p += 16;
    }
    while (p < end) {
        if (*p == '\r') {
            if (p + 1 >= end || p[1] != '\n')
                return NULL;
            *colon_out = colon;
            return p;
        }
        if (*p == ':' && colon == NULL)
            colon = p;
        p++;
    }
    return NULL;
}
#endif

/* 纯解析逻辑：从字节缓冲解析一条 HTTP 消息头 */
static int http_parse(const char *data, size_t len, field_info_t *out) {
    const char *end = data + len;

    /* 起始行 */
    const char *line_end = find_crlf(data, end);
    if (line_end >= end) {
        return ZQ_E_DISSECT_INCOMPLETE;
    }
    if (line_end == data) {
        return ZQ_E_DISSECT_INVALID;
    }

    out->pos[0] = data;
    out->len[0] = line_end - data;

    /* 头字段：逐行解析 */
    const char *p = line_end + 2;
    while (p < end) {
        const char *colon = NULL;
        const char *crlf = find_line_sse2(p, end, &colon);
        if (crlf == NULL) {
            return ZQ_E_DISSECT_INCOMPLETE;
        }
        if (crlf == p) {
            /* 空行就是 header 结束 */
            return ZQ_OK;
        }
        if (colon != NULL) {
            int fid;
            const char *name = p;
            size_t name_len = (size_t)(colon - p);
            const char *val = colon + 1;
            size_t val_len = (size_t)(crlf - val);
            trim(&name, &name_len);
            trim(&val, &val_len);

            fid = match_header(name, name_len);
            if (fid >= 0) {
                out->pos[fid] = val;
                out->len[fid] = val_len;
            }
        }
        p = crlf + 2;
    }

    return ZQ_E_DISSECT_INCOMPLETE;
}

static int init() { return 0; }

static int run(const char *data, size_t data_len, uint32_t N, field_info_t *field_info) {
    uint32_t i;

    for (i = 0; i < N; i++) {
        reset_field_infos(field_info);
        http_parse(data, data_len, field_info);
#ifdef DEBUG
        print_field_infos(field_info);
#endif
    }

    return 0;
}

match_algo_t handv3_algo = {
    .name = "handv3",
    .init = init,
    .run = run,
};
