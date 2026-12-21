#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static hs_database_t *g_database = NULL;
static hs_scratch_t *g_scratch = NULL;

#define DEFAULT_LOOP    10000
#define DEFAULT_WARMUP  1000
#define DEFAULT_SAMPLES 5

void *zq_alloc(size_t size) {
    /* 坑：aligned_alloc 要求 size 是 16 的整数倍，否则返回 NULL */
    size = (size + 15u) & ~(size_t)15u; /* 向上取整到 16 的倍数 */
    return aligned_alloc(16, size);
}

void zq_free(void *ptr) { free(ptr); }

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int match_cb(unsigned int id, unsigned long long from, unsigned long long to,
                    unsigned int flags, void *arg) {
    (void)id;
    (void)from;
    (void)to;
    (void)flags;

    match_ctx_t *ctx = arg;
    ctx->match_count++;

    return 0;
}

static void free_rules(ptn_ctx_t *ctx) {
    uint32_t i;

    if (ctx == NULL)
        return;
    for (i = 0; i < ctx->count; i++)
        zq_free(ctx->exps[i]);
    zq_free(ctx->exps);
    zq_free(ctx->ids);
    zq_free(ctx->flags);
    memset(ctx, 0, sizeof(*ctx));
}

static void free_data(match_ctx_t *ctx) {
    if (ctx == NULL)
        return;
    zq_free(ctx->data);
    ctx->data = NULL;
    ctx->data_len = 0;
    ctx->match_count = 0;
}

static char *copy_string(const char *s) {
    size_t n = strlen(s) + 1;
    char *copy = zq_alloc(n);

    if (copy != NULL)
        memcpy(copy, s, n);
    return copy;
}

static int reserve_rules(ptn_ctx_t *ctx, uint32_t need) {
    uint32_t cap;
    char **exps;
    uint32_t *ids;
    uint32_t *flags;

    if (need <= ctx->cap)
        return 0;

    cap = ctx->cap ? ctx->cap : 16;
    while (cap < need) {
        if (cap > UINT32_MAX / 2) {
            cap = need;
            break;
        }
        cap *= 2;
    }

    exps = realloc(ctx->exps, (size_t)cap * sizeof(*exps));
    if (exps == NULL)
        return -1;
    ctx->exps = exps;

    ids = realloc(ctx->ids, (size_t)cap * sizeof(*ids));
    if (ids == NULL)
        return -1;
    ctx->ids = ids;

    flags = realloc(ctx->flags, (size_t)cap * sizeof(*flags));
    if (flags == NULL)
        return -1;
    ctx->flags = flags;

    ctx->cap = cap;
    return 0;
}

/* 规则文件：每行 "id pattern"，以第一个非空白字符后的第一个空白分隔；
 * 第二列保留到行尾（允许 pattern 内部/尾部有空格），只去掉行尾的 \r\n。
 * 空行和以 # 开头的行会被跳过。 */
int load_rules(const char *path, ptn_ctx_t *ctx) {
    FILE *file = NULL;
    char *line = NULL;
    size_t line_cap = 0;
    ssize_t nread;
    unsigned long lineno = 0;
    int ret = -1;

    file = fopen(path, "r");
    if (file == NULL) {
        perror(path);
        return -1;
    }

    while ((nread = getline(&line, &line_cap, file)) != -1) {
        char *p;
        char *endp = NULL;
        unsigned long id;
        size_t len = (size_t)nread;

        lineno++;

        /* 只去掉行终止符，保留 pattern 尾部的有效空格 */
        if (len > 0 && line[len - 1] == '\n')
            line[--len] = '\0';
        if (len > 0 && line[len - 1] == '\r')
            line[--len] = '\0';

        p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0' || *p == '#')
            continue;

        errno = 0;
        id = strtoul(p, &endp, 10);
        if (endp == p || errno != 0 || id > UINT32_MAX) {
            fprintf(stderr, "%s:%lu: invalid rule id\n", path, lineno);
            goto out;
        }
        if (*endp != ' ' && *endp != '\t') {
            fprintf(stderr, "%s:%lu: expected whitespace after id\n", path, lineno);
            goto out;
        }
        while (*endp == ' ' || *endp == '\t')
            endp++;
        if (*endp == '\0') {
            fprintf(stderr, "%s:%lu: empty pattern\n", path, lineno);
            goto out;
        }

        if (reserve_rules(ctx, ctx->count + 1) != 0) {
            fprintf(stderr, "out of memory while loading rules\n");
            goto out;
        }
        ctx->exps[ctx->count] = copy_string(endp);
        if (ctx->exps[ctx->count] == NULL) {
            fprintf(stderr, "out of memory while loading rules\n");
            goto out;
        }
        ctx->ids[ctx->count] = (uint32_t)id;
        ctx->flags[ctx->count] = 0;
        ctx->count++;
    }

    if (ferror(file)) {
        fprintf(stderr, "read error: %s\n", path);
        goto out;
    }
    if (ctx->count == 0) {
        fprintf(stderr, "%s: no rules found\n", path);
        goto out;
    }

    ret = 0;
out:
    free(line);
    fclose(file);
    return ret;
}

