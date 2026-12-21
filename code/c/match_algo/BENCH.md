# match_algo 性能基准与优化记录

> 来自 DeepSeek

记录 HTTP 首部字段解析的性能对比（手写 `hand` vs Hyperscan `mpm`）与 `hand.c` 的优化过程。

## 1. 基准测试方法

- 计时点：在 `main.c` 里对 `algo->run()` 前后计时；`init()`（Hyperscan 编译数据库 + 分配 scratch）只执行一次，不计入。
- 预热：计时前先跑 `WARMUP_ITERS = 200000` 次，消除冷缓存 / 分支预测影响。
- 采样：`SAMPLE_RUNS = 5` 轮，输出 `best`（最小）与 `avg`（平均）单次耗时。
- 计时函数：`clock_gettime(CLOCK_MONOTONIC)`（纳秒，需 `_POSIX_C_SOURCE`）。
- 指标：单次耗时（ns）、速率（M headers/s）、吞吐（MiB/s）。
- 环境：WSL2（Ubuntu），`gcc -O2 -DNDEBUG`。

## 2. 测试样本

| 文件 | 大小 | 说明 |
|---|---|---|
| http.txt | 546 B | 原有样本（一条百度请求头） |
| http_small.txt | 206 B | 8 行最小样本 |
| http_med.txt | 673 B | ~24 行典型浏览器请求 |
| http_large.txt | 1399 B | 请求行 + 14 个已知字段 + 40 个 padding 头 |

样本由 `gen_samples.sh` 生成，CRLF 行结尾。

## 3. hand.c 优化措施

| # | 措施 | 原因 |
|---|---|---|
| 1 | `find_crlf` 改用 `memchr` 找 `\r` | 原逐字节扫描；glibc `memchr` 是 SIMD 加速，这是最大提速点 |
| 2 | `case_eq` 去掉 `strlen`，改用 `CASE_EQ(name,len,"host")` 宏（`sizeof(str)-1` 编译期算长度） | 原每次比较都对已知常量调 `strlen` |
| 3 | 头结束 `\r\n\r\n` 用 `memchr` 定位（新增 `find_hdr_end`） | 原逐字节循环 |
| 4 | `tolower(name[0])` 改成 `c0>='A'&&c0<='Z'?c0+32:c0`，去掉 `<ctype.h>` | glibc `tolower` 是查表宏；`char` 传 `tolower` 有 UB 风险；与 `case_eq` 写法一致 |

## 4. 优化前后（hand，avg 单次耗时，N=1e6）

| 样本 | 优化前 | 优化后 | 提升 |
|---|---|---|---|
| http.txt (546B) | 401.0 ns | 153.0 ns | ~2.6× |
| http_small (206B) | 204.0 ns | 129.4 ns | ~1.6× |
| http_med (673B) | 639.5 ns | 353.5 ns | ~1.8× |
| http_large (1399B) | 1291.4 ns | 852.7 ns | ~1.5× |

## 5. hand vs mpm（优化后，avg 单次耗时）

| 样本 | mpm (Hyperscan) | hand | 结论 |
|---|---|---|---|
| http.txt (546B) | 358.5 ns | 153.0 ns | hand 快 ~2.3× |
| http_small (206B) | 300.1 ns | 129.4 ns | hand 快 ~2.3× |
| http_med (673B) | 637.0 ns | 353.5 ns | hand 快 ~1.8× |
| http_large (1399B) | 1095.9 ns | 852.7 ns | hand 快 ~1.3× |

## 6. 结论

- 对“从 HTTP 头只提取指定字段”这类选择性解析，**优化后的手写解析器比 Hyperscan 快**：Hyperscan 固定开销高（scratch / scan / 回调），且做的是全量多模匹配；手写只干自己关心的活。
- Hyperscan 的优势场景：模式数量多、缓冲大、或需要跨包流式匹配时。
- `tolower` 本身不是热点（每行才一次），换掉主要为了与 `case_eq` 一致并规避 UB。

## 7. 后续方向

- 引入 picohttpparser（单头文件 + 单源、MIT、memchr + token 表）做第三方对照；llhttp 是完整状态机，对“提取指定字段”场景预计不更快。
- 生成更多真实 / 畸形 / 大小写混合样本，测试边界与稳定性。

> 注：llhttp 与 picohttpparser 已加入，最新四解析器结果见第 8 节。

## 8. 四解析器对比（2026-12-21）

对比 `mpm`（Hyperscan）、`hand`（手写）、`l2http`（llhttp，SSE4.2）、`pico`（picohttpparser）。
下表为 **avg 单次耗时（ns / 请求，越低越好）**。

### 8.1 测试设置

