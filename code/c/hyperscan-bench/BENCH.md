# hyperscan-bench 性能测试记录

记录 Hyperscan 多模匹配在不同条件下的性能测试结果与分析。

## 1. 测试环境与方法

- 环境：WSL2 Ubuntu，`gcc -O2 -DNDEBUG`，`libhs`（pkg-config `libhs`）。
- 模式：`HS_MODE_BLOCK`；规则文件没有 flags 列，所有规则 `flags = 0`（Hyperscan 默认语义）。
- 数据：当前测试的是纯文本 ASCII 数据（由 `gen_bench_data.py` 生成，每 `--line-width`（默认 80）字节插入换行）。
- 规则格式：每行 `<id> <pattern>`；pattern 保留行尾空格。
- 计时：`clock_gettime(CLOCK_MONOTONIC)` 只包住 `hs_scan` 调用；规则加载、database 编译、`hs_alloc_scratch`、数据文件读取都不计入。
- 预热：默认先执行 `warmup` 次 `hs_scan`；正式测试跑 `samples` 轮，每轮 `loop` 次 `hs_scan`，记录 best / avg、rate（M scans/s）和 throughput（MiB/s）。
- 每次 `hs_scan` 前重置 `match_count`，输出中的 `matches/scan` 是最后一次扫描的回调次数。
- 数据文件、规则文件均可由 `gen_bench_data.py` 生成。

## 2. 功能验证

这些只是冒烟测试，用来确认规则/数据读取与计数正确，不作为正式性能结论。

| 场景 | 结果 |
|---|---:|
| 10 条规则 + 1 MiB 随机文本，`--matches 0` | `matches/scan = 0` |
| 5 条规则 + 4096 B，注入 3 个命中 | `matches/scan = 3` |
| 5 个 pattern、每个 `copies=2`（不同 id）+ 2 个注入位置 | `matches/scan = 4` |
| 1 个 pattern、`copies=10 --same-id` + 1 个注入位置 | `matches/scan = 1` |
| 手工规则 `7 Host: ` + 数据 `Host: example.com\r\n` | 命中 1 次，说明 pattern 尾部空格被保留 |

另外验证了文本数据生成：1024 B 生成数据全部是可打印 ASCII + 换行（11 个 `\n`），`--matches 2` 时 `matches/scan=2`。

## 3. 已测性能：重复 pattern 的不同 id vs 相同 id

### 3.1 测试条件

```bash
# 100 份相同 pattern，id 各不相同
./gen_bench_data.py --rules-out rules_diff.txt --data-out data.txt \
    --patterns 1 --copies 100 --data-size 64K --matches 1000 --seed 1

# 100 份相同 pattern，id 都相同
./gen_bench_data.py --rules-out rules_same.txt --data-out data2.txt \
    --patterns 1 --copies 100 --same-id --data-size 64K --matches 1000 --seed 1

# 两次测试使用同一数据文件 /tmp/hsb_cb/data.txt
./bench -r rules_diff.txt -d data.txt -n 300 -w 50 -s 3
./bench -r rules_same.txt -d data.txt -n 300 -w 50 -s 3
```

数据：64 KiB 文本，注入 1000 个 pattern 出现位置。规则：同一个 pattern（`hsbench_0`）重复 100 份。

### 3.2 结果（avg 单次 hs_scan，N=300，warmup=50，samples=3）

| 规则 | `matches/scan` | best | avg | throughput |
|---|---:|---:|---:|---:|
| 100 份相同 pattern，**不同 id** | 100000 | 252344.7 ns | 258736.8 ns | 241.56 MiB/s |
| 100 份相同 pattern，**相同 id（--same-id）** | 1000 | 12952.0 ns | 13974.3 ns | 4472.49 MiB/s |

