# match_algo 性能基准与优化记录

> 来自 DeepSeek

记录 HTTP 首部字段解析的性能对比（hand / mpm / l2http / pico）与 `hand.c` 的优化过程。

> 注：第 8–11 节中 pico 为未启用 SSE4.2 的标量版本；启用 `-msse4.2` 后的重测见第 12 节。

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

## 10. 多文件轮转、无预热与冷缓存（2026-12-21）

### 10.1 新增命令行用法

- `-f <file>` 可以重复指定多个；指定多个时，**每次只解析 1 个请求**，按文件顺序轮流使用样本（round-robin）。此时 `-n` 是总解析次数。
- `-c`：冷缓存模式。每次解析前用 `clflush` 把当前样本占用的数据缓存行（按 64 B 步进）逐行清掉，再 `mfence`，然后才开始计时解析。用于模拟“这次请求的数据不在 CPU cache 中”。
- `-w 0`：关闭预热。单文件且不带 `-c` 时保持原来的计时路径，结果与第 8 节可比。

### 10.2 测试设置

- 7 个样本全部参与轮转，顺序：`http_small`、`http.txt`、`http_med`、`http_large`、`http_cap_req`、`http_mime_req`、`http_split_req`，合计约 4 KB。
- 无预热轮转：`./match -a <algo> -f ...（重复 7 次） -n 1000000 -w 0 -s 5`
- 有预热参考：同上，但 `-w 200000`
- 冷缓存：`./match -a <algo> -f ...（重复 7 次） -n 200000 -w 0 -s 5 -c`
- `-c` 的耗时只统计解析本身：`clflush` 在计时区间之外；逐个解析计时带来的 `clock_gettime` 开销已用一段空计时循环测出并从结果中减去。

### 10.3 结果（avg 单次耗时，ns / 请求，越低越好）

| 模式 | mpm | hand | l2http | pico |
|---|---:|---:|---:|---:|
| 7 样本轮转，无预热，不清缓存 | 503.8 | **272.7** | 348.4 | 293.7 |
| 7 样本轮转，有预热参考（`-w 200000`） | 489.7 | **271.0** | 354.5 | 296.5 |
| 7 样本轮转，无预热 + `-c` 冷缓存（第 1 次） | 689.5 | 594.1 | 441.6 | **405.0** |
| 7 样本轮转，无预热 + `-c` 冷缓存（第 2 次） | 734.6 | 606.7 | 488.8 | **422.5** |

![多文件轮转、无预热与冷缓存对比](bench_cold_compare.png)

图中是 avg 单次耗时（ns / 请求，越低越好）；橙线下划线标出每组的解析器第一名。无预热与有预热几乎一致，冷缓存两次运行的耗时从低到高均为 pico < l2http < hand < mpm。

### 10.4 结论

- **仅靠“每次换一个样本 + 关掉预热”并不能测出冷缓存效果**：无预热与有预热参考的差距只有约 0–3%，基本是噪声。7 个样本合起来才约 4 KB，轮转一轮后就全部进入 L1/L2，之后自然就是热缓存。
- **加了 `-c` 每次清数据缓存行后，排名发生了变化**：`pico` 最快（405–423 ns），`l2http` 次之（442–489 ns），`hand`（594–607 ns）和 `mpm`（690–735 ns）更慢。相对各自的无预热结果，`hand` 慢了约 2.2 倍，而 `pico` / `l2http` / `mpm` 慢约 1.3–1.5 倍。
- 这说明第 8 节的热缓存排名（hand 最快）不能直接代表数据冷时的表现；如果关注冷数据场景，应参考 `-c` 的结果。不过 `-c` 只清了解析器输入缓冲的缓存行，没有模拟真实网络里的协议栈拷贝、并发、分支预测差异和中断等，因此这是一个“解析器读冷数据”的近似参考。

## 11. hand 与 pico / llhttp 差距分析（2026-12-21）

### 11.1 pico 当前没有启用 SSE4.2

