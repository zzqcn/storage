#include "common.h"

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

int main(int argc, char **argv) {
    int ret;
    char *filename;
    FILE *file = NULL;
    long file_length;
    char *data = NULL;
    const match_algo_t *algo = NULL;
    field_info_t *field_info = NULL;
    // uint64_t start, stop, total = 0;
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

    ret = algo->run(data, file_length, N, field_info);
    if (ret != 0) {
        fprintf(stderr, "run failed\n");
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