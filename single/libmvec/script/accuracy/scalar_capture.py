#!/usr/bin/env python3
"""Capture scalar_strict rounding observations from the frozen corpus.

This is the scalar counterpart of the vector accuracy collector.  It links one
ordinary scalar libm call (no libmvec and no vector probe), runs RNE
(round-to-nearest, ties-to-even) by default, and writes the nine-column lanes
CSV consumed by the independent analyzer.  The legacy five-mode capture is
available only through --all-frms for historical diagnostics; S1 uses RNE only.
This tool only records the raw observations and their identity.
"""
from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
LIB = HERE.parent.parent
ROOT = LIB.parents[1]
RUNTIME = LIB / "runtime"
ACCURACY = LIB / "tests" / "accuracy"
LINKER = ROOT / "thirdparty" / "link.ld"
TLS_LD = ROOT / "autovec" / "tls.ld"
AM = ROOT / "thirdparty" / "am-riscv64-xs.a"
KLIB = ROOT / "thirdparty" / "klib-riscv64-xs.a"
ANSI = re.compile(r"\x1b\[[0-9;]*m")
OBS = re.compile(r"^S,(\d+),(\d+),0x([0-9a-f]+),0x([0-9a-f]+),(\d+),(-?\d+)$")


def sha(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def run(command: list[str], label: str) -> subprocess.CompletedProcess:
    result = subprocess.run(command, text=True, capture_output=True)
    if result.returncode:
        sys.stderr.write(f"{label} failed ({result.returncode})\n")
        sys.stderr.write(result.stdout)
        sys.stderr.write(result.stderr)
        raise SystemExit(1)
    return result


def header_values(path: Path) -> tuple[int, int, list[int], list[int]]:
    text = path.read_text(encoding="ascii")
    count_match = re.search(r"#define\s+DATA_COUNT\s+(\d+)\b", text)
    if not count_match:
        raise SystemExit(f"{path}: missing DATA_COUNT")
    arrays: dict[str, list[int]] = {}
    bits = 0
    for match in re.finditer(
            r"static const uint(32|64)_t\s+(\w+)\[[^\]]+\]\s*=\s*\{(.*?)\};",
            text, re.S):
        width = int(match.group(1))
        values = [int(value, 16) for value in re.findall(r"0x([0-9a-fA-F]+)", match.group(3))]
        arrays[match.group(2)] = values
        if match.group(2) in ("input_bits", "reference_bits"):
            bits = width
    for name in ("input_bits", "reference_bits"):
        if name not in arrays:
            raise SystemExit(f"{path}: missing {name}[]")
    count = int(count_match.group(1))
    if len(arrays["input_bits"]) != count or len(arrays["reference_bits"]) != count:
        raise SystemExit(f"{path}: array length does not match DATA_COUNT")
    return bits, count, arrays["input_bits"], arrays["reference_bits"]


def compiler_library(cc: str, name: str) -> Path:
    result = run([cc, "-march=rva23u64", "-mabi=lp64d", "-print-file-name=" + name],
                 f"locate {name}")
    path = Path(result.stdout.strip())
    if not path.is_file():
        raise SystemExit(f"compiler-resolved library missing: {name}={path}")
    return path.resolve()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cc", required=True, help="RISC-V GCC driver")
    parser.add_argument("--header", required=True, type=Path,
                        help="frozen corpus header, usually <function>.h")
    parser.add_argument("--function", required=True, help="scalar math function name")
    parser.add_argument("--output", required=True, type=Path,
                        help="capture directory; created if absent")
    parser.add_argument("--samples", type=int, default=0,
                        help="prefix count; default: all DATA_COUNT entries")
    frm_group = parser.add_mutually_exclusive_group()
    frm_group.add_argument("--frm", choices=("RNE",), default="RNE",
                           help="scalar accuracy frm; RNE is the canonical and default mode")
    frm_group.add_argument("--all-frms", action="store_true",
                           help="legacy diagnostic: capture all five RISC-V frms")
    parser.add_argument("--nemu", type=Path, help="NEMU executable; omit with --build-only")
    parser.add_argument("--max-instr", type=int, default=2_000_000_000)
    parser.add_argument("--timeout", type=int, default=1800)
    parser.add_argument("--expect-sha256", help="refuse a different frozen header")
    parser.add_argument("--build-only", action="store_true")
    args = parser.parse_args(argv)

    header = args.header.expanduser().resolve()
    if not header.is_file():
        raise SystemExit(f"header not found: {header}")
    actual_sha = sha(header)
    if args.expect_sha256 and actual_sha != args.expect_sha256:
        raise SystemExit(f"header SHA mismatch: {header}; got {actual_sha}")
    width, count, inputs, references = header_values(header)
    if width != 32:
        raise SystemExit("scalar_capture currently records binary32 corpora only")
    samples = count if args.samples == 0 else args.samples
    if not 0 < samples <= count:
        raise SystemExit(f"--samples must be in 1..{count}")
    frm_count = 5 if args.all_frms else 1
    frm_name = "RNE" if not args.all_frms else "ALL"
    if args.nemu or not args.build_only:
        if args.nemu is None:
            raise SystemExit("--nemu is required unless --build-only is used")
        if not args.nemu.expanduser().is_file():
            raise SystemExit(f"NEMU not found: {args.nemu}")

    cc = shutil.which(args.cc) or args.cc
    cc_path = Path(cc).expanduser().resolve()
    if not cc_path.is_file():
        raise SystemExit(f"compiler not found: {args.cc}")
    cc_sha256 = sha(cc_path)
    output = args.output.expanduser().resolve()
    output.mkdir(parents=True, exist_ok=True)
    build = output / "build"
    build.mkdir(exist_ok=True)

    common = ["-march=rva23u64", "-mabi=lp64d", "-mcmodel=medany", "-fno-pie"]
    compile_flags = [*common, "-O2", "-fno-builtin", "-fno-tree-vectorize",
                     "-frounding-math", "-I" + str(header.parent)]
    obj = build / "scalar_capture.o"
    run([str(cc_path), *compile_flags, f'-DDATA_HEADER="{header.name}"',
         "-DSINGLE=1", "-DFUNC=" + args.function, f"-DSAMPLE_COUNT={samples}",
         f"-DFRM_COUNT={frm_count}",
         "-c", str(ACCURACY / "scalar_capture.c"), "-o", str(obj)], "compile scalar capture")
    runtime = build / "runtime.o"
    run([str(cc_path), *common, "-O2", "-ffreestanding", "-fno-builtin", "-fno-tree-vectorize",
         "-I" + str(ROOT / "autovec"), "-c", str(ROOT / "single/common/am_runtime.c"),
         "-o", str(runtime)], "compile runtime")
    elf = output / f"scalar-{args.function}.elf"
    libm = compiler_library(str(cc_path), "libm.a")
    run([str(cc_path), *common, "-nostdlib", "-static", "-no-pie", str(obj), str(runtime),
         "-Wl,--wrap=_trm_init", "-Wl,--build-id=none",
         "-T", str(TLS_LD), "-T", str(LINKER), str(AM),
         "-Wl,--start-group", str(KLIB), str(libm),
         str(compiler_library(str(cc_path), "libc.a")), str(compiler_library(str(cc_path), "libgcc.a")),
         "-Wl,--end-group", "-o", str(elf)], "link scalar capture")

    image = output / f"scalar-{args.function}.bin"
    objcopy = cc_path.with_name(cc_path.name.replace("gcc", "objcopy"))
    if not objcopy.is_file():
        raise SystemExit(f"objcopy not found beside compiler: {objcopy}")
    run([str(objcopy), "-O", "binary", str(elf), str(image)], "objcopy scalar capture")

    stdout_path, stderr_path = output / "nemu.stdout", output / "nemu.stderr"
    observations = []
    if not args.build_only:
        command = [str(args.nemu.expanduser()), "-b", f"--max-instr={args.max_instr}", str(image)]
        try:
            result = subprocess.run(command, text=True, capture_output=True,
                                    timeout=args.timeout)
        except subprocess.TimeoutExpired:
            raise SystemExit(f"NEMU timed out after {args.timeout}s")
        stdout_path.write_text(result.stdout, encoding="utf-8")
        stderr_path.write_text(result.stderr, encoding="utf-8")
        if result.returncode:
            raise SystemExit(f"NEMU exit code {result.returncode}; see {stdout_path}")
        transcript = ANSI.sub("", result.stdout + result.stderr)
        for line in transcript.splitlines():
            match = OBS.fullmatch(line)
            if match:
                index, frm, x_bits, y_bits, flags, error = match.groups()
                observations.append((int(index), int(frm), int(x_bits, 16),
                                     int(y_bits, 16), int(flags), int(error)))
        expected = samples * frm_count
        expected_frms = list(range(frm_count))
        if len(observations) != expected:
            raise SystemExit(f"expected {expected} observations, got {len(observations)}")
        for index in range(samples):
            block = observations[index * frm_count:(index + 1) * frm_count]
            if ([row[0] for row in block] != [index] * frm_count
                    or [row[1] for row in block] != expected_frms):
                raise SystemExit(f"observation order is not sample-major/{frm_name} frm order")
        lanes = output / "lanes.csv"
        with lanes.open("w", newline="", encoding="utf-8") as stream:
            stream.write("function,interface,lmul,sample_id,frm,x_bits,z_bits,y_bits,ref_bits\n")
            for index, frm, x_bits, y_bits, flags, error in observations:
                if x_bits != inputs[index]:
                    raise SystemExit(f"sample C{index}: captured x differs from header")
                stream.write(
                    f"{args.function},scalar,1,C{index},{frm},0x{x_bits:08x},,"
                    f"0x{y_bits:08x},0x{references[index]:08x}\n")
        summary = output / "capture.tsv"
        summary.write_text(
            "key\tvalue\n"
            f"function\t{args.function}\n"
            f"interface\tscalar\n"
            f"lmul\t1\n"
            f"samples\t{samples}\n"
            f"data_count\t{count}\n"
            f"header\t{header}\n"
            f"header_sha256\t{actual_sha}\n"
            f"cc\t{cc_path}\n"
            f"cc_sha256\t{cc_sha256}\n"
            f"binary\t{image}\n"
            f"binary_sha256\t{sha(image)}\n"
            f"nemu\t{args.nemu.expanduser().resolve()}\n"
            f"nemu_sha256\t{sha(args.nemu.expanduser().resolve())}\n"
            f"libm\t{libm}\n"
            f"libm_sha256\t{sha(libm)}\n"
            f"observations\t{len(observations)}\n"
            f"frm\t{frm_name}\n",
            encoding="utf-8")
        print(f"lanes={lanes}")
        print(f"capture={summary}")
        print("judge: python3 -B script/accuracy/max_ulp.py "
              f"{lanes} --oracle-dir {header.parent} --profile perf "
              f"--functions {args.function} --scalar --frm {frm_name}")
    else:
        print(f"binary={image}")
        print(f"binary_sha256={sha(image)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