- `Makefile` 中 `PICO_CFLAGS = $(OPT) $(PICO_INC)`，没有 `-msse4.2`。
- GCC 在 x86-64 下默认只定义 `__SSE2__`，不定义 `__SSE4_2__`；pico 源码中 `findchar_fast()` 的 `__SSE4_2__` 分支（`_mm_cmpestri`）因此被编译掉。
- 用 `objdump -d picohttpparser.o | grep pcmpestri` 检查为 **0 条**。所以第 8、10 节的 pico 成绩是**纯标量路径**跑出来的，不是 SIMD。
- pico 源码本身支持可选的 SSE4.2 扫描：如果给 `PICO_CFLAGS` 加上 `-msse4.2`，`findchar_fast()` 的 `pcmpestri` 范围扫描会启用，理论上还能再快一些（本次未测试）。

### 11.2 hand 与 pico 的代码结构对比

| 阶段 | hand | pico |
|---|---|---|
| header 边界 | `find_hdr_end()` 先在整块缓冲上用 `memchr('\r')` 逐行找 `\r\n\r\n` | 不预扫描；`parse_headers()` 解析到空行自然结束 |
| 请求行 | `find_crlf()` 扫一次取整行指针，不解析 method/version | `parse_token(method)` → `ADVANCE_TOKEN(path)` → `parse_http_version()` |
| 每行边界 | `find_crlf(p, hdr_end+2)`：每行一次 `memchr('\r')` | 标量顺序循环，直到 `\r\n` |
| header 名 | 每行再 `memchr(':')` 找冒号，然后 `trim()` + `match_header()` | `parse_token()`：逐字节查 `token_char_map` 表，遇到 `:` 停 |
| header 值 | `memchr` 得到起点/终点，`trim()` 后只保存关心的字段 | `get_token_to_eol()`：逐字节检查 printable ASCII，循环手动展开 8 次；去尾部空格；结果写入 `phr_header[]` |
| 字段匹配 | 每行直接调用一次 `match_header()` | 先把所有 header 写进数组，再由 `pico.c` 遍历数组调用 `match_header()` |

hand 的流程本质上是：

```c
hdr_end = find_hdr_end(data, end);   /* 全量找边界 */
line_end = find_crlf(data, end);     /* 请求行再扫一次 */
while (p < hdr_end) {
    crlf = find_crlf(p, hdr_end + 2); /* 每行 memchr('\r') */
    colon = memchr(p, ':', crlf - p); /* 每行 memchr(':') */
    trim(...);
    match_header(name, name_len);
}
```

`http_large` 的 52 行大约要做 **150+ 次 `memchr`/扫描调用**。`memchr` 本身是 SIMD，热缓存下很快，但每次调用都有函数调用、参数准备和短行上的固定开销。

pico 的特点：

1. **单遍**：没有“先找完整 header 结束位置”的预扫描，边界和字段解析在同一个顺序循环里完成；
2. **无 `memchr` 调用开销**：用 256 字节 `token_char_map` 查表 + 手动展开的 printable ASCII 检查；
3. **零拷贝**：只记录 `name/value` 指针和长度到 `phr_header[]`，再在 `pico.c` 里调用 `match_header()`；
4. **顺序、分支规整**：每个字节基本只访问一次，循环紧凑。

所以热缓存下 pico 并不一定比 hand 快：第 8 节中 hand 在 7 个样本里赢了 6 个（`http_small` 123.7 vs 129.1 ns、`http_med` 345.3 vs 361.9 ns），只有 `http_large` 上 pico 略快（794.0 vs 758.2 ns）。pico 是“单遍实现得很紧”，加上完整解析了 method/path/version 和所有 header，仍能做到接近 hand。

### 11.3 冷缓存下 pico 反超的原因

第 10 节冷缓存（`-c`）结果：

