#include "common.h"

static hs_database_t *g_anchorDb = NULL;
static hs_scratch_t *g_scratch = NULL;

typedef struct match_ctx {
    field_info_t *field_info;
    const char *data;
    uint32_t data_len;
    int fid;
    // int isHttp;
    // size_t splitOffset;
} match_ctx_t;

enum PatternType { PTN_ANCHOR, PTN_NEWLINE, PTN_HTTPEND };

typedef struct field_ptn {
    const char *regex;
    int type;
    int fid;
} field_ptn_t;

static const field_ptn_t HTTPANCHOR_PATTERNS[] = {
    {HTTP_USERAGENT_STR,     PTN_ANCHOR,  1 },
    {HTTP_CONTENTTYPE_STR,   PTN_ANCHOR,  2 },
    {HTTP_HOST_STR,          PTN_ANCHOR,  4 },
    {HTTP_REFERER_STR,       PTN_ANCHOR,  7 },
    {HTTP_SERVER_STR,        PTN_ANCHOR,  8 },
    {HTTP_COOKIE_STR,        PTN_ANCHOR,  9 },
    {HTTP_CONTENTLENGTH_STR, PTN_ANCHOR,  10},
    {HTTP_CONNECTION_STR,    PTN_ANCHOR,  11},
    {HTTP_NEWLINE,           PTN_NEWLINE, -1},
    {HTTP_HTTPEND_STR,       PTN_HTTPEND, -1}
};

static hs_database_t *compile_field_db(void) {
    hs_database_t *db = NULL;
    hs_compile_error_t *hs_err;
    uint32_t i, n;
    const char *exps[16];
    uint32_t flags[16];
    uint32_t ids[16];
    int ret;

    n = sizeof(HTTPANCHOR_PATTERNS) / sizeof(HTTPANCHOR_PATTERNS[0]);

    for (i = 0; i < n; i++) {
        exps[i] = HTTPANCHOR_PATTERNS[i].regex;
#ifdef DEBUG
        printf("compile anchor: %s\n", exps[i]);
#endif
        flags[i] = HS_FLAG_CASELESS | HS_FLAG_DOTALL;
        ids[i] = i;
    }

    ret = hs_compile_multi(exps, flags, ids, n, HS_MODE_BLOCK, NULL, &db, &hs_err);
    if (ret != HS_SUCCESS) {
        if (hs_err->expression < 0)
            fprintf(stderr, "compile httpAnchorDb failed: %s\n", hs_err->message);
        else
            fprintf(stderr,
                    "compile httpAnchorDb failed: pattern %s with error %s\n",
                    exps[hs_err->expression],
                    hs_err->message);
        hs_free_compile_error(hs_err);
        return NULL;
    }

    return db;
}

static int http_cb(unsigned int id, unsigned long long from, unsigned long long to,
                   unsigned int flags, void *ctx) {
    match_ctx_t *p = (match_ctx_t *)ctx;
    field_info_t *http = p->field_info;
    const field_ptn_t *ptn = &HTTPANCHOR_PATTERNS[id];

    (void)from;
    (void)flags;

#ifdef DEBUG
    printf("anchorCallback: match %s\n", ptn->regex);
#else
    (void)id;
#endif

    if (likely(ptn->type == PTN_ANCHOR)) {
        // while (to < (p->data_len - 1)) {
        //     if (*(p->data + to) != 0x20)
        //         break;
        //     to++;
        // }
        if (to < p->data_len - 1) {
            p->fid = ptn->fid;
            http->len[p->fid] = 0;
            http->pos[p->fid] = (char *)p->data + to;
        } else
            return 1;
    } else if (ptn->type == PTN_NEWLINE) {
        if (p->fid == 0) {
            // http->len[p->fid] =
            //     (to > p->splitOffset + 10) ? (to - p->splitOffset - 10) : 0;
            // if ((http->len[p->fid] > 0) &&
            //     (' ' == *(http->pos[p->fid] + http->len[p->fid] - 1)))
            //     http->len[p->fid]--;
            http->len[0] = to - 2;
        } else if (p->fid != -1) {
            // http->len[p->fid] = p->data + to - 1 - http->pos[p->fid];
            // if ((http->len[p->fid] > 0) &&
            //     ('\r' ==
            //      *(http->pos[p->fid] + http->len[p->fid] - 1)))
            //     http->len[p->fid]--;
            http->len[p->fid] = p->data + to - http->pos[p->fid] - 2;
        }
        p->fid = -1;
    } else if (ptn->type == PTN_HTTPEND) {
        http->pos[HTTP_HTTPEND_ID] = p->data + to;
        http->len[HTTP_HTTPEND_ID] = p->data_len - to;
        p->fid = -1;
        return 1;
    }

    return 0;
}

static int parse(const char *data, uint32_t data_len, field_info_t *field_info) {
    int ret;
    match_ctx_t ctx;

    ctx.data = data;
    ctx.data_len = data_len;
    ctx.field_info = field_info;
    // ctx.isHttp = 1;

    ctx.fid = 0;
    field_info->pos[0] = data;

    ret = hs_scan(g_anchorDb, data, data_len, 0, g_scratch, http_cb, &ctx);
    if (ret != HS_SUCCESS && ret != HS_SCAN_TERMINATED)
        return ret;

    return ret;
}

static int init() {
    int ret;

    g_anchorDb = compile_field_db();
    if (g_anchorDb == NULL)
        goto fail;
    ret = hs_alloc_scratch(g_anchorDb, &g_scratch);
    if (ret != HS_SUCCESS)
        goto fail;

    return 0;

fail:
    return -1;
}

static int run(const char *data, size_t data_len, uint32_t N, field_info_t *field_info) {
    uint32_t i;
    // uint64_t start, stop, total = 0;

    // start = rte_rdtsc();
    for (i = 0; i < N; i++) {
        reset_field_infos(field_info);
        parse(data, data_len, field_info);
#ifdef DEBUG
        print_field_infos(field_info);
#endif
    }
    // stop = rte_rdtsc();

    // printf(FMT64 " cycles\n", stop - start);

    return 0;
}

match_algo_t mpm_algo = {
    .name = "mpm",
    .init = init,
    .run = run,
};
