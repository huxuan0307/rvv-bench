#!/usr/bin/env python3
"""把一次测量输出整理成证据目录（五件套 / 四件套），并生成 SHA256SUMS。

设计边界：
- **只搬运与校验，不生成测量数据**：输入是 `iterate_throughput.py` / `mpfr_accuracy.py`
  等工具已经跑出来的目录；本脚本不启动仿真、不改数值。
- **幂等**：同一 `--src` + 同样参数重复执行，产出逐字节一致（排序固定）。
- **失败不静默**：缺文件、SHA 不一致、身份字段不全 → 非零退出并逐条报原因。

用法：
  package_evidence.py --kind perf --src runs/xxx --dst evidence/perf/m1-vla-nomask/glibc@SDK@...
                      --identity SDK@emuSHA@ref@DRAM@vlen128 \
                      --identity-field SDK=... --identity-field EMU_SHA=... ... \
                      --identity-field measure_started_at=2026-11-25T00:00:00+08:00 \
                      --identity-field measure_finished_at=2026-11-25T00:30:00+08:00 \
                      --command "<实际命令>"
  package_evidence.py --kind accuracy ...
  package_evidence.py --selftest

输出约定（与其它工具一致）：
  成功：`RESULT: pass kind=<k> files=<n> sha256=<前12位>`
  失败：逐行 `REASON: <CODE> <ARG>`，末行 `RESULT: fail`
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import io
import os
import re
import shutil
import sys
import tempfile

# 每类证据的必需文件（顺序即写入顺序）
# 输入候选名（按顺序取第一个存在的）；真实工具产出是 summary.csv，
# 统一转存为 summary.tsv（仓库新口径）。
REQUIRED = {
    "perf": (("run.tsv", "run.csv"), ("summary.tsv", "summary.csv")),
    "accuracy": (("summary.tsv", "summary.csv"),),
}
# identity.txt 固定 8 行（顺序固定）
IDENTITY_KEYS = ("SDK", "EMU_SHA", "REF", "DRAM", "VLEN", "ELF_SHA256",
                 "measure_started_at", "measure_finished_at")
# 不参与 SHA256SUMS 的项
SKIP_IN_SUMS = ("SHA256SUMS",)
SKIP_DIRS = ("raw",)


def log(msg: str = "") -> None:
    print(msg)


def _read_text(path: str) -> str:
    with io.open(path, "r", encoding="utf-8", errors="replace") as fp:
        return fp.read()


def _sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _walk_files(root: str):
    """返回 root 下所有普通文件的相对路径（排序、跳过 SKIP 项）。"""
    out = []
    for base, dirs, files in os.walk(root):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS)
        for name in sorted(files):
            if name in SKIP_IN_SUMS:
                continue
            path = os.path.join(base, name)
            out.append(os.path.relpath(path, root).replace(os.sep, "/"))
    return out


def validate(kind: str, src: str, fields: dict) -> list:
    """返回 (reasons, detail)。"""
    reasons, detail = [], []
    if kind not in REQUIRED:
        return [("BAD_KIND", kind)], ["kind 只能是 perf / accuracy"]
    if not os.path.isdir(src):
        return [("IO_ERROR", src)], ["--src 不存在或不是目录：%s" % src]
    for group in REQUIRED[kind]:
        hit = next((n for n in group if os.path.isfile(os.path.join(src, n))), None)
        if hit is None:
            reasons.append(("MISSING_INPUT", "/".join(group)))
            detail.append("%s 缺少必需文件：%s" % (kind, "/".join(group)))
    # 身份字段：8 项必须齐；EMU_SHA 必须 40 位十六进制
    for key in IDENTITY_KEYS:
        if not fields.get(key, "").strip():
            reasons.append(("MISSING_IDENTITY_FIELD", key))
            detail.append("身份字段缺失：%s" % key)
    emu = fields.get("EMU_SHA", "").strip()
    if emu and not (len(emu) in (40, 64) and all(c in "0123456789abcdefABCDEF" for c in emu)):
        reasons.append(("BAD_EMU_SHA", emu[:16]))
        detail.append("EMU_SHA 必须是 40 位(SHA-1) 或 64 位(SHA-256) 十六进制全串：%r" % emu)
    elf = fields.get("ELF_SHA256", "").strip()
    if elf and not (len(elf) == 64 and all(c in "0123456789abcdefABCDEF" for c in elf)):
        reasons.append(("BAD_ELF_SHA256", elf[:16]))
        detail.append("ELF_SHA256 必须是 64 位十六进制：%r" % elf)
    if fields.get("VLEN", "").strip() and not re.fullmatch(r"vlen\d+", fields["VLEN"].strip().lower()):
        reasons.append(("BAD_VLEN", fields["VLEN"]))
        detail.append("VLEN 须形如 vlen128：%r" % fields["VLEN"])
    if "vlen" not in fields.get("VLEN", "").lower():
        reasons.append(("BAD_VLEN", fields.get("VLEN", "")))
        detail.append("VLEN 字段须含 vlen（如 vlen128）：%r" % fields.get("VLEN", ""))
    for key in ("measure_started_at", "measure_finished_at"):
        if fields.get(key, "").strip() and "T" not in fields[key]:
            reasons.append(("BAD_TIME", key))
            detail.append("%s 须为 ISO 时间（含 T）：%r" % (key, fields[key]))
    return reasons, detail


def _convert_to_tsv(src: str, dst: str) -> None:
    """把 CSV/TSV 统一写成制表符分隔的 .tsv。

    只改后缀不转换分隔符会让下游按 tab 解析时读到一行整串（G5 门禁会判失败）。
    保留原始内容行序与字段值，只替换分隔符；非 CSV/TSV 原样复制。
    """
    ext = os.path.splitext(src)[1].lower()
    if ext not in (".csv", ".tsv"):
        shutil.copyfile(src, dst)
        return
    with io.open(src, "r", encoding="utf-8", newline="") as fp:
        rows = list(csv.reader(fp, delimiter="\t" if ext == ".tsv" else ","))
    with io.open(dst, "w", encoding="utf-8", newline="") as fp:
        w = csv.writer(fp, delimiter="\t", lineterminator="\n")
        w.writerows(rows)


def package(kind: str, src: str, dst: str, identity: str, command: str,
            fields: dict, extra_files: list | None = None, force: bool = False) -> dict:
    """执行打包；返回 stats。前置校验通过后调用。"""
    if os.path.isdir(dst) and os.listdir(dst) and not force:
        raise SystemExit("REASON: DST_NOT_EMPTY %s（加 --force 复用会混入上一次证据）" % dst)
    os.makedirs(dst, exist_ok=True)

    # 1) 复制必需文件 + 额外文件
    copied = []
    for group in REQUIRED[kind]:
        hit = next((n for n in group if os.path.isfile(os.path.join(src, n))), None)
        if hit is None:
            continue
        out_name = os.path.splitext(hit)[0] + ".tsv"
        _convert_to_tsv(os.path.join(src, hit), os.path.join(dst, out_name))
        copied.append(out_name)
    for name in (extra_files or []):
        sp = os.path.join(src, name)
        if os.path.isfile(sp):
            shutil.copyfile(sp, os.path.join(dst, os.path.basename(name)))
            copied.append(os.path.basename(name))

    # 2) identity.txt：固定 8 行 https:// 顺序
    with io.open(os.path.join(dst, "identity.txt"), "w", encoding="utf-8") as fp:
        ptr = identity.strip()
        if ptr:
            fp.write("# identity: %s\n" % ptr)
        for key in IDENTITY_KEYS:
            fp.write("%s=%s\n" % (key, fields[key].strip()))

    # 3) command.txt：可复跑命令（含 summary 换算方式说明）
    with io.open(os.path.join(dst, "command.txt"), "w", encoding="utf-8") as fp:
        fp.write("# 复跑命令（原样复制，不含包装）\n")
        fp.write((command or "").strip() + "\n")
        fp.write("# 汇总口径：summary.tsv 由测量工具直接产出，本脚本不重算数值\n")

    # 4) SHA256SUMS：相对路径 + 两空格 + 文件名（sha256sum 兼容格式）
    names = _walk_files(dst)
    lines = ["%s  %s" % (_sha256(os.path.join(dst, n)), n) for n in names]
    with io.open(os.path.join(dst, "SHA256SUMS"), "w", encoding="utf-8") as fp:
        fp.write("\n".join(lines) + ("\n" if lines else ""))
    sums_sha = _sha256(os.path.join(dst, "SHA256SUMS"))

    return {"files": len(names) + 1, "sha256": sums_sha, "copied": copied}


def _parse_fields(pairs: list) -> dict:
    out = {}
    for item in pairs or []:
        if "=" not in item:
            raise SystemExit("REASON: BAD_IDENTITY_FIELD %s\nRESULT: fail" % item)
        key, val = item.split("=", 1)
        out[key.strip()] = val.strip()
    return out


# ---------------- 自检（负控内置） ----------------

def _make_src(kind: str, base: str) -> str:
    os.makedirs(base, exist_ok=True)
    if kind == "perf":
        with io.open(os.path.join(base, "run.tsv"), "w", encoding="utf-8") as fp:
            fp.write("run_id\tphase\tstatus\nr1\tperf\tpassed\n")
        with io.open(os.path.join(base, "summary.tsv"), "w", encoding="utf-8") as fp:
            fp.write("function\tmode\tcycles_per_element\tsample_cv\tgate\n")
            fp.write("sinf\tauto_m1\t18.50\t0.0042\tok\n")
    else:
        with io.open(os.path.join(base, "summary.tsv"), "w", encoding="utf-8") as fp:
            fp.write("samples\tworst_upper_ulp\tu10_pass\tu35_pass\tstate_fail\t"
                     "mask_active_mismatch\tverdict_1_0\tverdict_3_5\n")
            fp.write("100095\t0.85\t100095\t100095\t0\t0\tpass\tpass\n")
    return base


def _fields() -> dict:
    return {
        "SDK": "gcc-16.1.0-20261105",
        "EMU_SHA": "a" * 40,
        "REF": "riscv64-nemu-interpreter-so-fixvfredusum",
        "DRAM": "DRAMsim3-VLEN128",
        "VLEN": "vlen128",
        "ELF_SHA256": "b" * 64,
        "measure_started_at": "2026-11-25T00:20:00+08:00",
        "measure_finished_at": "2026-11-25T00:50:00+08:00",
    }


def _run_selftest() -> int:
    cases = []

    tmp = tempfile.mkdtemp(prefix="pkg-evid-")
    try:
        for kind in ("perf", "accuracy"):
            src = _make_src(kind, os.path.join(tmp, kind, "src"))
            dst = os.path.join(tmp, kind, "dst")

            def ok(kind=kind, src=src, dst=dst):
                r, _ = validate(kind, src, _fields())
                return r
            cases.append(("valid_%s" % kind, ok, False))

            def miss_input(kind=kind, src=src):
                return validate(kind, os.path.join(src, "nope"), _fields())[0]
            cases.append(("missing_src_%s" % kind, miss_input, True))

            def miss_field(kind=kind, src=src):
                f = _fields(); f["EMU_SHA"] = ""
                return validate(kind, src, f)[0]
            cases.append(("missing_emu_%s" % kind, miss_field, True))

            def bad_sha(kind=kind, src=src):
                f = _fields(); f["EMU_SHA"] = "xyz"
                return validate(kind, src, f)[0]
            cases.append(("bad_emu_%s" % kind, bad_sha, True))

            def bad_vlen(kind=kind, src=src):
                f = _fields(); f["VLEN"] = "128"
                return validate(kind, src, f)[0]
            cases.append(("bad_vlen_%s" % kind, bad_vlen, True))

            def bad_time(kind=kind, src=src):
                f = _fields(); f["measure_started_at"] = "2026-11-25 00:20"
                return validate(kind, src, f)[0]
            cases.append(("bad_time_%s" % kind, bad_time, True))

            # 打包后 SHA256SUMS 可复验
            def sums_ok(kind=kind, src=src, dst=dst):
                shutil.rmtree(dst, ignore_errors=True)
                stats = package(kind, src, dst, "id@x", "cmd", _fields())
                lines = _read_text(os.path.join(dst, "SHA256SUMS")).strip().splitlines()
                bad = 0
                for ln in lines:
                    digest, name = ln.split("  ", 1)
                    if _sha256(os.path.join(dst, name)) != digest:
                        bad += 1
                return [] if (bad == 0 and stats["files"] >= 4) else [("BAD_SUMS", str(bad))]
            cases.append(("sums_consistent_%s" % kind, sums_ok, False))

        passed = 0
        for name, fn, expect_fail in cases:
            got = fn()
            ok = bool(got) if expect_fail else not got
            if ok:
                passed += 1
                log("  %-22s pass %s" % (name, got[0][0] if got else "-"))
            else:
                log("  %-22s fail %s" % (name, got))
        log("SELFTEST: %s cases=%d" % ("pass" if passed == len(cases) else "fail", len(cases)))
        return 0 if passed == len(cases) else 1
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(
        description="把一次测量输出整理成证据目录（五件套/四件套）+ SHA256SUMS",
        epilog="REASON 码：BAD_KIND / IO_ERROR / MISSING_INPUT / MISSING_IDENTITY_FIELD / "
               "BAD_EMU_SHA / BAD_VLEN / BAD_TIME")
    ap.add_argument("--kind", choices=("perf", "accuracy"), help="证据类别")
    ap.add_argument("--src", help="测量输出目录（含 run/summary 等）")
    ap.add_argument("--dst", help="证据目录（不存在则创建）")
    ap.add_argument("--identity", default="", help="五段身份串 SDK@emuSHA@ref@DRAM@vlen128")
    ap.add_argument("--identity-field", action="append", metavar="K=V",
                    help="身份字段，可重复；需要 SDK/EMU_SHA/REF/DRAM/VLEN/ELF_SHA256/"
                         "measure_started_at/measure_finished_at 全部 8 项")
    ap.add_argument("--command", default="", help="实际复跑命令（写进 command.txt）")
    ap.add_argument("--extra", action="append", metavar="FILE",
                    help="额外随证据复制的文件（相对 --src），可重复")
    ap.add_argument("--force", action="store_true", help="允许复用非空证据目录（会混入旧文件）")
    ap.add_argument("--verbose", action="store_true", help="输出中文详情")
    ap.add_argument("--selftest", action="store_true", help="跑内置负控")
    args = ap.parse_args(argv)

    if args.selftest:
        return _run_selftest()
    if not args.kind or not args.src or not args.dst:
        log("REASON: IO_ERROR 缺少 --kind/--src/--dst")
        log("RESULT: fail")
        return 2

    fields = _parse_fields(args.identity_field)
    reasons, detail = validate(args.kind, args.src, fields)
    if args.verbose:
        for d in detail:
            log("  " + d)
    if reasons:
        for code, arg in reasons:
            log("REASON: %s %s" % (code, arg))
        log("RESULT: fail")
        return 1

    stats = package(args.kind, args.src, args.dst, args.identity, args.command,
                    fields, args.extra, args.force)
    log("RESULT: pass kind=%s files=%d sha256=%s"
        % (args.kind, stats["files"], stats["sha256"][:12]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