| 解析器 | 无预热（不清缓存） | 冷缓存 | 变慢倍数 |
|---|---:|---:|---:|
| hand | 272.7 ns | 594.1 ns | ~2.2× |
| pico | 293.7 ns | 405.0 ns | ~1.4× |
| l2http | 348.4 ns | 441.6 ns | ~1.3× |
| mpm | 503.8 ns | 689.5 ns | ~1.4× |

- 热缓存时多次扫描数据都命中 L1/L2，hand 的多遍扫描并不吃亏；
- 冷数据时，hand 的 `find_hdr_end()` **先把整个 header 扫一遍**（产生大量 cold cache miss），真正解析时还要再逐行扫；
- pico 在第一次顺序读取数据时顺便完成解析，读取和解析合并；顺序访问模式也更利于硬件预取；
- 因此冷数据放大了 hand “先全量预扫描 + 逐行再扫”的结构成本。具体每条指令的贡献仍可用 `perf stat` 的 cache-miss/指令数进一步确认。

### 11.4 llhttp（l2http）的对比

- llhttp 是生成式完整状态机，启用 `LLHTTP_SSE42_DISPATCH` + `llhttp_sse42.c`（`-msse4.2`），运行时走 SSE4.2 span 扫描路径；
- 热缓存下小/中首部因为完整状态机和回调的固定开销，比 hand 慢约 1.6–2.2 倍；
- `http_large`（1399 B、52 个头）上 llhttp 的 SSE4.2 span 扫描优势明显：340.2 ns，低于 hand 的 794.0 ns 和 pico 的 758.2 ns；
- 冷缓存下 l2http 为 441.6–488.8 ns，排第二（pico 405–423 ns 第一），hand 594–607 ns、mpm 689–735 ns。

### 11.5 hand 可以继续优化的方向

1. **去掉 `find_hdr_end()` 的预扫描**：直接逐行解析，遇到空行（`crlf == p`）就结束。这样 hand 也能变成单遍扫描，减少一整遍全缓冲遍历，冷缓存下收益更明显。
2. **减少每行两次 `memchr`**：改成一次扫描定位 `\r`/`:`，或像 pico 一样用 `token_char_map` 查表逐字节扫描。
3. **pico 的 SSE4.2 潜力**：给 `picohttpparser.c` 加 `-msse4.2` 看看 `findchar_fast()` 能带来多少提升（本次未做）。
4. 注意公平性：当前 hand 只提取 8 个字段、不解析 method/version，而 pico 完整解析了所有 header；hand 的结构优化空间主要是减少重复扫描，而不是“手写比库少做事”本身。

## 12. pico 启用 SSE4.2 后重测（2026-12-21）

### 12.1 构建确认

- `Makefile` 现在给 pico 的编译命令加上了 `-msse4.2`：
  `$(CC) $(PICO_CFLAGS) -msse4.2 -c $< -o $@`
- 重新编译（`make clean` 后带 `LLHTTP_DIR=/home/zzq/pkg/llhttp PICO_DIR=/home/zzq/pkg/picohttpparser`）确认生效：
  `objdump -d picohttpparser.o | grep -c pcmpestri` 从 **0 条**变成 **3 条**；
  pico 的 `findchar_fast()` 现在走 `_mm_cmpestri` 的 SSE4.2 范围扫描路径。

### 12.2 热缓存（单样本，N=1e6，warmup=200000，samples=5）

pico 标量 → SSE4.2 的变化：

| 样本 | pico 标量（第 8 节） | pico SSE4.2（本次） | 提升 |
|---|---:|---:|---:|
| http_small | 129.1 ns | 121.2 ns | 约 6% |
| http.txt | 219.6 ns | 157.0 ns | 约 28% |
| http_med | 361.9 ns | 310.6 ns | 约 14% |
| http_large | 758.2 ns | 743.5 ns | 约 2% |
| http_cap_req | 191.7 ns | 150.5 ns | 约 21% |
| http_mime_req | 148.5 ns | 133.3 ns | 约 10% |
| http_split_req | 175.3 ns | 139.0 ns | 约 21% |

