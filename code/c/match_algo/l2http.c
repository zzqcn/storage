/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "common.h"

#include "llhttp.h"

/* 用 llhttp 解析 HTTP 首部，提取与 hand.c / mpm.c 相同的字段 */

typedef struct {
    field_info_t *field_info;
    const char *name;
    size_t name_len;
} l2http_ctx_t;

static llhttp_t g_parser;
static llhttp_settings_t g_settings;
static l2http_ctx_t g_ctx;

/* 大小写不敏感比较（已知名全小写）；相等返回 0 */
static int name_eq(const char *a, size_t alen, const char *b, size_t blen) {
    size_t i;
    if (alen != blen)
        return 1;
    for (i = 0; i < alen; i++) {
        char c = a[i];
        if (c >= 'A' && c <= 'Z')
            c += 32;
        if (c != b[i])
            return 1;
    }
    return 0;
}
#define NAME_EQ(a, alen, str) name_eq((a), (alen), (str), sizeof(str) - 1)

/* 首字节 + 长度分派；返回 field id，未命中返回 -1 */
static int match_header(const char *name, size_t name_len) {
    int c0;
    if (name_len == 0)
        return -1;
    c0 = (unsigned char)name[0];
    if (c0 >= 'A' && c0 <= 'Z')
        c0 += 32;
    switch (c0) {
    case 'h':
        if (name_len == 4 && NAME_EQ(name, name_len, "host") == 0)
            return HTTP_HOST_ID;
        break;
    case 'u':
        if (name_len == 10 && NAME_EQ(name, name_len, "user-agent") == 0)
            return HTTP_USERAGENT_ID;
        break;
    case 'c':
        if (name_len == 12 && NAME_EQ(name, name_len, "content-type") == 0)
            return HTTP_CONTENTTYPE_ID;
        if (name_len == 14 && NAME_EQ(name, name_len, "content-length") == 0)
            return HTTP_CONTENTLENGTH_ID;
        if (name_len == 6 && NAME_EQ(name, name_len, "cookie") == 0)
            return HTTP_COOKIE_ID;
        if (name_len == 10 && NAME_EQ(name, name_len, "connection") == 0)
            return HTTP_CONNECTION_ID;
        break;
    case 'r':
        if (name_len == 7 && NAME_EQ(name, name_len, "referer") == 0)
            return HTTP_REFERER_ID;
        break;
    case 's':
        if (name_len == 6 && NAME_EQ(name, name_len, "server") == 0)
            return HTTP_SERVER_ID;
        break;
    default:
        break;
    }
    return -1;
}

static int on_url(llhttp_t *parser, const char *at, size_t length) {
    (void)parser;
    g_ctx.field_info->pos[HTTP_URI_ID] = at;
    g_ctx.field_info->len[HTTP_URI_ID] = (int)length;
    return 0;
}

static int on_header_field(llhttp_t *parser, const char *at, size_t length) {
    (void)parser;
    g_ctx.name = at;
    g_ctx.name_len = length;
    return 0;
}

static int on_header_value(llhttp_t *parser, const char *at, size_t length) {
    const char *v = at;
    size_t vl = length;
    int fid;

    (void)parser;

    /* 去首尾空白，与 hand.c 保持一致 */
    while (vl > 0 && (*v == ' ' || *v == '\t')) {
        v++;
        vl--;
    }
    while (vl > 0 && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) {
        vl--;
    }

    fid = match_header(g_ctx.name, g_ctx.name_len);
    if (fid >= 0) {
        g_ctx.field_info->pos[fid] = v;
        g_ctx.field_info->len[fid] = (int)vl;
    }
    return 0;
}

static int on_headers_complete(llhttp_t *parser) {
    (void)parser;
    /* 只看首部，暂停解析，不解析 body */
    return HPE_PAUSED;
}

static int init(void) {
    llhttp_settings_init(&g_settings);
    g_settings.on_url = on_url;
    g_settings.on_header_field = on_header_field;
    g_settings.on_header_value = on_header_value;
    g_settings.on_headers_complete = on_headers_complete;
    llhttp_init(&g_parser, HTTP_REQUEST, &g_settings);
    return 0;
}

static int run(const char *data, size_t data_len, uint32_t N, field_info_t *field_info) {
    uint32_t i;

    g_ctx.field_info = field_info;
    for (i = 0; i < N; i++) {
        reset_field_infos(field_info);
        llhttp_reset(&g_parser);
        llhttp_execute(&g_parser, data, data_len);
#ifdef DEBUG
        print_field_infos(field_info);
#endif
    }
    return 0;
}

match_algo_t l2http_algo = {
    .name = "l2http",
    .init = init,
    .run = run,
};
