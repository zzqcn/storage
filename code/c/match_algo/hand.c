/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common.h"

#include <string.h>
#include <ctype.h>

#define ZQ_OK 0

#define ZQ_E_DISSECT_INVALID    (-12001) /* 参数无效 */
#define ZQ_E_DISSECT_INCOMPLETE (-12002) /* 数据不足，需更多字节 */

/* 大小写不敏感比较（已知名全小写）；相等返回 0 */
static int case_eq(const char *a, size_t alen, const char *b) {
    size_t blen = strlen(b);
    if (alen != blen) {
        return 1;
    }
    for (size_t i = 0; i < alen; i++) {
        char c = a[i];
        if (c >= 'A' && c <= 'Z') {
            c = (c + 32);
        }
        if (c != b[i]) {
            return 1;
        }
    }
    return 0;
}

/* 找 \r\n，返回指向 \r 的指针；未找到返回 end */
static const char *find_crlf(const char *p, const char *end) {
    while (p + 1 < end) {
        if (p[0] == '\r' && p[1] == '\n') {
            return p;
        }
        p++;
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

#if 0
/* 解析起始行（请求或响应） */
static void parse_start_line(const uint8_t *line, size_t line_len, field_info_t *out) {
    const uint8_t *end = line + line_len;
    const uint8_t *tok[3];
    size_t tok_len[3];
    int n = 0;

    const uint8_t *p = line;
    while (p < end && n < 3) {
        while (p < end && *p == ' ') {
            p++;
        }
        const uint8_t *s = p;
        while (p < end && *p != ' ') {
            p++;
        }
        if (p > s) {
            tok[n] = s;
            tok_len[n] = (size_t)(p - s);
            n++;
        }
    }

    if (n >= 1 && line_len >= 5 && line[0] == 'H' && line[1] == 'T' && line[2] == 'T' &&
        line[3] == 'P' && line[4] == '/') {
        /* 响应：HTTP/1.1 200 OK */
        out->is_response = 1;
        out->version = tok[0];
        out->version_len = tok_len[0];
        if (n >= 2) {
            uint16_t code = 0;
            for (size_t i = 0; i < tok_len[1]; i++) {
                uint8_t c = tok[1][i];
                if (c < '0' || c > '9') {
                    break;
                }
                code = (uint16_t)(code * 10u + (uint16_t)(c - '0'));
            }
            out->status_code = code;
        }
    } else if (n >= 3) {
        /* 请求：METHOD URI VERSION */
        out->is_response = 0;
        out->method = tok[0];
        out->method_len = tok_len[0];
        out->uri = tok[1];
        out->uri_len = tok_len[1];
        out->version = tok[2];
        out->version_len = tok_len[2];
    }
}
#endif

/* 纯解析逻辑：从字节缓冲解析一条 HTTP 消息头 */
static int http_parse(const char *data, size_t len, field_info_t *out) {
    const char *end = data + len;

    /* 找 header 结束标记 \r\n\r\n */
    const char *hdr_end = NULL;
    for (const char *p = data; p + 3 < end; p++) {
        if (p[0] == '\r' && p[1] == '\n' && p[2] == '\r' && p[3] == '\n') {
            hdr_end = p;
            break;
        }
    }
    if (hdr_end == NULL) {
        return ZQ_E_DISSECT_INCOMPLETE;
    }

    // PERF: 每次解析memset 104个字节
    // memset(out, 0, sizeof(*out));

    /* 起始行 */
    const char *line_end = find_crlf(data, end);
    if (line_end >= hdr_end) {
        return ZQ_E_DISSECT_INVALID;
    }
    // parse_start_line(data, (size_t)(line_end - data), out);

    out->pos[0] = data;
    out->len[0] = line_end - data;

    /* 头字段：逐行解析 */
    const char *p = line_end + 2;
    while (p < hdr_end) {
        const char *crlf = find_crlf(p, hdr_end + 2);
        if (crlf >= hdr_end + 2) {
            break;
        }
        const char *colon = memchr(p, ':', (size_t)(crlf - p));
        if (colon != NULL) {
            const char *name = p;
            size_t name_len = (size_t)(colon - p);
            const char *val = colon + 1;
            size_t val_len = (size_t)(crlf - val);
            trim(&name, &name_len);
            trim(&val, &val_len);

            // if (0 == out->len[HTTP_HOST_ID] && case_eq(name, name_len, "host") == 0) {
            //     out->pos[HTTP_HOST_ID] = val;
            //     out->len[HTTP_HOST_ID] = val_len;
            // } else if (0 == out->len[HTTP_USERAGENT_ID] &&
            //            case_eq(name, name_len, "user-agent") == 0) {
            //     out->pos[HTTP_USERAGENT_ID] = val;
            //     out->len[HTTP_USERAGENT_ID] = val_len;
            // }

            switch (tolower(name[0])) {
            case 'h':
                if (name_len == 4 && case_eq(name, name_len, "host") == 0) {
                    out->pos[HTTP_HOST_ID] = val;
                    out->len[HTTP_HOST_ID] = val_len;
                }
                break;
            case 'u':
                if (name_len == 10 && case_eq(name, name_len, "user-agent") == 0) {
                    out->pos[HTTP_USERAGENT_ID] = val;
                    out->len[HTTP_USERAGENT_ID] = val_len;
                }
                break;
            case 'c':
                if (name_len == 12 && case_eq(name, name_len, "content-type") == 0) {
                    out->pos[HTTP_CONTENTTYPE_ID] = val;
                    out->len[HTTP_CONTENTTYPE_ID] = val_len;
                }
                if (name_len == 14 && case_eq(name, name_len, "content-length") == 0) {
                    out->pos[HTTP_CONTENTLENGTH_ID] = val;
                    out->len[HTTP_CONTENTLENGTH_ID] = val_len;
                }
                if (name_len == 6 && case_eq(name, name_len, "cookie") == 0) {
                    out->pos[HTTP_COOKIE_ID] = val;
                    out->len[HTTP_COOKIE_ID] = val_len;
                }
                if (name_len == 10 && case_eq(name, name_len, "connection") == 0) {
                    out->pos[HTTP_CONNECTION_ID] = val;
                    out->len[HTTP_CONNECTION_ID] = val_len;
                }
                break;
            case 'r':
                if (name_len == 7 && case_eq(name, name_len, "referer") == 0) {
                    out->pos[HTTP_REFERER_ID] = val;
                    out->len[HTTP_REFERER_ID] = val_len;
                }
                break;
            case 's':
                if (name_len == 6 && case_eq(name, name_len, "server") == 0) {
                    out->pos[HTTP_SERVER_ID] = val;
                    out->len[HTTP_SERVER_ID] = val_len;
                }
                break;
                /* ... */
            }
        }
        p = crlf + 2;
    }

    // out->header_len = (size_t)(hdr_end + 4 - data);
    return ZQ_OK;
}

static int init() { return 0; }

static int run(const char *data, size_t data_len, uint32_t N, field_info_t *field_info) {
    uint32_t i;
    // uint64_t start, stop, total = 0;

    // start = rte_rdtsc();
    for (i = 0; i < N; i++) {
        reset_field_infos(field_info);
        http_parse(data, data_len, field_info);
#ifdef DEBUG
        print_field_infos(field_info);
#endif
    }
    // stop = rte_rdtsc();

    // printf(FMT64 " cycles\n", stop - start);

    return 0;
}

match_algo_t hand_algo = {
    .name = "hand",
    .init = init,
    .run = run,
};
