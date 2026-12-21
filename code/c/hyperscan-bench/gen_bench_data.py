#!/usr/bin/env python3
"""Generate Hyperscan benchmark rule/data files.

Rules file format: one rule per line: "<id> <pattern>".
Patterns are generated as literal-friendly ASCII strings (alphanumeric/underscore),
so they can be used directly as Hyperscan expressions.
The data file is generated as viewable ASCII text (printable chars + line breaks).
"""

from __future__ import annotations

import argparse
import random
import string
import sys
from pathlib import Path


TEXT_ALPHABET = (
    string.ascii_letters + string.digits + " .,;:!?-_/()[]{}@#$%^&*+=|~"
).encode("ascii")


def parse_size(text: str) -> int:
    s = text.strip().upper()
    multipliers = {
        "": 1,
        "K": 1024,
        "KB": 1024,
        "M": 1024**2,
        "MB": 1024**2,
        "G": 1024**3,
        "GB": 1024**3,
    }
    suffix = ""
    while s and not s[-1].isdigit():
        suffix = s[-1] + suffix
        s = s[:-1]
    if not s:
        raise argparse.ArgumentTypeError(f"invalid size: {text!r}")
    try:
        value = int(s)
    except ValueError as exc:
        raise argparse.ArgumentTypeError(f"invalid size: {text!r}") from exc
    if suffix not in multipliers:
        raise argparse.ArgumentTypeError(f"invalid size suffix: {suffix!r}")
    return value * multipliers[suffix]


def positive_int(text: str) -> int:
    value = int(text)
    if value <= 0:
        raise argparse.ArgumentTypeError("must be > 0")
    return value


def nonnegative_int(text: str) -> int:
    value = int(text)
    if value < 0:
        raise argparse.ArgumentTypeError("must be >= 0")
    return value


def build_patterns(count: int, prefix: str, length: int | None, rng: random.Random) -> list[str]:
    if any(c in prefix for c in "\r\n"):
        raise ValueError("--prefix must not contain newline characters")
    if prefix[:1].isspace():
        raise ValueError("--prefix must not start with whitespace")

    width = max(1, len(str(count - 1)))
    fill_alphabet = string.ascii_lowercase + string.digits
    patterns: list[str] = []

    for i in range(count):
        base = f"{prefix}{i:0{width}d}"
        if length is not None:
            if len(base) > length:
                raise ValueError(
                    f"--pattern-length {length} is too short for prefix+counter {base!r}"
                )
            remaining = length - len(base)
            if remaining:
                base += "".join(rng.choice(fill_alphabet) for _ in range(remaining))
        patterns.append(base)

    if len(set(patterns)) != len(patterns):
        raise ValueError("generated duplicate patterns; increase --pattern-length or --patterns")
    return patterns


def main() -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Generate a Hyperscan benchmark rules file (id + pattern per line) "
            "and a text data file."
        )
    )
    parser.add_argument("--rules-out", default="rules.txt", help="output rules file (default: %(default)s)")
    parser.add_argument("--data-out", default="data.txt", help="output text data file (default: %(default)s)")
    parser.add_argument("--patterns", type=positive_int, default=100,
                        help="number of distinct patterns (default: %(default)s)")
    parser.add_argument("--copies", type=positive_int, default=1,
                        help="write each pattern this many times (default: %(default)s)")
    parser.add_argument("--same-id", action="store_true",
                        help="copies of a pattern reuse the same id instead of getting distinct ids")
    parser.add_argument("--prefix", default="hsbench_", help="pattern prefix (default: %(default)s)")
    parser.add_argument("--pattern-length", type=positive_int, default=None,
                        help="fixed pattern length; default: prefix + zero-padded index")
    parser.add_argument("--id-start", type=nonnegative_int, default=0,
                        help="first rule id (default: %(default)s)")
    parser.add_argument("--data-size", type=parse_size, default=1024 * 1024,
                        help="text data size, accepts K/M/G suffixes (default: 1M)")
    parser.add_argument("--line-width", type=positive_int, default=80,
                        help="insert a newline every this many bytes in generated text (default: %(default)s)")
    parser.add_argument("--matches", type=nonnegative_int, default=0,
                        help="number of pattern occurrences to inject into random data (default: %(default)s)")
    parser.add_argument("--seed", type=int, default=1, help="random seed (default: %(default)s)")
    args = parser.parse_args()

    rng = random.Random(args.seed)

    try:
        patterns = build_patterns(args.patterns, args.prefix, args.pattern_length, rng)
    except ValueError as exc:
        parser.error(str(exc))

    total_rules = args.patterns * args.copies
    rules_path = Path(args.rules_out)
    rules_path.parent.mkdir(parents=True, exist_ok=True)
    with rules_path.open("w", encoding="utf-8", newline="\n") as f:
        if args.same_id:
            for i, pattern in enumerate(patterns):
                rule_id = args.id_start + i
                for _ in range(args.copies):
                    f.write(f"{rule_id} {pattern}\n")
        else:
            rule_id = args.id_start
            for pattern in patterns:
                for _ in range(args.copies):
                    f.write(f"{rule_id} {pattern}\n")
                    rule_id += 1

    try:
        raw = rng.randbytes(args.data_size)
    except AttributeError:  # Python < 3.9
        raw = bytes(rng.getrandbits(8) for _ in range(args.data_size))

    # Map each random byte to a printable ASCII character, then insert line breaks
    # so the generated file is directly viewable as text.
    table = bytes(TEXT_ALPHABET[b % len(TEXT_ALPHABET)] for b in range(256))
    data = bytearray(raw.translate(table))
    for pos in range(args.line_width - 1, args.data_size, args.line_width):
        data[pos] = 0x0A

    if args.matches:
        if args.data_size == 0:
            parser.error("--matches > 0 requires a non-empty --data-size")
        encoded = [p.encode("utf-8") for p in patterns]
        max_len = max(len(p) for p in encoded)
        slot = args.data_size // args.matches
        if slot < max_len:
            parser.error(
                f"--matches {args.matches} is too large for data size {args.data_size} "
                f"with pattern length {max_len}"
            )
        for j in range(args.matches):
            pat = rng.choice(encoded)
            slack = slot - len(pat)
            off = j * slot + (rng.randrange(slack + 1) if slack else 0)
            data[off : off + len(pat)] = pat

    data_path = Path(args.data_out)
    data_path.parent.mkdir(parents=True, exist_ok=True)
    data_path.write_bytes(data)

    print(f"rules: {rules_path}  patterns={args.patterns} copies={args.copies} entries={total_rules} same_id={args.same_id}")
    print(f"data:  {data_path}  bytes={args.data_size} seed={args.seed}")
    if args.same_id:
        print(f"injected_occurrences={args.matches}  (same-id duplicates: callback count depends on Hyperscan dedup)")
    else:
        print(f"injected_occurrences={args.matches}  approx_callbacks={args.matches * args.copies}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