/* 数据文件按原始字节整块读入（当前测试的是可打印 ASCII 文本） */
int load_data(const char *path, match_ctx_t *ctx) {
    FILE *file = NULL;
    char *data = NULL;
    long file_length;

    file = fopen(path, "rb");
    if (file == NULL) {
        perror(path);
        return -1;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        perror("fseek");
        goto fail;
    }
    file_length = ftell(file);
    if (file_length < 0) {
        perror("ftell");
        goto fail;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        perror("fseek");
        goto fail;
    }

    data = zq_alloc((size_t)file_length + 1);
    if (data == NULL) {
        fprintf(stderr, "out of memory while loading data\n");
        goto fail;
    }
    if (fread(data, 1, (size_t)file_length, file) != (size_t)file_length) {
        fprintf(stderr, "read error: %s\n", path);
        zq_free(data);
        goto fail;
    }
    data[file_length] = '\0';
    fclose(file);

    ctx->data = data;
    ctx->data_len = (size_t)file_length;
    ctx->match_count = 0;
    return 0;

fail:
    fclose(file);
    return -1;
}

hs_database_t *compile_db(ptn_ctx_t *ctx) {
    int ret;
    hs_database_t *db = NULL;
    hs_compile_error_t *hs_err = NULL;

    if (NULL == ctx || ctx->count < 1)
        return NULL;

    ret = hs_compile_multi((const char *const *)ctx->exps,
                           (const unsigned int *)ctx->flags,
                           (const unsigned int *)ctx->ids,
                           ctx->count, HS_MODE_BLOCK, NULL, &db, &hs_err);
    if (ret != HS_SUCCESS) {
        if (hs_err != NULL) {
            if (hs_err->expression < 0)
                fprintf(stderr, "compile database failed: %s\n", hs_err->message);
            else
                fprintf(stderr, "compile database failed: pattern %s with error %s\n",
                        ctx->exps[hs_err->expression], hs_err->message);
            hs_free_compile_error(hs_err);
        } else {
            fprintf(stderr, "compile database failed: error %d\n", ret);
        }
        return NULL;
    }

    ret = hs_alloc_scratch(db, &g_scratch);
    if (ret != HS_SUCCESS) {
        fprintf(stderr, "hs_alloc_scratch failed: error %d\n", ret);
        hs_free_database(db);
        g_scratch = NULL;
        return NULL;
    }

    return db;
}

int match(match_ctx_t *ctx) {
    int ret;

    if (NULL == g_database || NULL == g_scratch || ctx == NULL)
        return -1;

    ctx->match_count = 0;
    ret = hs_scan(g_database, ctx->data, ctx->data_len, 0, g_scratch, match_cb, ctx);
    if (ret != HS_SUCCESS && ret != HS_SCAN_TERMINATED)
        return -1;

    return 0;
}

