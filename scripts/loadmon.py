#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
"""Esegue un comando e ne misura il carico (RX 480 / amdgpu, card1).

  loadmon.py [--card card1] [--interval 0.25] -- COMANDO [ARG...]

Riporta: CPU del processo (media, in % di un core), RSS massimo, occupazione GPU
(gpu_busy_percent: media e p95, di tutto il sistema), VRAM in più rispetto all'avvio
(massimo) e frazione di campioni con la memoria video al livello massimo (pp_dpm_mclk).
"""
import argparse
import os
import subprocess
import sys
import time


def read(path):
    with open(path) as f:
        return f.read()


def dpm_level(path):
    lines = read(path).splitlines()
    for i, l in enumerate(lines):
        if l.rstrip().endswith("*"):
            return i, len(lines)
    return -1, len(lines)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--card", default="card1")
    p.add_argument("--interval", type=float, default=0.25)
    p.add_argument("cmd", nargs=argparse.REMAINDER)
    a = p.parse_args()
    cmd = a.cmd[1:] if a.cmd and a.cmd[0] == "--" else a.cmd
    dev = f"/sys/class/drm/{a.card}/device"
    hz = os.sysconf("SC_CLK_TCK")
    vram0 = int(read(f"{dev}/mem_info_vram_used"))
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd)
    busy, vram, mtop, cpu_last = [], [], [], 0.0
    while proc.poll() is None:
        try:
            st = read(f"/proc/{proc.pid}/stat").rsplit(")", 1)[1].split()
            cpu_last = (int(st[11]) + int(st[12])) / hz
        except (FileNotFoundError, ProcessLookupError, IndexError):
            pass
        busy.append(int(read(f"{dev}/gpu_busy_percent")))
        vram.append(int(read(f"{dev}/mem_info_vram_used")) - vram0)
        lvl, n = dpm_level(f"{dev}/pp_dpm_mclk")
        mtop.append(lvl == n - 1)
        time.sleep(a.interval)
    wall = time.monotonic() - t0
    rss = 0
    try:
        import resource
        rss = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss / 1024
    except Exception:
        pass
    b = sorted(busy) or [0]
    print(f"[loadmon] tempo {wall:.1f} s | CPU {100 * cpu_last / wall:.0f}% | RSS max {rss:.0f} MB | "
          f"GPU occupata media {sum(b) / len(b):.0f}% p95 {b[int(.95 * (len(b) - 1))]}% | "
          f"VRAM +{max(vram or [0]) / 2**20:.0f} MiB | memoria video al massimo {100 * sum(mtop) / max(len(mtop), 1):.0f}% dei campioni",
          file=sys.stderr)
    return proc.returncode


if __name__ == "__main__":
    sys.exit(main())
