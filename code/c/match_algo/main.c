#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern match_algo_t mpm_algo;
// extern match_algo_t normal_lite_algo;
extern match_algo_t hand_algo;
extern match_algo_t l2http_algo;

const match_algo_t *g_algos[] = {
    &mpm_algo,
    // &normal_lite_algo,
    &hand_algo,
    &l2http_algo,
};
#define ALGO_COUNT (sizeof(g_algos) / sizeof(g_algos[0]))

/* 默认参数 */
#define DEFAULT_LOOP    1000000
#define DEFAULT_WARMUP  200000
#define DEFAULT_SAMPLES 5

static const char *g_progname = "match";

void *zq_alloc(size_t size) {
    /* 坑：aligned_alloc 要求 size 是 16 的整数倍，否则返回 NULL */
    size = (size + 15u) & ~(size_t)15u; /* 向上取整到 16 的倍数 */
    return aligned_alloc(16, size);
}

void zq_free(void *ptr) { free(ptr); }

/* 单调时钟纳秒时间戳，用于性能计时 */
static inline uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void usage(FILE *out) {
    fprintf(out,
            "用法: %s -a <algo> -f <file> [选项]\n"
            "\n"
            "选项:\n"
            "  -a <algo>   算法：序号或名字（-l 查看）\n"
            "  -f <file>   输入 HTTP 首部文件（CRLF 结尾）\n"
            "  -n <count>  循环次数，默认 %d\n"
            "  -w <count>  预热次数，默认 %d（0 表示不预热）\n"
            "  -s <count>  采样轮数，默认 %d\n"
            "  -l          列出可用算法\n"
            "  -h          显示本帮助\n",
            g_progname, DEFAULT_LOOP, DEFAULT_WARMUP, DEFAULT_SAMPLES);
}

static void list_algos(void) {
    uint32_t i;
    printf("可用算法:\n");
    for (i = 0; i < ALGO_COUNT; i++) {
        printf("  %u  %s\n", i, g_algos[i]->name);
    }
}

/* 按序号或名字找算法，失败返回 -1 */
static int find_algo(const char *s) {
    uint32_t i;
    char *end = NULL;
    long idx = strtol(s, &end, 10);

    if (end != s && *end == '\0') {
        /* 纯数字：按序号 */
        if (idx >= 0 && idx < (long)ALGO_COUNT)
            return (int)idx;
        return -1;
    }

    for (i = 0; i < ALGO_COUNT; i++) {
        if (strcmp(s, g_algos[i]->name) == 0)
            return (int)i;
    }
    return -1;
}

int main(int argc, char **argv) {
    int opt;
    const char *algo_arg = NULL;
    const char *filename = NULL;
    long loop = DEFAULT_LOOP;
    long warmup = DEFAULT_WARMUP;
    int samples = DEFAULT_SAMPLES;
    int algo_idx;

    int ret, s;
    FILE *file = NULL;
    long file_length;
    char *data = NULL;
    const match_algo_t *algo = NULL;
    field_info_t *field_info = NULL;
    uint64_t start, stop, best, sum;
    uint32_t N;

    g_progname = argv[0];

    while ((opt = getopt(argc, argv, "a:f:n:w:s:lh")) != -1) {
        switch (opt) {
        case 'a': algo_arg = optarg; break;
        case 'f': filename = optarg; break;
        case 'n': loop = strtol(optarg, NULL, 10); break;
        case 'w': warmup = strtol(optarg, NULL, 10); break;
        case 's': samples = (int)strtol(optarg, NULL, 10); break;
        case 'l': list_algos(); return 0;
        case 'h': usage(stdout); return 0;
        default:
            usage(stderr);
            return -1;
        }
    }

    if (optind < argc) {
        fprintf(stderr, "多余参数: %s\n", argv[optind]);
        usage(stderr);
        return -1;
    }

    if (algo_arg == NULL || filename == NULL) {
        usage(stderr);
        return -1;
    }

    algo_idx = find_algo(algo_arg);
    if (algo_idx < 0) {
        fprintf(stderr, "无效算法: %s\n", algo_arg);
        list_algos();
        return -1;
    }
    algo = g_algos[algo_idx];

    if (loop <= 0 || loop > INT32_MAX) {
        fprintf(stderr, "无效循环次数: %ld\n", loop);
        return -1;
    }
    if (warmup < 0 || warmup > INT32_MAX) {
        fprintf(stderr, "无效预热次数: %ld\n", warmup);
        return -1;
    }
    if (samples <= 0 || samples > 1000) {
        fprintf(stderr, "无效采样轮数: %d\n", samples);
        return -1;
    }

    N = (uint32_t)loop;

    file = fopen(filename, "r");
    if (file == NULL) {
        perror("fopen");
        goto fail;
    }

    fseek(file, 0, SEEK_END);
    file_length = ftell(file);
    if (file_length == -1) {
        perror("ftell");
        goto fail;
    }
    fseek(file, 0, SEEK_SET);

    data = zq_alloc(file_length);
    if (fread(data, 1, file_length, file) != (size_t)file_length) {
        fprintf(stderr, "couldn't read entire file\n");
        free(data);
        goto fail;
    }

    field_info = zq_alloc(sizeof(field_info_t));
    if (field_info == NULL) {
        fprintf(stderr, "malloc field_info failed\n");
        goto fail;
    }

    ret = hs_set_allocator(zq_alloc, zq_free);
    if (ret != HS_SUCCESS) {
        fprintf(stderr, "hs_set_allocator failed\n");
        goto fail;
    }

    ret = algo->init();
    if (ret != 0) {
        fprintf(stderr, "algo %s init failed\n", algo->name);
        goto fail;
    }

    /* 预热：不计时 */
    if (warmup > 0) {
        ret = algo->run(data, file_length, (uint32_t)(warmup < loop ? warmup : loop),
                        field_info);
        if (ret != 0) {
            fprintf(stderr, "warmup run failed\n");
            goto fail;
        }
    }

    /* 计时采样：跑 samples 轮，取最小与平均 */
    best = UINT64_MAX;
    sum = 0;
    for (s = 0; s < samples; s++) {
        start = now_ns();
        ret = algo->run(data, file_length, N, field_info);
        stop = now_ns();
        if (ret != 0) {
            fprintf(stderr, "run failed\n");
            goto fail;
        }
        uint64_t elapsed = stop - start;
        sum += elapsed;
        if (elapsed < best)
            best = elapsed;
    }

    {
        double avg_s = (double)sum / samples / 1000000000.0;
        double best_ns = (double)best / (double)N;
        double avg_ns = (double)sum / samples / (double)N;
        double rate_m = (double)N / avg_s / 1000000.0;
        double thr_mib =
            (double)file_length * (double)N / avg_s / (1024.0 * 1024.0);

        printf("%-6s %-16s N=%u samples=%d\n", algo->name, filename, N, samples);
        printf("  best=%.1f ns  avg=%.1f ns  rate=%.2f M/s  throughput=%.2f MiB/s\n",
               best_ns, avg_ns, rate_m, thr_mib);
    }

    free(data);
    free(field_info);

    return 0;

fail:
    // if (field_info != NULL)
    //     free(field_info);
    // if(data != NULL)
    //     free(data);
    // fclose(file);
    return EXIT_FAILURE;
}
