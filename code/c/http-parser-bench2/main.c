#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__x86_64__) || defined(__i386__)
#include <x86intrin.h>
#endif

extern match_algo_t mpm_algo;
extern match_algo_t hand_algo;
extern match_algo_t handv2_algo;    // 一开始不找\r\n\r\n
extern match_algo_t handv3_algo;    // v2+sse
extern match_algo_t l2http_algo;
extern match_algo_t pico_algo;

const match_algo_t *g_algos[] = {
    &mpm_algo,
    &hand_algo,
    &handv2_algo,
    &handv3_algo,
    &l2http_algo,
    &pico_algo,
};
#define ALGO_COUNT (sizeof(g_algos) / sizeof(g_algos[0]))

/* 默认参数 */
#define DEFAULT_LOOP    1000000
#define DEFAULT_WARMUP  200000
#define DEFAULT_SAMPLES 5
#define MAX_FILES       32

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

static int load_file(const char *path, char **out_data, size_t *out_len) {
    FILE *file = fopen(path, "rb");
    long file_length;
    char *data;

    if (file == NULL) {
        perror("fopen");
        return -1;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        perror("fseek");
        fclose(file);
        return -1;
    }
    file_length = ftell(file);
    if (file_length < 0) {
        perror("ftell");
        fclose(file);
        return -1;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        perror("fseek");
        fclose(file);
        return -1;
    }

    data = zq_alloc((size_t)file_length);
    if (data == NULL) {
        fprintf(stderr, "alloc failed: %s (%ld bytes)\n", path, file_length);
        fclose(file);
        return -1;
    }
    if (fread(data, 1, (size_t)file_length, file) != (size_t)file_length) {
        fprintf(stderr, "couldn't read entire file: %s\n", path);
        free(data);
        fclose(file);
        return -1;
    }
    fclose(file);
    *out_data = data;
    *out_len = (size_t)file_length;
    return 0;
}

/* 清掉输入数据的缓存行，模拟该请求的数据不在 CPU cache 中（仅 x86） */
static void flush_input(const char *p, size_t len) {
#if defined(__x86_64__) || defined(__i386__)
    size_t off;
    for (off = 0; off < len; off += CACHE_LINE_SIZE)
        _mm_clflush((const void *)(p + off));
    _mm_mfence();
#else
    (void)p;
    (void)len;
#endif
}

/* N 次解析按 file 顺序循环时的总输入字节数 */
static uint64_t total_bytes_for(const size_t *lengths, int count, uint32_t n) {
    uint64_t cycle = 0, total;
    int i;
    uint32_t rem;

    for (i = 0; i < count; i++)
        cycle += lengths[i];
    total = (uint64_t)(n / (uint32_t)count) * cycle;
    rem = n % (uint32_t)count;
    for (i = 0; i < (int)rem; i++)
        total += lengths[i];
    return total;
}