- 相同 id 版本比不同 id 版本平均快 **约 18.5 倍**（`258736.8 / 13974.3 ≈ 18.5`）。
- 两者的回调次数相差 **100 倍**：`matches/scan` 分别为 100000 和 1000。
- 数据中实际有 1000 个命中位置；100 份不同 id 的重复规则让每个位置产生 100 个报告，1000×100=100000 次回调。
- 相同 id 的重复报告被 Hyperscan 去重/合并，每个位置只看到 1 次回调。

### 3.3 回调开销估算

由差值粗略估算：

```text
(258736.8 ns - 13974.3 ns) / (100000 - 1000) ≈ 2.47 ns / 次额外报告
```

这个 2.47 ns 包括：Hyperscan 内部报告分发/遍历、间接调用用户回调、以及 `match_count++`。也就是说**单次回调/报告并不贵**，但 100 次 id 放大导致总回调次数变成 100000，累计约 0.25 ms。

`match_cb()` 目前几乎只做 `ctx->match_count++`，但不同 id 的每个报告都必须通知用户代码，不能像相同 id 那样去重。

## 4. 结论与测试设计注意事项

1. **相同 pattern + 相同 id**：Hyperscan 会把相同 id 的重复 report 去重，每个匹配位置所有重复规则合计只回调一次；重复规则对性能影响很小（实测 100 份同 id 仍是 1000 次回调）。
2. **相同 pattern + 不同 id**：每条规则都是独立的 pattern ID，必须分别报告；性能主要随“命中位置数 × 重复规则数”增长。这测到的是**报告/回调放大成本**，不是纯扫描引擎成本。
3. 任何对比都要看 `matches/scan`：
   - 不同 id：约 `命中位置数 × 重复规则数`；
   - 相同 id：约 `命中位置数`。
   如果两边 `matches/scan` 不同，就不是公平的扫描吞吐对比。
4. 要测“模式数量对匹配性能的影响”，应使用**不同的 pattern 串**（或额外机制如 `HS_FLAG_SINGLEMATCH`），不要让同一 pattern 的不同 id 干扰结果。
5. 同一 id 重复规则的 report 去重行为依赖 Hyperscan 版本/内部实现，当前 WSL 环境的实测是每位置 1 次，不宜假设所有版本都如此。
6. 测试数据文本化后用 `--line-width` 插入换行，换行是数据的一部分，可能影响 literal 匹配的字节分布；不同场景应保持相同数据文件/相同种子比较。

## 5. 后续计划测试场景（尚未测）

1. **唯一 pattern 数量**：1 / 10 / 100 / 1000 / 10000 条不同 pattern，固定数据文件，看扫描吞吐变化；区分无命中 vs 有命中。
2. **pattern 长度与前缀分布**：短字面量 / 长字面量、共享前缀 vs 不同前缀（需要给生成脚本增加不同前缀模式）。
3. **数据规模**：几 KB（L1）、几十 KB（L2）、几 MB（L3）、几十 MB（DRAM）以及不同 `--line-width`。
4. **命中密度**：`--matches` 为 0 / 1 / 100 / 10000，固定规则数和数据大小。
5. **重复规则**：`--copies` 从 1 增加到 10/100，比较不同 id 与 `--same-id` 两条曲线。
6. **模式复杂度**：字面量 vs 带量词/字符类/分支的正则；不同 flags（如 `HS_FLAG_SOM_LEFTMOST`）需要生成器支持 flags 列后再测。
7. **回调成本隔离**：分别测空 callback、`match_count++`、用户自定义回调，量化报告分发与回调体成本。
8. **与其它引擎对比**：如需要，可在同一份文本数据上对比 hand 系列、pico、llhttp 等解析/匹配器。

## 6. 文件说明

- `main.c` / `common.h`：规则文件/数据文件读取、Hyperscan database 编译、block 模式扫描基准。
- `gen_bench_data.py`：生成规则文件与文本数据文件；支持 `--patterns`、`--copies`、`--same-id`、`--data-size`、`--matches`、`--pattern-length`、`--line-width` 等。
- `README.md`：用法说明；详细测试数据与结论记录在本文件。
