#include "common.h"

#include "picohttpparser.h"

/* 每个样本可能有很多头，不能只按要提取的字段数（HTTP_FIELD_MAX）分配 */
#define PICO_MAX_HEADERS 128

static int init() { return 0; }

static int run(const char *data, size_t data_len, uint32_t N, field_info_t *out) {
    const char *method;
    size_t method_len;
    const char *path;
    size_t path_len;
    int minor_version;
    struct phr_header headers[PICO_MAX_HEADERS];
    size_t i, j, num_headers;
    int fid, ret;

    // ctx.httpInfo = httpInfo;

    for (i = 0; i < N; i++) {
        reset_field_infos(out);

        /* phr_parse_request 把 *num_headers 当输入容量、输出实际数量，每轮都要重置 */
        num_headers = PICO_MAX_HEADERS;
        ret = phr_parse_request(data, data_len, &method, &method_len, &path, &path_len,
                                &minor_version, headers, &num_headers, 0);
        if (ret < 0) {
            return -1;
        }

        out->pos[0] = path;
        out->len[0] = path_len;

        for (j = 0; j < num_headers; j++) {
            fid = match_header(headers[j].name, headers[j].name_len);
#if 0
            fid = match_header2(headers[j].name, headers[j].name_len);
#endif
            if (fid >= 0) {
                out->pos[fid] = headers[j].value;
                out->len[fid] = headers[j].value_len;
            }
        }

#ifdef DEBUG
        print_field_infos(out);
#endif
    }

    return 0;
}

match_algo_t pico_algo = {
    .name = "pico",
    .init = init,
    .run = run,
};