static void usage(const char *prog) {
    fprintf(stderr,
            "用法: %s -r <rules-file> -d <data-file> [选项]\n"
            "\n"
            "选项:\n"
            "  -r <file>   规则文件（每行: id pattern）\n"
            "  -d <file>   待匹配的数据文件\n"
            "  -n <count>  每轮匹配次数，默认 %d\n"
            "  -w <count>  预热次数，默认 %d\n"
            "  -s <count>  采样轮数，默认 %d\n"
            "  -h          显示本帮助\n",
            prog, DEFAULT_LOOP, DEFAULT_WARMUP, DEFAULT_SAMPLES);
}

int main(int argc, char **argv) {
    int opt;
    const char *rule_path = NULL;
    const char *data_path = NULL;
    long loop = DEFAULT_LOOP;
    long warmup = DEFAULT_WARMUP;
    int samples = DEFAULT_SAMPLES;
    int exit_code = EXIT_FAILURE;

    ptn_ctx_t ptn_ctx = {0};
    match_ctx_t match_ctx = {0};
    uint64_t best = UINT64_MAX, sum = 0;

    while ((opt = getopt(argc, argv, "r:d:n:w:s:h")) != -1) {
        switch (opt) {
        case 'r': rule_path = optarg; break;
        case 'd': data_path = optarg; break;
        case 'n': loop = strtol(optarg, NULL, 10); break;
        case 'w': warmup = strtol(optarg, NULL, 10); break;
        case 's': samples = (int)strtol(optarg, NULL, 10); break;
        case 'h': usage(argv[0]); return EXIT_SUCCESS;
        default:
            usage(argv[0]);
            return EXIT_FAILURE;
        }
    }

    if (optind < argc || rule_path == NULL || data_path == NULL) {
        usage(argv[0]);
        return EXIT_FAILURE;
    }
    if (loop <= 0 || warmup < 0 || samples <= 0) {
        fprintf(stderr, "invalid count: loop=%ld warmup=%ld samples=%d\n",
                loop, warmup, samples);
        return EXIT_FAILURE;
    }

    if (load_rules(rule_path, &ptn_ctx) != 0)
        goto cleanup;

    g_database = compile_db(&ptn_ctx);
    if (g_database == NULL)
        goto cleanup;

    if (load_data(data_path, &match_ctx) != 0)
        goto cleanup;

    printf("rules: %s (%u patterns)\n", rule_path, ptn_ctx.count);
    printf("data:  %s (%zu bytes)\n", data_path, match_ctx.data_len);
    printf("N=%ld warmup=%ld samples=%d\n", loop, warmup, samples);

    for (long i = 0; i < warmup; i++) {
        if (match(&match_ctx) != 0) {
            fprintf(stderr, "warmup match failed\n");
            goto cleanup;
        }
    }

    for (int s = 0; s < samples; s++) {
        uint64_t start, stop, elapsed;

        start = now_ns();
        for (long i = 0; i < loop; i++) {
            if (match(&match_ctx) != 0) {
                fprintf(stderr, "match failed\n");
                goto cleanup;
            }
        }
        stop = now_ns();
        elapsed = stop - start;
        sum += elapsed;
        if (elapsed < best)
            best = elapsed;
    }

    {
        double avg_s = (double)sum / samples / 1000000000.0;
        double best_ns = (double)best / (double)loop;
        double avg_ns = (double)sum / samples / (double)loop;
        double rate_m = (double)loop / avg_s / 1000000.0;
        double thr_mib = (double)match_ctx.data_len * (double)loop / avg_s /
                         (1024.0 * 1024.0);

        printf("matches/scan=%u\n", match_ctx.match_count);
        printf("  best=%.1f ns  avg=%.1f ns  rate=%.2f M/s  throughput=%.2f MiB/s\n",
               best_ns, avg_ns, rate_m, thr_mib);
    }

    exit_code = EXIT_SUCCESS;

cleanup:
    if (g_scratch != NULL)
        hs_free_scratch(g_scratch);
    if (g_database != NULL)
        hs_free_database(g_database);
    free_rules(&ptn_ctx);
    free_data(&match_ctx);
    return exit_code;
}
