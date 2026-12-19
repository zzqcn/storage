#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <time.h>

extern match_algo_t mpm_algo;
// extern match_algo_t normal_lite_algo;
extern match_algo_t hand_algo;

const match_algo_t *g_algos[] = {
    &mpm_algo,
    // &normal_lite_algo,
    &hand_algo,
};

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

/* 计时采样轮数 */
#define SAMPLE_RUNS 5
/* 预热迭代数 */
#define WARMUP_ITERS 200000

int main(int argc, char **argv) {
    int ret, s;
    char *filename;
    FILE *file = NULL;
    long file_length;
    char *data = NULL;
    const match_algo_t *algo = NULL;
    field_info_t *field_info = NULL;
    uint64_t start, stop, best, sum;
    uint32_t i, N = 0;

    if (argc != 4) {
        fprintf(stderr, "usage: %s <algo> <file> <loop count>\n", argv[0]);
        fprintf(stderr, "algos:\n");
        for (i = 0; i < sizeof(g_algos) / sizeof(g_algos[0]); i++) {
            fprintf(stderr, "%4u - %s\n", i, g_algos[i]->name);
        }
        fprintf(stderr, "\n");
        return -1;
    }

    i = atoi(argv[1]);
    if (i >= sizeof(g_algos) / sizeof(g_algos[0])) {
        fprintf(stderr, "invalid algo\n");
        goto fail;
    }
    algo = g_algos[i];

    filename = argv[2];
    file = fopen(filename, "r");
    if (file == NULL) {
        perror("fopen");
        goto fail;
    }

    N = atoi(argv[3]);
    if (N == 0 || N > INT32_MAX) {
        fprintf(stderr, "loop count %u is invalid\n", N);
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

    /* 预热：跑一次，不计时，消除冷缓存/分支预测影响 */
    ret = algo->run(data, file_length, (N < WARMUP_ITERS ? N : WARMUP_ITERS),
                    field_info);
    if (ret != 0) {
        fprintf(stderr, "warmup run failed\n");
        goto fail;
    }

    /* 计时采样：跑 SAMPLE_RUNS 轮，取最小与平均 */
    best = UINT64_MAX;
    sum = 0;
    for (s = 0; s < SAMPLE_RUNS; s++) {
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
        double avg_s = (double)sum / SAMPLE_RUNS / 1000000000.0;
        double best_ns = (double)best / (double)N;
        double avg_ns = (double)sum / SAMPLE_RUNS / (double)N;
        double rate_m = (double)N / avg_s / 1000000.0; /* 百万次/秒 */
        double thr_mib =
            (double)file_length * (double)N / avg_s / (1024.0 * 1024.0); /* MiB/s */

        printf("%-6s %-16s N=%u samples=%d\n", algo->name, filename, N, SAMPLE_RUNS);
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
