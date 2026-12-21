#ifndef __PARSER_COMMON_H__
#define __PARSER_COMMON_H__

#include <stdint.h>
#include <stdio.h>

#include <hs.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __APPLE__
#define FMT64 "%llu"
#else
#define FMT64 "%lu"
#endif

#ifndef likely
#define likely(x) __builtin_expect(!!(x), 1)
#endif /* likely */

#ifndef unlikely
#define unlikely(x) __builtin_expect(!!(x), 0)
#endif /* unlikely */

#define CACHE_LINE_SIZE 64

/** URI */
#define HTTP_URI_ID             0
/** User-Agent */
#define HTTP_USERAGENT_ID       1
/** Content-Type */
#define HTTP_CONTENTTYPE_ID     2
/** Host */
#define HTTP_HOST_ID            4
/** X-Online-Host */
#define HTTP_XONLINEHOST_ID     5
/** \r\n\r\n */
#define HTTP_HTTPEND_ID         6
/** Referer */
#define HTTP_REFERER_ID         7
/** Server */
#define HTTP_SERVER_ID          8
/** Cookie */
#define HTTP_COOKIE_ID          9
/** Content-Length */
#define HTTP_CONTENTLENGTH_ID   10
/** Connection */
#define HTTP_CONNECTION_ID      11
/** X-Requested-With */
#define HTTP_XREQWITH_ID        12
/** Transfer-Encoding */
#define HTTP_TRANSENCODE_ID     13
/** Content-Encoding */
#define HTTP_CONTENTENCODING_ID 14
#define HTTP_FIELD_MAX          16

#define HTTP_USERAGENT_STR       "User-Agent: "
#define HTTP_CONTENTTYPE_STR     "Content-Type: "
#define HTTP_HOST_STR            "Host: "
#define HTTP_XONLINEHOST_STR     "X-Online-Host: "
#define HTTP_HTTPEND_STR         "\\r\\n\\r\\n"
#define HTTP_REFERER_STR         "Referer: "
#define HTTP_SERVER_STR          "Server: "
#define HTTP_COOKIE_STR          "Cookie: "
#define HTTP_CONTENTLENGTH_STR   "Content-Length: "
#define HTTP_CONNECTION_STR      "Connection: "
#define HTTP_XREQWIDTH_STR       "X-Requested-With: "
#define HTTP_TRANSENCODE_STR     "Transfer-Encoding: "
#define HTTP_CONTENTENCODING_STR "Content-Encoding: "

#define HTTP_NEWLINE "\\n"

static const char *field_names[] = {
    "uri",               // 0
    "user-agent",        // 1
    "content-type",      // 2
    "-",                 // 3
    "host",              // 4
    "x-online-host",     // 5
    "END",               // 6
    "referer",           // 7
    "server",            // 8
    "cookie",            // 9
    "content-length",    // 10
    "connection",        // 11
    "x-requested-with",  // 12
    "transfer-encoding", // 13
    "content-encoding",  // 14
};

typedef struct field_info {
    int len[HTTP_FIELD_MAX];
    const char *pos[HTTP_FIELD_MAX];

    // int is_response;       /* 1=响应，0=请求 */
    // const uint8_t *method; /* 请求方法（GET/POST...） */
    // size_t method_len;
    // const uint8_t *uri; /* 请求 URI */
    // size_t uri_len;
    // const uint8_t *version; /* HTTP 版本（HTTP/1.1） */
    // size_t version_len;
    // uint16_t status_code; /* 响应状态码（响应时有效） */
    // size_t header_len;    /* 整段 header 字节数（供消费） */
} field_info_t;

void *zq_alloc(size_t size);
void zq_free(void *ptr);

/* 大小写不敏感比较（已知名全小写）；相等返回 0 */
static inline int name_eq(const char *a, size_t alen, const char *b, size_t blen) {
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

static inline int match_header(const char *name, size_t name_len) {
    switch (name_len) {
    case 4:
        if (0 == NAME_EQ(name, name_len, "host"))
            return HTTP_HOST_ID;
        break;
    case 6:
        if (0 == NAME_EQ(name, name_len, "server"))
            return HTTP_SERVER_ID;
        if (0 == NAME_EQ(name, name_len, "cookie"))
            return HTTP_COOKIE_ID;
        break;
    case 7:
        if (0 == NAME_EQ(name, name_len, "referer"))
            return HTTP_REFERER_ID;
        break;
    case 10:
        if (0 == NAME_EQ(name, name_len, "user-agent"))
            return HTTP_USERAGENT_ID;
        if (0 == NAME_EQ(name, name_len, "connection"))
            return HTTP_CONNECTION_ID;
        break;
    case 12:
        if (0 == NAME_EQ(name, name_len, "content-type"))
            return HTTP_CONTENTTYPE_ID;
        break;
    case 14:
        if (0 == NAME_EQ(name, name_len, "content-length"))
            return HTTP_CONTENTLENGTH_ID;
        break;
    default:
        break;
    }

    return -1;
}

/* 首字节 + 长度分派；返回 field id，未命中返回 -1 */
static inline int match_header2(const char *name, size_t name_len) {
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

static inline void reset_field_infos(field_info_t *p) {
    int i;
    for (i = 0; i < HTTP_FIELD_MAX; i++)
        p->len[i] = 0;
}

static inline void print_field_infos(field_info_t *p) {
    int i;
    for (i = 0; i < HTTP_FIELD_MAX; i++) {
        if (p->len[i] != 0)
            printf("%18s(%2u): '%.*s'\n", field_names[i], i, p->len[i], p->pos[i]);
    }
}

typedef struct parse_algo {
    const char *name;
    int (*init)(void);
    int (*run)(const char *data, size_t data_len, uint32_t N, field_info_t *field_info);
} parse_algo_t;

#ifdef __cplusplus
}
#endif

#endif