- 命令：`./match -a <algo> -f <sample> -n 1000000 -w 200000 -s 5`
- 编译：`gcc -O2 -DNDEBUG`；llhttp 启用 `LLHTTP_SSE42_DISPATCH` + `llhttp_sse42.c`（`-msse4.2`），运行时走 SSE4.2 路径。
- `pico.c` 在修复后才测：`headers[128]`（原 `[HTTP_FIELD_MAX]` 只有 16 个槽位，会截断多于 16 个头的样本）、每轮重置 `num_headers`、检查 `phr_parse_request` 返回值。
- 样本“头数”只统计首部字段行，不含请求行。

### 8.2 测试样本

| 文件 | 大小 | 头字段数 | 说明 |
|---|---:|---:|---|
| http.txt | 546 B | 9 | 原有样本（一条百度请求头） |
| http_small.txt | 206 B | 7 | 最小合成样本 |
| http_med.txt | 673 B | 21 | 典型浏览器请求（合成） |
| http_large.txt | 1399 B | 52 | 12 个常见头 + 40 个 `X-Padding` 头 |
| http_cap_req.txt | 479 B | 9 | `http.cap` 的真实 GET 请求头（从抓包提取并重组） |
| http_mime_req.txt | 282 B | 8 | `http_post_mime_20220627.pcap` 的 multipart POST 请求头 |
| http_split_req.txt | 419 B | 8 | `http_split.pcap` 的请求头（重组后；首部跨包样本） |

### 8.3 结果

| 样本 | mpm | hand | l2http | pico | 最快 |
|---|---:|---:|---:|---:|---|
| http_small | 296.3 ns | **123.7 ns** | 243.8 ns | 129.1 ns | hand |
| http.txt | 354.3 ns | **158.6 ns** | 352.4 ns | 219.6 ns | hand |
| http_med | 620.6 ns | **345.3 ns** | 549.1 ns | 361.9 ns | hand |
| http_large | 1082.3 ns | 794.0 ns | **340.2 ns** | 758.2 ns | l2http |
| http_cap_req | 326.7 ns | **152.5 ns** | 302.0 ns | 191.7 ns | hand |
| http_mime_req | 281.6 ns | **136.2 ns** | 271.6 ns | 148.5 ns | hand |
| http_split_req | 333.3 ns | **148.7 ns** | 293.7 ns | 175.3 ns | hand |

![四解析器 avg 单次耗时对比](bench_compare.png)

图中是 avg 单次耗时（ns / 请求，越低越好），橙线下划线标出每个样本最快的解析器。

### 8.4 观察

- **hand 在 7 个样本中 6 个最快**，小首部上优势明显。
- **pico 多数样本排第二**：`http_small` / `http_med` 与 hand 只差约 4–5%；`http_large` 上 pico（758.2 ns）略快于 hand（794.0 ns），但远慢于 l2http（340.2 ns）。
- **l2http 仅在 `http_large`（52 个头）上大幅领先**（340.2 ns），靠的是 SSE4.2 span 扫描；小/中首部因为完整状态机和回调的固定开销，比 hand 慢约 1.6–2.2 倍。
- **mpm（Hyperscan）在 7 个样本中都是最慢的**：字段少、缓冲小的场景下，scratch / scan / 回调的固定开销占主导。

## 9. match_header vs match_header2 微基准

`common.h` 里两个头部名匹配函数：

- `match_header`：对 `name_len` 做 switch；
- `match_header2`：对首字符（转小写）+ 长度做分派。

微基准只测匹配本身：从各样本中提取每个首部名，反复调用两个函数；`gcc -O2`，每样本 1,000,000 轮 × 5 次取最好，连续两轮独立运行结果一致，返回的 field id 校验完全相同。

| 样本 | 头数 | match_header (ns/头) | match_header2 (ns/头) | 结论 |
|---|---:|---:|---:|---|
| http_small | 7 | 5.50–5.57 | 5.53–5.64 | 约持平 |
| http.txt | 9 | 3.87–3.88 | 4.36–4.38 | match_header 快约 11% |
| http_med | 21 | 3.17–3.19 | 3.74–3.77 | match_header 快约 15% |
| http_large | 52 | 1.78 | 2.13–2.15 | match_header 快约 17% |
| http_cap_req | 9 | 3.63–3.68 | 3.64–3.70 | 约持平 |
| http_mime_req | 8 | 4.33–4.34 | 4.41–4.44 | match_header 快约 2% |
| http_split_req | 8 | 4.81–4.87 | 5.36–5.37 | match_header 快约 10% |

按样本头数加权：`match_header` 约 **2.98 ns/头**，`match_header2` 约 **3.33 ns/头**；**match_header 整体约快 11%**。

原因：`match_header2` 多了 `name_len == 0` 判断、读取 `name[0]`、大小写转换和首字符 switch，`case 'c'` 下还要串行判断 4 个长度；`match_header` 直接对长度做 switch，命中哪个长度就直接比较对应名字，且 `http_large` 里 40 个长度各异的 padding 头大多直接走 default。**结论：保持默认使用 `match_header`。**
