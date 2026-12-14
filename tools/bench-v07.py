#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
xstans v0.7.0 — `-compositor external` vs. `-compositor native` benchmark harness.

Runs apples-to-apples measurements against a built `xstans` prefix (e.g. Nix store
output or Meson install prefix) inside an isolated Linux mount namespace:
  1. Static ELF size, dynamic exports (`nm -D`), loadable DDX `.so` count.
  2. Cold headless startup latency (10 runs via -displayfd): external vs. native.
  3. Idle & 50-window VmRSS memory footprint (/proc/<pid>/status): external vs. native.
  4. Local Unix-socket X11 IPC RTT (1,000x GetInputFocus, p50/p95/p99): external vs. native.
  5. Live XSTANS-SURFACE v2.0 30-frame Commit(REQUEST_FEEDBACK) ->
     XstansSurfacePresentationFeedbackEvent delivery latency & cadence in native mode.
  6. ADR-005 mutual-exclusion check (CompositeRedirectSubwindows(Manual) allowed in
     external mode vs. rejected with BadAccess in native mode).
"""

from __future__ import annotations

import argparse
import json
import os
import select
import socket
import statistics
import struct
import subprocess
import tempfile
import time
from pathlib import Path
from typing import Any


def percentile(values: list[float], pct: float) -> float:
    if not values:
        return 0.0
    s = sorted(values)
    idx = min(len(s) - 1, max(0, int(round((pct / 100.0) * (len(s) - 1)))))
    return s[idx]


def read_all(sock: socket.socket, n: int) -> bytes:
    buf = bytearray()
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise EOFError("unexpected EOF on X11 socket")
        buf.extend(chunk)
    return bytes(buf)


def x11_connect(display_num: int) -> tuple[socket.socket, int, int]:
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(f"/tmp/.X11-unix/X{display_num}")
    s.sendall(struct.pack("<BBHHHHH", ord("l"), 0, 11, 0, 0, 0, 0))
    hdr = read_all(s, 8)
    assert hdr[0] == 1, f"X11 handshake failed: {hdr!r}"
    extra_words = struct.unpack("<H", hdr[6:8])[0]
    body = read_all(s, extra_words * 4)
    rid_base = struct.unpack("<I", body[4:8])[0]
    vendor_len = struct.unpack("<H", body[16:18])[0]
    num_formats = body[21]
    vendor_pad = (vendor_len + 3) & ~3
    screen_off = 32 + vendor_pad + num_formats * 8
    root = struct.unpack("<I", body[screen_off : screen_off + 4])[0]
    return s, root, rid_base


def query_ext(sock: socket.socket, name: str) -> tuple[bool, int, int]:
    nb = name.encode("ascii")
    pad = (4 - (len(nb) % 4)) % 4
    words = 2 + (len(nb) + pad) // 4
    req = struct.pack("<BBHHH", 98, 0, words, len(nb), 0) + nb + (b"\x00" * pad)
    sock.sendall(req)
    rep = read_all(sock, 32)
    assert rep[0] == 1, f"QueryExtension failed: {rep!r}"
    return bool(rep[8]), rep[9], rep[10]


def get_vmrss_kib(pid: int) -> int:
    for line in Path(f"/proc/{pid}/status").read_text().splitlines():
        if line.startswith("VmRSS:"):
            return int(line.split()[1])
    return 0


def start_headless(bin_path: str, mode: str, policy_path: str) -> tuple[subprocess.Popen, int, float]:
    rfd, wfd = os.pipe()
    os.set_inheritable(wfd, True)
    t0 = time.perf_counter()
    proc = subprocess.Popen(
        [
            bin_path,
            "-displayfd",
            str(wfd),
            "-compositor",
            mode,
            "-cap-mode",
            "enforce",
            "-cap-policy",
            policy_path,
            "-nolisten",
            "tcp",
            "-noreset",
        ],
        pass_fds=(wfd,),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    os.close(wfd)
    data = b""
    while not data.endswith(b"\n"):
        chunk = os.read(rfd, 64)
        if not chunk:
            break
        data += chunk
    os.close(rfd)
    t1 = time.perf_counter()
    assert data.strip(), f"xstans-headless ({mode}) failed to report displayfd"
    return proc, int(data.strip()), (t1 - t0) * 1000.0


def stop_proc(proc: subprocess.Popen) -> None:
    proc.terminate()
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()


def measure_mode(bin_path: str, mode: str, policy_path: str) -> dict[str, Any]:
    startups_ms: list[float] = []
    for _ in range(10):
        p, _, dt = start_headless(bin_path, mode, policy_path)
        startups_ms.append(dt)
        stop_proc(p)

    p, dnum, _ = start_headless(bin_path, mode, policy_path)
    try:
        s, root, rid = x11_connect(dnum)
        time.sleep(0.05)
        rss_idle_kib = get_vmrss_kib(p.pid)

        # 1,000x GetInputFocus IPC RTT
        get_focus = struct.pack("<BBH", 43, 0, 1)
        for _ in range(50):
            s.sendall(get_focus)
            read_all(s, 32)
        rtts_us: list[float] = []
        for _ in range(1000):
            t0 = time.perf_counter()
            s.sendall(get_focus)
            read_all(s, 32)
            rtts_us.append((time.perf_counter() - t0) * 1e6)

        # ADR-005 CompositeRedirectSubwindows(root, Manual) check
        comp_present, comp_op, _ = query_ext(s, "Composite")
        assert comp_present
        # CompositeQueryVersion (0,4)
        s.sendall(struct.pack("<BBHII", comp_op, 0, 3, 0, 4))
        read_all(s, 32)
        # CompositeRedirectSubwindows(root, update=1 Manual)
        s.sendall(struct.pack("<BBHIBBBB", comp_op, 2, 3, root, 1, 0, 0, 0))
        s.sendall(get_focus)
        pkt = read_all(s, 32)
        if pkt[0] == 0:
            # Error packet followed by GetInputFocus reply
            redirect_error = pkt[1]
            read_all(s, 32)
        else:
            redirect_error = 0
            # Unredirect cleanly
            s.sendall(struct.pack("<BBHIBBBB", comp_op, 4, 3, root, 1, 0, 0, 0))
            s.sendall(get_focus)
            read_all(s, 32)

        # 50-window VmRSS test
        for i in range(50):
            wid = rid + 10 + i
            s.sendall(
                struct.pack(
                    "<BBHIIhhHHHHII",
                    1, 0, 8, wid, root, 10 + i * 4, 10 + i * 4, 200, 150, 0, 1, 0, 0,
                )
            )
            s.sendall(struct.pack("<BBHI", 8, 0, 2, wid))
        s.sendall(get_focus)
        read_all(s, 32)
        time.sleep(0.05)
        rss_50win_kib = get_vmrss_kib(p.pid)

        # Native mode: 30-frame live XSTANS-SURFACE v2.0 PresentationFeedback cadence
        feedback_stats: dict[str, Any] = {}
        if mode == "native":
            surf_ok, surf_op, surf_ev = query_ext(s, "XSTANS-SURFACE")
            assert surf_ok
            s.sendall(struct.pack("<BBHHH", surf_op, 0, 2, 2, 0))
            read_all(s, 32)
            win = rid + 10
            # SetPresentation(feedback_enable=1)
            s.sendall(struct.pack("<BBHIBBBB", surf_op, 3, 3, win, 0, 0, 0, 1))
            fb_type = surf_ev + 0
            fb_rtts_ms: list[float] = []
            timestamps_ns: list[int] = []
            for frame in range(30):
                t0 = time.perf_counter()
                s.sendall(struct.pack("<BBHIIIQ", surf_op, 5, 6, win, 0x3, 0, frame + 1))
                while True:
                    rlist, _, _ = select.select([s], [], [], 2.0)
                    assert rlist, f"timeout waiting for feedback frame {frame}"
                    epkt = read_all(s, 32)
                    if (epkt[0] & 0x7F) == fb_type:
                        _, _, _, _, p_ns, ref_ns, seq_lo, flags, out_id = struct.unpack(
                            "<BBHIQIIII", epkt
                        )
                        fb_rtts_ms.append((time.perf_counter() - t0) * 1000.0)
                        timestamps_ns.append(p_ns)
                        break
            intervals_ms = [
                (timestamps_ns[i] - timestamps_ns[i - 1]) / 1e6
                for i in range(1, len(timestamps_ns))
            ]
            feedback_stats = {
                "frames": len(timestamps_ns),
                "first_frame_ms": round(fb_rtts_ms[0], 2),
                "steady_interval_p50_ms": round(statistics.median(intervals_ms), 2),
                "steady_interval_p95_ms": round(percentile(intervals_ms, 95), 2),
                "refresh_ns": ref_ns,
                "flags": flags,
            }

        s.close()
    finally:
        stop_proc(p)

    return {
        "mode": mode,
        "startup_ms_median": round(statistics.median(startups_ms), 2),
        "startup_ms_min": round(min(startups_ms), 2),
        "startup_ms_max": round(max(startups_ms), 2),
        "rss_idle_kib": rss_idle_kib,
        "rss_50win_kib": rss_50win_kib,
        "ipc_rtt_p50_us": round(statistics.median(rtts_us), 2),
        "ipc_rtt_p95_us": round(percentile(rtts_us, 95), 2),
        "ipc_rtt_p99_us": round(percentile(rtts_us, 99), 2),
        "root_manual_redirect_error": redirect_error,
        "presentation_feedback": feedback_stats,
    }


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--prefix", required=True, help="Installed xstans prefix (e.g. Nix store path)")
    ap.add_argument("--json-out", default="", help="Optional JSON output path")
    args = ap.parse_args()

    prefix = Path(args.prefix)
    xstans_bin = prefix / "bin/xstans"
    headless_bin = prefix / "bin/xstans-headless"
    assert xstans_bin.exists() and headless_bin.exists(), f"Missing binaries under {prefix}"

    nm_out = subprocess.check_output(["nm", "-D", "--defined-only", str(xstans_bin)], text=True)
    exports = sum(1 for ln in nm_out.splitlines() if " T " in ln)
    so_count = len(list(prefix.rglob("*.so*")))

    with tempfile.NamedTemporaryFile("w", suffix=".conf", delete=False) as tf:
        tf.write("[[rule]]\nexe_basename = *\ncapability = *\nverdict = allow\n")
        policy_path = tf.name

    try:
        ext_res = measure_mode(str(headless_bin), "external", policy_path)
        nat_res = measure_mode(str(headless_bin), "native", policy_path)
    finally:
        os.unlink(policy_path)

    result = {
        "prefix": str(prefix),
        "xstans_elf_bytes": xstans_bin.stat().st_size,
        "headless_elf_bytes": headless_bin.stat().st_size,
        "dynamic_t_exports": exports,
        "loadable_so_modules": so_count,
        "external": ext_res,
        "native": nat_res,
    }

    txt = json.dumps(result, indent=2)
    print(txt)
    if args.json_out:
        Path(args.json_out).write_text(txt + "\n")


if __name__ == "__main__":
    main()