- 7 个样本简单平均：pico 从约 283.5 ns 降到 250.7 ns，**约快 11.5%**。
- 与 hand 对比（同次热缓存测试，N=1e6）：除 `http.txt` 与 hand 基本持平（两次复测互有胜负，差 1–2 ns，属噪声）外，其余 6 个样本 pico 均快于 hand（例如 `http_small` 121.2 vs 125.1 ns、`http_med` 310.6 vs 341.5 ns、`http_split_req` 139.0 vs 146.1 ns）。
- `http_large` 上 l2http 依然最快：335.0 ns；pico 为 743.5 ns、hand 为 776.7 ns。

![pico SSE4.2 热缓存四解析器对比](bench_hot_pico_sse42.png)

图中是 pico 启用 SSE4.2 后的热缓存对比（avg ns / 请求，越低越好）；橙线下划线为该样本最快。

### 12.3 多文件轮转（7 个样本，无预热，不清缓存）

条件：7 个样本轮转，N=1000000，`-w 0`，samples=5。

| | mpm | hand | l2http | pico |
|---|---:|---:|---:|---:|
| 本次（pico SSE4.2） | 487.7 | 272.7 | 349.8 | **260.3** |
| 第 10 节上次（pico 标量） | 503.8 | 272.7 | 348.4 | 293.7 |

pico 从 293.7 ns 降到 260.3 ns（约快 11.4%），在该轮转混合负载下已经是最快；hand 基本不变（272.7 ns）。

有预热参考（`-w 200000`，N=1e6）：mpm 477.2 / hand 261.5 / l2http 339.6 / pico 250.9 ns，与无预热结果基本一致。

### 12.4 冷缓存（`-c` clflush，7 个样本轮转，N=200000，samples=5）

本次对四种解析器各跑了 3 次冷缓存，结果稳定：

| 解析器 | 第 10 节（pico 标量）冷缓存 | 本次（pico SSE4.2）冷缓存 |
|---|---:|---:|
| mpm | 689.5–734.6 ns | 686.4–717.3 ns |
| hand | 594.1–606.7 ns | 563.5–629.0 ns |
| l2http | 441.6–488.8 ns | 427.6–443.3 ns |
| pico | 405.0–422.5 ns | 542.9–545.0 ns |

- **pico 启用 SSE4.2 后，冷缓存反而从约 405–423 ns 退化到约 543–545 ns，慢了约 31%**（3 次独立运行均为 542.9–545.0 ns，现象稳定）。
- 冷缓存排名变成：**l2http 最快（427.6–443.3 ns）< pico（542.9–545.0 ns）< hand（563.5–629.0 ns）< mpm（686.4–717.3 ns）**。之前标量 pico 是冷缓存第一。
- 猜测与 SSE4.2 路径的 16 字节宽加载 / `pcmpestri` 延迟、以及冷数据下额外缓存行预取或流水线等待有关；具体原因需要 `perf stat` 等硬件计数器确认。但“SSE4.2 对热缓存有利、对这份冷数据反而退化”的实测结果是稳定的。
- 因此如果冷数据场景更接近实际负载，标量版 pico 反而更合适（它曾在冷缓存以 405–423 ns 排第一）；如果热缓存或混合负载为主，则 `-msse4.2` 的 pico 更好。

![pico SSE4.2 多文件轮转、无预热与冷缓存对比](bench_cold_pico_sse42.png)

图中包含无预热轮转、有预热参考和三次 `-c` 冷缓存（clflush）结果；橙线下划线为每组最快。

### 12.5 小结

- `-msse4.2` 让 pico 的热缓存性能明显提升（平均约 11.5%，个别样本 20% 以上）；多文件轮转、无预热不清缓存的混合场景也快了约 11.4%，并超过了 hand。
- 但冷缓存（`-c`）下 pico SSE4.2 明显退化（约 +31%），排名从第一变成第二（l2http 第一）。
- 这再次说明：是否启用 SIMD、以及热缓存结果，不能简单外推到冷数据场景；需要按实际流量特征分别评估。

