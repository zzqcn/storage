# hyperscan-bench

Hyperscan block-mode 多模匹配性能测试程序。

## 构建

```bash
make
# 或 make debug / make release
```

依赖 `libhs`（pkg-config 包名 `libhs`）与 `gcc`。

## 运行

```bash
./bench -r rules.txt -d data.txt
./bench -r rules.txt -d data.txt -n 100000 -w 1000 -s 5
```

选项：

| 选项 | 说明 |
|---|---|
| `-r <file>` | 规则文件，必填 |
| `-d <file>` | 数据文件，必填 |
| `-n <count>` | 每轮 `hs_scan` 调用次数，默认 10000 |
| `-w <count>` | 预热次数（不计时），默认 1000 |
| `-s <count>` | 采样轮数，默认 5 |
| `-h` | 显示帮助 |

输出示例：

```text
rules: rules.txt (100 patterns)
data:  data.txt (1048576 bytes)
N=10000 warmup=1000 samples=5
matches/scan=0
  best=123.4 ns  avg=125.0 ns  rate=80.00 M/s  throughput=800.00 MiB/s
```

- `best` / `avg` 是单次 `hs_scan` 的墙钟时间（ns）。
- `rate` 是每秒多少次 `hs_scan`（M/s）；`throughput` 是扫描数据吞吐（MiB/s）。
- `matches/scan` 是最后一次 `hs_scan` 的回调次数，用来确认数据里有没有命中。
- 计时只包含 `hs_scan`；规则加载、`hs_compile_multi`、`hs_alloc_scratch` 和文件读取不计入。

## 规则文件格式

每行一条规则：

```text
<id> <pattern>
```

- 第一列是无符号整数 id（0 ~ UINT32_MAX）。
- id 后面必须有至少一个空格或 tab；**其后的整行剩余部分**都是 pattern（可以是 Hyperscan 正则表达式）。
- 只去掉行尾的 `\n` / `\r\n`，pattern **尾部的空格会保留**（例如 `123 Host: ` 的 pattern 是 `Host: `）。
- 空行以及第一个非空白字符为 `#` 的行会被跳过。
- 当前规则文件没有 flags 列，所有规则 flags 均为 0（Hyperscan 默认语义；不是 literal 专用模式，模式串按 Hyperscan 正则解释）。

## 数据文件

`-d` 指定的文件按原始字节整块读入，长度可以是任意字节数（当前生成的是可打印 ASCII 文本）。

## 生成测试数据

`gen_bench_data.py` 同时生成规则文件和数据文件（仅依赖 Python 3 标准库）：

```bash
# 100 条规则，1 MiB 随机数据，无命中
python3 gen_bench_data.py --rules-out rules.txt --data-out data.txt \
    --patterns 100 --data-size 1M --matches 0

# 1000 条规则，4 MiB 数据，注入 100 个命中位置
python3 gen_bench_data.py --rules-out r1000.txt --data-out d4m.txt \
    --patterns 1000 --data-size 4M --matches 100 --seed 7

# 每条规则重复 copies 份（不同 id），用于测重复 pattern 的影响
python3 gen_bench_data.py --rules-out rdup.txt --data-out d1m.txt \
    --patterns 100 --copies 10 --data-size 1M --matches 10

# 同一个 pattern 复制 10 份，全部使用相同的 id
python3 gen_bench_data.py --rules-out rsame.txt --data-out d1m.txt \
    --patterns 1 --copies 10 --same-id --data-size 1M --matches 10
```

常用参数：

| 参数 | 默认 | 说明 |
|---|---|---|
| `--rules-out` | `rules.txt` | 输出规则文件 |
| `--data-out` | `data.txt` | 输出文本数据文件 |
| `--patterns` | 100 | 不同 pattern 的数量 |
| `--copies` | 1 | 每个 pattern 写几份 |
| `--same-id` | 关 | 同一 pattern 的 copies 份使用相同 id（不递增；不同 pattern 仍依次分配 id） |
| `--prefix` | `hsbench_` | pattern 前缀 |
| `--pattern-length` | 默认 prefix + 零填充序号 | 固定 pattern 长度（不足用随机小写字母/数字补齐） |
| `--id-start` | 0 | 起始 id |
| `--data-size` | `1M` | 文本数据大小，支持 K/KB/M/MB/G/GB |
| `--line-width` | 80 | 每隔多少字节插入一个换行符（只生成可打印 ASCII 和换行） |
| `--matches` | 0 | 在随机数据中注入的 pattern 出现次数（每个占独立 slot） |
| `--seed` | 1 | 随机种子 |

生成的 pattern 只包含字母、数字和下划线（默认前缀 `hsbench_`），是合法的 Hyperscan 字面量表达式。`--matches` 注入时从生成的 pattern 中随机挑选，并保证每次注入占用单独的数据槽位。

- `--copies > 1` 且不带 `--same-id`：同一个 pattern 写入多份，每份使用不同的 id；一个注入位置通常会命中并回调 `copies` 次。
- `--copies > 1` 且带 `--same-id`：同一个 pattern 写入多份，每份使用同一个 id。WSL 当前 Hyperscan 实测 10 份相同 id/pattern 写入数据库后，一次命中 `matches/scan=1`（看起来相同 id 的报告被去重/合并了）；不同版本不一定保证此行为。
