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