## 13. hand 进一步优化实验：去掉预扫描 + 单遍 SSE2 双字符扫描（2026-12-21）

原 `hand.c` 未修改，以下均为临时变体 A/B 测试（同一台 WSL，`gcc -O2 -DNDEBUG`）。

### 13.1 第一刀：去掉 `find_hdr_end()` 预扫描（`hand_v2.c`）

改成逐行解析，遇到空行（`crlf == p`）就返回 `ZQ_OK`，不再预先全量找 `\r\n\r\n`。

热缓存（单样本，N=1e6，warmup=200000，samples=5）：

| 样本 | 原 hand | hand_v2 | 提升 |
|---|---:|---:|---:|
| http_small | 126.3 ns | 113.6 ns | ~10% |
| http.txt | 157.0 ns | 140.0 ns | ~11% |
| http_med | 342.1 ns | 282.8 ns | ~17% |
| http_large | 788.7 ns | 542.3 ns | **~31%** |
| http_cap_req | 151.3 ns | 134.4 ns | ~11% |
| http_mime_req | 136.4 ns | 117.6 ns | ~14% |
| http_split_req | 149.0 ns | 127.4 ns | ~15% |

冷缓存（7 样本轮转，N=200000，`-w 0 -s 5 -c`）：

| 轮次 | 原 hand | hand_v2 | 提升 |
|---|---:|---:|---:|
| 1 | 585.3 ns | 439.4 ns | ~25% |
| 2 | 587.1 ns | 414.4 ns | ~29% |

结论：`find_hdr_end()` 的预扫描确实是此前最大的一块开销；去掉后 hand 的热缓存成绩已经重新快于 pico SSE4.2（除 `http_large` 仍为 l2http 最快）。

### 13.2 第二刀：把每行两次 `memchr` 改成一次扫描

在 `hand_v2.c` 基础上尝试了三种写法：

1. **`hand_v3_scalar.c`**：标量循环从行首扫到 `\r`，同时记录第一个 `:`；
2. **`hand_v3_hybrid.c`**：先用标量循环从行首扫到 `:` 或 `\r`（名字通常很短），找到冒号后再用 `memchr('\r')` 扫 value 部分；
3. **`hand_v3_sse2.c`**：SSE2 一次处理 16B，同时 `_mm_cmpeq_epi8` 比较 `:` 和 `\r`，用 `movemask` / `ctz` 找出最早命中的字符。

热缓存完整对比（N=1e6，warmup=200000，samples=5，avg ns）：

| 样本 | noscan 基线 | scalar 单遍 | hybrid 单遍 | SSE2 单遍 |
|---|---:|---:|---:|---:|
| http_small | 113.6 | 181.4 | 137.0 | **97.3** |
| http.txt | 139.4 | 368.6 | 165.1 | **136.2** |
| http_med | 282.3 | 543.0 | 385.2 | **250.2** |
| http_large | 553.0 | 1250.2 | 849.7 | **433.5** |
| http_cap_req | 134.7 | 360.7 | 172.9 | **125.3** |
| http_mime_req | 119.7 | 224.9 | 150.5 | **109.6** |
| http_split_req | 127.2 | 344.5 | 167.5 | **119.7** |

- **标量单遍明显更慢**（比 noscan 慢约 1.6–2.7×），因为每个字节都要做分支判断，远不如 glibc `memchr` 的 SIMD；
- **hybrid（名字标量 + value memchr）也更慢**（约 1.2–1.5×）；
- 只有 **SSE2 一次同时比较两个字符** 胜出：相对 noscan 热缓存快约 2–22%，`http_large` 550→433 ns；

冷缓存（7 样本轮转，N=200000，`-w 0 -s 5 -c`）：

