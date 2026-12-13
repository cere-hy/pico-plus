#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""61 批出件：app 件 + factory 件（boot@0x0 / part@0x8000，两段各补到 0x8000，app@0x10000）。

产物流出同 59/60：`pico<batch>-probe-app-<md5[0:8]>.bin`、`pico<batch>-probe-factory-<md5[0:8]>.bin`。
factory 组装后逐字节回验内嵌 app，长度差不等于 0x10000 即失败。
"""
import argparse
import hashlib
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
SEG = 0x8000
APP_OFF = 0x10000


def md8(p: Path) -> str:
    return hashlib.md5(p.read_bytes()).hexdigest()[:8]


def pad(b: bytes, n: int) -> bytes:
    if len(b) > n:
        raise SystemExit("segment over %d bytes: %d" % (n, len(b)))
    return b + b"\xff" * (n - len(b))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--batch", default="61")
    ap.add_argument("--outdir", default="/workspace")
    args = ap.parse_args()
    out = Path(args.outdir)

    boot = BUILD / "bootloader/bootloader.bin"
    part = BUILD / "partition_table/partition-table.bin"
    app = BUILD / "Read_Pico.bin"
    for p in (boot, part, app):
        if not p.exists():
            raise SystemExit("missing %s" % p)

    factory = pad(boot.read_bytes(), SEG) + pad(part.read_bytes(), SEG) + app.read_bytes()
    if len(factory) - app.stat().st_size != APP_OFF:
        raise SystemExit("factory size mismatch: %d vs app %d" % (len(factory), app.stat().st_size))
    if factory[APP_OFF:] != app.read_bytes():
        raise SystemExit("embedded app not byte-identical")

    app_out = out / ("pico%s-probe-app-%s.bin" % (args.batch, md8(app)))
    shutil.copyfile(app, app_out)
    fac_out = out / ("pico%s-probe-factory-%s.bin" % (args.batch, md8(app_out)))
    fac_out.write_bytes(factory)
    print("app     %s  %d B  md5=%s" % (app_out, app_out.stat().st_size, hashlib.md5(app_out.read_bytes()).hexdigest()))
    print("factory %s  %d B  md5=%s" % (fac_out, fac_out.stat().st_size, hashlib.md5(fac_out.read_bytes()).hexdigest()))
    print("embed   factory[0x10000:] == app: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