static void usage(FILE *out) {
    fprintf(out,
            "用法: %s -a <algo> -f <file> [-f <file> ...] [选项]\n"
            "\n"
            "选项:\n"
            "  -a <algo>   算法：序号或名字（-l 查看）\n"
            "  -f <file>   输入 HTTP 首部文件（CRLF 结尾），可重复指定；\n"
            "              多个文件时每次解析轮流使用不同样本\n"
            "  -n <count>  循环次数，默认 %d\n"
            "  -w <count>  预热次数，默认 %d（0 表示不预热）\n"
            "  -s <count>  采样轮数，默认 %d\n"
            "  -c          冷缓存模式：每次解析前 clflush 当前样本的缓存行（x86）\n"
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
    const char *filenames[MAX_FILES];
    int file_count = 0;
    long loop = DEFAULT_LOOP;
    long warmup = DEFAULT_WARMUP;
    int samples = DEFAULT_SAMPLES;
    int cold = 0;
    int algo_idx;

    int ret, s, i;
    char *datas[MAX_FILES] = {0};
    size_t lengths[MAX_FILES] = {0};
    const match_algo_t *algo = NULL;
    field_info_t *field_info = NULL;
    uint64_t start, stop, best, sum;
    uint32_t N;

    g_progname = argv[0];

    while ((opt = getopt(argc, argv, "a:f:n:w:s:lhc")) != -1) {
        switch (opt) {
        case 'a': algo_arg = optarg; break;
        case 'f':
            if (file_count >= MAX_FILES) {
                fprintf(stderr, "too many -f files (max %d)\n", MAX_FILES);
                return -1;
            }
            filenames[file_count++] = optarg;
            break;
        case 'n': loop = strtol(optarg, NULL, 10); break;
        case 'w': warmup = strtol(optarg, NULL, 10); break;
        case 's': samples = (int)strtol(optarg, NULL, 10); break;
        case 'c': cold = 1; break;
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

    if (algo_arg == NULL || file_count == 0) {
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

    for (i = 0; i < file_count; i++) {
        if (load_file(filenames[i], &datas[i], &lengths[i]) != 0)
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

    /* 原来的单文件、非冷缓存模式：一次 run() 内部循环 N 次（保留与旧结果可比） */
    if (file_count == 1 && !cold) {
        if (warmup > 0) {
            ret = algo->run(datas[0], lengths[0],
                            (uint32_t)(warmup < loop ? warmup : loop), field_info);
            if (ret != 0) {
                fprintf(stderr, "warmup run failed\n");
                goto fail;
            }
        }

        best = UINT64_MAX;
        sum = 0;
        for (s = 0; s < samples; s++) {
            start = now_ns();
            ret = algo->run(datas[0], lengths[0], N, field_info);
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

        double avg_s = (double)sum / samples / 1000000000.0;
        double best_ns = (double)best / (double)N;
        double avg_ns = (double)sum / samples / (double)N;
        double rate_m = (double)N / avg_s / 1000000.0;
        double thr_mib = (double)lengths[0] * (double)N / avg_s / (1024.0 * 1024.0);

        printf("%-6s %-16s N=%u samples=%d\n", algo->name, filenames[0], N, samples);
        printf("  best=%.1f ns  avg=%.1f ns  rate=%.2f M/s  throughput=%.2f MiB/s\n",
               best_ns, avg_ns, rate_m, thr_mib);
        for (i = 0; i < file_count; i++)
            free(datas[i]);
        free(field_info);
        return 0;
    }

    /* 多文件轮转，或冷缓存模式：每次只让 run() 解析 1 个请求 */
    {
        uint32_t w = (uint32_t)(warmup < loop ? warmup : loop);
        uint64_t total_bytes = total_bytes_for(lengths, file_count, N);
        char label[64];
        double timer_ns = 0.0;

        if (file_count > 1)
            snprintf(label, sizeof(label), "%d-files cycle", file_count);
        else
            snprintf(label, sizeof(label), "%s", filenames[0]);

        if (w > 0) {
            for (uint32_t j = 0; j < w; j++) {
                int fi = (int)(j % (uint32_t)file_count);
                ret = algo->run(datas[fi], lengths[fi], 1, field_info);
                if (ret != 0) {
                    fprintf(stderr, "warmup run failed\n");
                    goto fail;
                }
            }
        }

        if (cold) {
            /* 去掉每次 now_ns() 的计时开销 */
            uint64_t ts = 0;
            for (uint32_t j = 0; j < N; j++) {
                uint64_t a = now_ns();
                uint64_t b = now_ns();
                ts += b - a;
            }
            timer_ns = (double)ts / (double)N;
        }

        best = UINT64_MAX;
        sum = 0;
        for (s = 0; s < samples; s++) {
            uint64_t elapsed;

            if (!cold) {
                start = now_ns();
                for (uint32_t j = 0; j < N; j++) {
                    int fi = (int)(j % (uint32_t)file_count);
                    ret = algo->run(datas[fi], lengths[fi], 1, field_info);
                    if (ret != 0) {
                        fprintf(stderr, "run failed\n");
                        goto fail;
                    }
                }
                stop = now_ns();
                elapsed = stop - start;
            } else {
                elapsed = 0;
                for (uint32_t j = 0; j < N; j++) {
                    int fi = (int)(j % (uint32_t)file_count);
                    flush_input(datas[fi], lengths[fi]);
                    start = now_ns();
                    ret = algo->run(datas[fi], lengths[fi], 1, field_info);
                    stop = now_ns();
                    if (ret != 0) {
                        fprintf(stderr, "run failed\n");
                        goto fail;
                    }
                    elapsed += stop - start;
                }
            }

            sum += elapsed;
            if (elapsed < best)
                best = elapsed;
        }

        {
            double avg_raw_ns = (double)sum / samples / (double)N;
            double best_raw_ns = (double)best / (double)N;
            double avg_ns = avg_raw_ns - timer_ns;
            double best_ns = best_raw_ns - timer_ns;
            double avg_s = avg_ns * (double)N / 1000000000.0;
            double rate_m = (double)N / avg_s / 1000000.0;
            double thr_mib = (double)total_bytes / avg_s / (1024.0 * 1024.0);

            printf("%-6s %-16s N=%u samples=%d%s%s\n", algo->name, label, N, samples,
                   file_count > 1 ? " round-robin" : "", cold ? " cold=clflush" : "");
            printf("  best=%.1f ns  avg=%.1f ns  rate=%.2f M/s  throughput=%.2f MiB/s\n",
                   best_ns, avg_ns, rate_m, thr_mib);
        }
    }

    for (i = 0; i < file_count; i++)
        free(datas[i]);
    free(field_info);
    return 0;

fail:
    for (i = 0; i < file_count; i++)
        free(datas[i]);
    free(field_info);
    return EXIT_FAILURE;
}