| 轮次 | noscan 基线 | SSE2 单遍 | 提升 |
|---|---:|---:|---:|
| 1 | 422.2 ns | 379.9 ns | ~10% |
| 2 | 423.2 ns | 387.1 ns | ~9% |

### 13.3 结论

- **`find_hdr_end()` 预扫描**是最大收益来源（热缓存 ~10–31%，冷缓存 ~25–29%）；
- **每行两次 `memchr` 合并成标量单遍反而更慢**，必须有 SIMD 才划算；SSE2 双字符扫描还能再带来约 2–22%（热）和约 9–10%（冷）；
- **原 hand → 最终 SSE2 变体**：热缓存各样本快约 1.15–1.82×（`http_large` 788.7→433.5 ns），冷缓存 585–587→380–387 ns；`http_large` 仍落后于 l2http 的 335 ns，但已经明显快于 pico SSE4.2 的 743.5 ns（热）/543 ns（冷）；
- 变体文件：`hand_v2.c`、`hand_v3_scalar.c`、`hand_v3_hybrid.c`、`hand_v3_sse2.c`（原 `hand.c` 保持不变，尚未合入）。

## 14. 六算法热/冷缓存最终对比（2026-12-21）

用户把 `hand_v2.c`（无预扫描）和 `hand_v3_sse2.c` 加入构建，算法列表变为六个：
`mpm`、`hand`、`handv2`、`handv3`、`l2http`、`pico`（`handv2` = noscan，`handv3` = noscan + SSE2 双字符扫描）。
已重新完整编译；pico 仍带 `-msse4.2`，llhttp 仍启用 `LLHTTP_SSE42_DISPATCH`。

### 14.1 热缓存（单样本，N=1,000,000，warmup=200,000，samples=5，avg ns）

| 样本 | mpm | hand | handv2 | handv3 | l2http | pico |
|---|---:|---:|---:|---:|---:|---:|
| http_small | 299.4 | 124.6 | 116.4 | **88.1** | 240.3 | 120.7 |
| http.txt | 350.7 | 156.4 | 132.0 | **117.0** | 345.0 | 152.7 |
| http_med | 612.4 | 338.5 | 265.5 | **225.3** | 529.5 | 314.4 |
| http_large | 1078.4 | 781.9 | 557.7 | 414.6 | **321.6** | 729.9 |
| http_cap_req | 325.1 | 152.4 | 130.3 | **111.5** | 292.2 | 146.0 |
| http_mime_req | 283.4 | 134.0 | 117.1 | **95.6** | 257.7 | 131.2 |
| http_split_req | 330.8 | 147.8 | 122.8 | **103.2** | 285.2 | 139.8 |

![六算法热缓存对比](bench_hot_6algo.png)

- `handv3` 在 6/7 个样本最快；`http_large` 仍是 `l2http` 最快（321.6 ns）。
- 从 `hand` → `handv2`（去掉 `find_hdr_end` 预扫描）→ `handv3`（再加 SSE2 单遍）逐级提升明显。

### 14.2 冷缓存（7 样本轮转，N=200,000，`-w 0 -s 5 -c`，跑 3 次）

| 算法 | 3 次均值 (ns) | 最小–最大范围 (ns) |
|---|---:|---:|
| mpm | 685.9 | 681.1–691.5 |
| hand | 573.3 | 570.5–576.5 |
| handv2 | 417.7 | 412.6–421.5 |
| **handv3** | **364.4** | 363.4–365.4 |
| l2http | 439.1 | 432.2–446.6 |
| pico | 544.7 | 528.3–557.1 |

![六算法冷缓存对比](bench_cold_6algo.png)

- 冷缓存下 `handv3` 最快（均值 364.4 ns），比 `hand` 低约 36%，比 `l2http` 低约 17%；
- `handv2` 与 `l2http` 接近（417.7 vs 439.1 ns），`pico` SSE4.2 为 544.7 ns，`hand` 原版 573.3 ns；
- 图中柱为 3 次均值，误差线为最小–最大范围。
