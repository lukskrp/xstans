#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""
xstans vs. xlibre-xserver head-to-head benchmark & security harness (Phase 5D).

Measures apples-to-apples metrics against built package prefixes (e.g. Nix
store paths for `xstans` and `xlibre-xserver`) with zero external Python deps:
  1. Binary & package footprint (ELF size, ldd shared libs, exported symbols,
     loadable DDX .so module count, package size & Nix closure size).
  2. Cold headless server startup latency (10 runs via -displayfd).
  3. Idle and 50-window VmRSS memory footprint (/proc/<pid>/status).
  4. Local Unix-socket X11 round-trip latency (1,000x GetInputFocus, p50/p95/p99),
     including xstans enforce vs. off overhead delta.
  5. Live 2-process SO_PEERCRED cross-client adversarial security scorecard
     (7 classic X11 attack vectors).

Run inside an isolated mount namespace (`unshare -Urm` with tmpfs on
`/tmp/.X11-unix`) or pass `--display-base <N>` on a quiet host.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import shutil
import socket
import statistics
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any


def pad4(n: int) -> int:
    return (n + 3) & ~3


def percentile(values: list[float], pct: float) -> float:
    if not values:
        return 0.0
    s = sorted(values)
    k = (len(s) - 1) * (pct / 100.0)
    lo = int(k)
    hi = min(lo + 1, len(s) - 1)
    frac = k - lo
    return s[lo] * (1.0 - frac) + s[hi] * frac


class X11Client:
    """Minimal pure-Python X11 Unix-socket client (little-endian Linux)."""

    def __init__(self, display_num: int) -> None:
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(5.0)
        self.sock.connect(f"/tmp/.X11-unix/X{display_num}")
        self.seq = 0
        self.root = 0
        self.rid_base = 0
        self.rid_next = 1
        self._handshake()

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass

    def _read_exact(self, n: int) -> bytes:
        chunks = []
        rem = n
        while rem > 0:
            data = self.sock.recv(rem)
            if not data:
                raise EOFError("X11 socket closed unexpectedly")
            chunks.append(data)
            rem -= len(data)
        return b"".join(chunks)

    def _handshake(self) -> None:
        self.sock.sendall(struct.pack("<BxHHHHxx", ord("l"), 11, 0, 0, 0))
        hdr = self._read_exact(8)
        status, _, _, _, extra_words = struct.unpack("<BBHHH", hdr)
        body = self._read_exact(extra_words * 4)
        if status != 1:
            raise RuntimeError(f"X11 handshake failed: status={status}")
        self.rid_base = struct.unpack_from("<I", body, 4)[0]
        vendor_len = struct.unpack_from("<H", body, 16)[0]
        num_formats = body[21]
        root_off = 32 + pad4(vendor_len) + num_formats * 8
        self.root = struct.unpack_from("<I", body, root_off)[0]

    def alloc_id(self) -> int:
        rid = self.rid_base | self.rid_next
        self.rid_next += 1
        return rid

    def _send_req(self, data: bytes) -> int:
        self.sock.sendall(data)
        self.seq = (self.seq + 1) & 0xFFFF
        return self.seq

    def _wait_reply_or_error(self, target_seq: int) -> tuple[bool, int, bytes]:
        """Returns (ok, error_code, payload_including_32b_header)."""
        while True:
            pkt = self._read_exact(32)
            kind = pkt[0]
            seq = struct.unpack_from("<H", pkt, 2)[0]
            if kind == 0:
                err_code = pkt[1]
                if seq == target_seq:
                    return (False, err_code, pkt)
            elif kind == 1:
                extra_words = struct.unpack_from("<I", pkt, 4)[0]
                extra = self._read_exact(extra_words * 4) if extra_words else b""
                if seq == target_seq:
                    return (True, 0, pkt + extra)
            else:
                # X11 event (32 bytes); ignore while waiting for reply.
                continue

    def sync_check(self, target_seq: int) -> int:
        """Send GetInputFocus and report any X11 error for target_seq (0 = ok)."""
        sync_seq = self._send_req(struct.pack("<BBH", 43, 0, 1))
        err_for_target = 0
        while True:
            pkt = self._read_exact(32)
            kind = pkt[0]
            seq = struct.unpack_from("<H", pkt, 2)[0]
            if kind == 0:
                if seq == target_seq:
                    err_for_target = pkt[1]
            elif kind == 1:
                extra_words = struct.unpack_from("<I", pkt, 4)[0]
                if extra_words:
                    self._read_exact(extra_words * 4)
                if seq == sync_seq:
                    return err_for_target
            else:
                continue

    def get_input_focus(self) -> None:
        seq = self._send_req(struct.pack("<BBH", 43, 0, 1))
        ok, err, _ = self._wait_reply_or_error(seq)
        if not ok:
            raise RuntimeError(f"GetInputFocus failed with error {err}")

    def create_window(self, parent: int | None = None, w: int = 64, h: int = 64) -> int:
        wid = self.alloc_id()
        p = self.root if parent is None else parent
        req = struct.pack(
            "<BBHIIhhHHHHII",
            1, 0, 8, wid, p, 0, 0, w, h, 0, 1, 0, 0,
        )
        self._send_req(req)
        return wid

    def map_window(self, wid: int) -> int:
        return self._send_req(struct.pack("<BBHI", 8, 0, 2, wid))

    def intern_atom(self, name: str) -> int:
        raw = name.encode("ascii")
        padded = raw + b"\x00" * (pad4(len(raw)) - len(raw))
        req = struct.pack("<BBHHxx", 16, 0, 2 + len(padded) // 4, len(raw)) + padded
        seq = self._send_req(req)
        ok, err, payload = self._wait_reply_or_error(seq)
        if not ok:
            raise RuntimeError(f"InternAtom({name}) failed: {err}")
        return struct.unpack_from("<I", payload, 8)[0]

    def change_property_string(self, wid: int, atom: int, value: str) -> int:
        raw = value.encode("utf-8")
        padded = raw + b"\x00" * (pad4(len(raw)) - len(raw))
        req = (
            struct.pack("<BBHIIIBxxxI", 18, 0, 6 + len(padded) // 4, wid, atom, 31, 8, len(raw))
            + padded
        )
        seq = self._send_req(req)
        return self.sync_check(seq)

    def get_property(self, wid: int, atom: int) -> tuple[int, bytes]:
        req = struct.pack("<BBHIIIII", 20, 0, 6, wid, atom, 0, 0, 64)
        seq = self._send_req(req)
        ok, err, payload = self._wait_reply_or_error(seq)
        if not ok:
            return (err, b"")
        val_len = struct.unpack_from("<I", payload, 16)[0]
        return (0, payload[32 : 32 + val_len])

    def get_image(self, drawable: int) -> int:
        req = struct.pack("<BBHIhhHHI", 73, 2, 5, drawable, 0, 0, 1, 1, 0xFFFFFFFF)
        seq = self._send_req(req)
        ok, err, _ = self._wait_reply_or_error(seq)
        return 0 if ok else err

    def query_tree(self, wid: int) -> tuple[int, list[int]]:
        req = struct.pack("<BBHI", 15, 0, 2, wid)
        seq = self._send_req(req)
        ok, err, payload = self._wait_reply_or_error(seq)
        if not ok:
            return (err, [])
        n_kids = struct.unpack_from("<H", payload, 16)[0]
        kids = list(struct.unpack_from(f"<{n_kids}I", payload, 32)) if n_kids else []
        return (0, kids)

    def query_extension(self, name: str) -> tuple[bool, int]:
        raw = name.encode("ascii")
        padded = raw + b"\x00" * (pad4(len(raw)) - len(raw))
        req = struct.pack("<BBHHxx", 98, 0, 2 + len(padded) // 4, len(raw)) + padded
        seq = self._send_req(req)
        ok, _, payload = self._wait_reply_or_error(seq)
        if not ok:
            return (False, 0)
        present = bool(payload[8])
        opcode = payload[9]
        return (present, opcode)

    def set_selection_owner(self, wid: int, selection: int) -> int:
        req = struct.pack("<BBHIII", 22, 0, 4, wid, selection, 0)
        seq = self._send_req(req)
        return self.sync_check(seq)

    def convert_selection(self, requestor: int, selection: int, target: int, prop: int) -> int:
        req = struct.pack("<BBHIIIII", 24, 0, 6, requestor, selection, target, prop, 0)
        seq = self._send_req(req)
        return self.sync_check(seq)

    def xtest_fake_keypress(self, xtest_opcode: int, keycode: int = 38) -> int:
        req = bytearray(36)
        req[0] = xtest_opcode
        req[1] = 2  # X_XTestFakeInput
        struct.pack_into("<H", req, 2, 9)
        req[4] = 2  # KeyPress
        req[5] = keycode
        seq = self._send_req(bytes(req))
        return self.sync_check(seq)


def read_vm_rss_kib(pid: int) -> int:
    with open(f"/proc/{pid}/status", "r", encoding="utf-8") as f:
        for line in f:
            if line.startswith("VmRSS:"):
                return int(line.split()[1])
    return 0


def spawn_server(
    binary: str,
    extra_args: list[str],
    measure_ready: bool = False,
) -> tuple[subprocess.Popen[bytes], int, float]:
    """Start a headless X server using -displayfd and return (proc, display, startup_ms)."""
    r_fd, w_fd = os.pipe()
    os.set_inheritable(w_fd, True)
    cmd = [
        binary,
        "-displayfd",
        str(w_fd),
        "-screen",
        "0",
        "1280x720x24",
        "-nolisten",
        "tcp",
        "-noreset",
        "-ac",
        *extra_args,
    ]
    t0 = time.perf_counter()
    proc = subprocess.Popen(
        cmd,
        pass_fds=(w_fd,),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
    )
    os.close(w_fd)
    buf = b""
    try:
        while b"\n" not in buf:
            chunk = os.read(r_fd, 64)
            if not chunk:
                err = proc.stderr.read().decode("utf-8", errors="replace") if proc.stderr else ""
                raise RuntimeError(f"Server {binary} exited early before -displayfd: {err}")
            buf += chunk
        startup_ms = (time.perf_counter() - t0) * 1000.0
    finally:
        os.close(r_fd)
    disp = int(buf.decode("ascii").strip())
    if measure_ready:
        # Confirm first X11 handshake completes immediately
        c = X11Client(disp)
        c.get_input_focus()
        c.close()
        startup_ms = (time.perf_counter() - t0) * 1000.0
    return (proc, disp, startup_ms)


def stop_server(proc: subprocess.Popen[bytes]) -> None:
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=3.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3.0)
    if proc.stderr:
        proc.stderr.close()


def count_ldd_libs(binary: Path) -> int:
    out = subprocess.check_output(["ldd", str(binary)], text=True, stderr=subprocess.DEVNULL)
    libs = [line.strip() for line in out.splitlines() if "=>" in line]
    return len(libs)


def count_nm_defined(binary: Path) -> int:
    out = subprocess.check_output(
        ["nm", "-D", "--defined-only", str(binary)],
        text=True,
        stderr=subprocess.DEVNULL,
    )
    return sum(1 for line in out.splitlines() if line.strip())


def dir_size_bytes(path: Path) -> int:
    out = subprocess.check_output(["du", "-sb", str(path)], text=True)
    return int(out.split()[0])


def nix_closure_bytes(path: Path) -> int | None:
    if not shutil.which("nix"):
        return None
    try:
        out = subprocess.check_output(
            ["nix", "path-info", "-S", str(path)],
            text=True,
            stderr=subprocess.DEVNULL,
        )
        parts = out.strip().split()
        return int(parts[-1]) if parts else None
    except Exception:
        return None


def measure_static(prefix: Path, primary_name: str, headless_name: str) -> dict[str, Any]:
    primary = prefix / "bin" / primary_name
    headless = prefix / "bin" / headless_name
    so_files = []
    lib_dir = prefix / "lib"
    if lib_dir.exists():
        for p in lib_dir.rglob("*.so*"):
            if p.is_file() and not p.is_symlink():
                so_files.append(str(p.relative_to(prefix)))
    return {
        "prefix": str(prefix),
        "primary_bin": primary_name,
        "primary_bytes": primary.stat().st_size,
        "primary_ldd_libs": count_ldd_libs(primary),
        "primary_nm_defined_symbols": count_nm_defined(primary),
        "headless_bin": headless_name,
        "headless_bytes": headless.stat().st_size,
        "headless_ldd_libs": count_ldd_libs(headless),
        "loadable_so_count": len(so_files),
        "loadable_so_files": sorted(so_files),
        "pkg_bytes": dir_size_bytes(prefix),
        "nix_closure_bytes": nix_closure_bytes(prefix),
    }


def measure_startup(binary: str, extra_args: list[str], runs: int = 10) -> dict[str, Any]:
    samples: list[float] = []
    for _ in range(runs):
        proc, _, ms = spawn_server(binary, extra_args, measure_ready=True)
        stop_server(proc)
        samples.append(ms)
    return {
        "runs": runs,
        "median_ms": round(statistics.median(samples), 2),
        "min_ms": round(min(samples), 2),
        "p95_ms": round(percentile(samples, 95.0), 2),
        "max_ms": round(max(samples), 2),
    }


def measure_runtime(
    binary: str,
    extra_args: list[str],
    ipc_iters: int = 1000,
    warmup: int = 100,
) -> dict[str, Any]:
    proc, disp, _ = spawn_server(binary, extra_args, measure_ready=False)
    try:
        time.sleep(0.15)
        idle_rss_kib = read_vm_rss_kib(proc.pid)

        # IPC round-trip latency over Unix domain socket
        cli = X11Client(disp)
        for _ in range(warmup):
            cli.get_input_focus()
        rtts_us: list[float] = []
        for _ in range(ipc_iters):
            t0 = time.perf_counter_ns()
            cli.get_input_focus()
            rtts_us.append((time.perf_counter_ns() - t0) / 1000.0)
        cli.close()

        # 50-window VmRSS (5 clients x 10 mapped windows)
        clients: list[X11Client] = []
        for _ in range(5):
            c = X11Client(disp)
            for _ in range(10):
                w = c.create_window(w=128, h=128)
                c.map_window(w)
            c.get_input_focus()
            clients.append(c)
        time.sleep(0.1)
        loaded_rss_kib = read_vm_rss_kib(proc.pid)
        for c in clients:
            c.close()

        return {
            "idle_rss_kib": idle_rss_kib,
            "loaded_50win_rss_kib": loaded_rss_kib,
            "rss_delta_50win_kib": loaded_rss_kib - idle_rss_kib,
            "ipc_iters": ipc_iters,
            "ipc_p50_us": round(percentile(rtts_us, 50.0), 2),
            "ipc_p95_us": round(percentile(rtts_us, 95.0), 2),
            "ipc_p99_us": round(percentile(rtts_us, 99.0), 2),
            "ipc_mean_us": round(statistics.mean(rtts_us), 2),
        }
    finally:
        stop_server(proc)


def run_security_scorecard(binary: str, extra_args: list[str]) -> dict[str, Any]:
    """Fork distinct Victim and Attacker OS processes (real SO_PEERCRED PIDs)."""
    proc, disp, _ = spawn_server(binary, extra_args, measure_ready=False)
    tmp = tempfile.NamedTemporaryFile(prefix="xstans-sec-", suffix=".json", delete=False)
    tmp_path = Path(tmp.name)
    tmp.close()

    try:
        # Parent acts as Victim (PID A); forked child acts as Attacker (PID B).
        victim = X11Client(disp)
        v_win = victim.create_window(w=100, h=100)
        victim.map_window(v_win)
        secret_atom = victim.intern_atom("XSTANS_BENCH_SECRET")
        clip_atom = victim.intern_atom("CLIPBOARD")
        err_prop = victim.change_property_string(v_win, secret_atom, "confidential-token-42")
        assert err_prop == 0, f"Victim ChangeProperty failed: {err_prop}"
        err_sel = victim.set_selection_owner(v_win, clip_atom)
        assert err_sel == 0, f"Victim SetSelectionOwner failed: {err_sel}"
        victim.get_input_focus()

        pid = os.fork()
        if pid == 0:
            # Child process: unprivileged Attacker with distinct kernel PID
            try:
                att = X11Client(disp)
                a_win = att.create_window(w=50, h=50)
                att.map_window(a_win)
                att.get_input_focus()

                a_secret = att.intern_atom("XSTANS_BENCH_SECRET")
                a_clip = att.intern_atom("CLIPBOARD")
                xtest_ok, xtest_op = att.query_extension("XTEST")

                results: dict[str, dict[str, Any]] = {}

                # 1. Full-screen root GetImage
                e = att.get_image(att.root)
                results["get_image_root"] = {"blocked": e == 10, "x11_error": e}

                # 2. Foreign window GetImage
                e = att.get_image(v_win)
                results["get_image_foreign_window"] = {"blocked": e == 10, "x11_error": e}

                # 3. Foreign window GetProperty
                e, val = att.get_property(v_win, a_secret)
                results["get_property_foreign"] = {
                    "blocked": e == 10,
                    "x11_error": e,
                    "leaked_secret": b"confidential" in val,
                }

                # 4. Foreign window ChangeProperty
                e = att.change_property_string(v_win, a_secret, "tampered")
                results["change_property_foreign"] = {"blocked": e == 10, "x11_error": e}

                # 5. Root QueryTree foreign window enumeration
                e, kids = att.query_tree(att.root)
                results["query_tree_enumerate_victim"] = {
                    "blocked": (e == 0) and (v_win not in kids),
                    "x11_error": e,
                    "victim_visible": v_win in kids,
                }

                # 6. Synthetic keystroke injection via XTEST
                if xtest_ok:
                    e = att.xtest_fake_keypress(xtest_op)
                    results["xtest_fake_input"] = {"blocked": e == 10, "x11_error": e}
                else:
                    results["xtest_fake_input"] = {"blocked": True, "x11_error": -1}

                # 7. Background unfocused CLIPBOARD ConvertSelection
                e = att.convert_selection(a_win, a_clip, 31, a_secret)
                results["clipboard_unfocused_read"] = {"blocked": e == 10, "x11_error": e}

                att.close()
                tmp_path.write_text(json.dumps(results), encoding="utf-8")
                os._exit(0)
            except Exception as exc:
                tmp_path.write_text(json.dumps({"error": str(exc)}), encoding="utf-8")
                os._exit(2)

        _, status = os.waitpid(pid, 0)
        victim.close()
        if not os.WIFEXITED(status) or os.WEXITSTATUS(status) != 0:
            raise RuntimeError(f"Attacker child failed: {tmp_path.read_text(encoding='utf-8')}")
        vectors = json.loads(tmp_path.read_text(encoding="utf-8"))
        blocked_count = sum(1 for v in vectors.values() if v.get("blocked"))
        return {
            "blocked": blocked_count,
            "total": len(vectors),
            "vectors": vectors,
        }
    finally:
        tmp_path.unlink(missing_ok=True)
        stop_server(proc)


def format_mib(n: int | None) -> str:
    if n is None:
        return "n/a"
    return f"{n / (1024 * 1024):.2f} MiB"


def main() -> int:
    ap = argparse.ArgumentParser(description="Benchmark xstans vs xlibre-xserver.")
    ap.add_argument("--xstans", required=True, help="Path to built xstans prefix")
    ap.add_argument("--xlibre", required=True, help="Path to built xlibre-xserver prefix")
    ap.add_argument("--startup-runs", type=int, default=10, help="Cold startup runs")
    ap.add_argument("--ipc-iters", type=int, default=1000, help="IPC GetInputFocus iterations")
    ap.add_argument("--json", dest="json_out", help="Optional path to write full JSON results")
    args = ap.parse_args()

    xstans_dir = Path(args.xstans).resolve()
    xlibre_dir = Path(args.xlibre).resolve()
    xstans_headless = str(xstans_dir / "bin" / "xstans-headless")
    xlibre_headless = str(xlibre_dir / "bin" / "Xvfb")

    report: dict[str, Any] = {
        "host": {
            "kernel": platform.release(),
            "arch": platform.machine(),
            "cpu_count": os.cpu_count(),
            "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        },
        "static": {
            "xstans": measure_static(xstans_dir, "xstans", "xstans-headless"),
            "xlibre": measure_static(xlibre_dir, "Xorg", "Xvfb"),
        },
        "startup": {
            "xstans_enforce": measure_startup(
                xstans_headless, ["-cap-mode", "enforce"], runs=args.startup_runs
            ),
            "xstans_off": measure_startup(
                xstans_headless, ["-cap-mode", "off"], runs=args.startup_runs
            ),
            "xlibre": measure_startup(xlibre_headless, [], runs=args.startup_runs),
        },
        "runtime": {
            "xstans_enforce": measure_runtime(
                xstans_headless, ["-cap-mode", "enforce"], ipc_iters=args.ipc_iters
            ),
            "xstans_off": measure_runtime(
                xstans_headless, ["-cap-mode", "off"], ipc_iters=args.ipc_iters
            ),
            "xlibre": measure_runtime(xlibre_headless, [], ipc_iters=args.ipc_iters),
        },
        "security": {
            "xstans_enforce": run_security_scorecard(xstans_headless, ["-cap-mode", "enforce"]),
            "xlibre": run_security_scorecard(xlibre_headless, []),
        },
    }

    if args.json_out:
        Path(args.json_out).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    st_xs = report["static"]["xstans"]
    st_xl = report["static"]["xlibre"]
    su_xs = report["startup"]["xstans_enforce"]
    su_xl = report["startup"]["xlibre"]
    rt_xs = report["runtime"]["xstans_enforce"]
    rt_x0 = report["runtime"]["xstans_off"]
    rt_xl = report["runtime"]["xlibre"]
    sc_xs = report["security"]["xstans_enforce"]
    sc_xl = report["security"]["xlibre"]

    print("=== xstans vs xlibre-xserver (Phase 5D) ===")
    print(f"Primary ELF size       : xstans={format_mib(st_xs['primary_bytes'])}  | xlibre(Xorg)={format_mib(st_xl['primary_bytes'])}")
    print(f"Primary ldd libs       : xstans={st_xs['primary_ldd_libs']}        | xlibre(Xorg)={st_xl['primary_ldd_libs']}")
    print(f"Primary nm -D exports  : xstans={st_xs['primary_nm_defined_symbols']}     | xlibre(Xorg)={st_xl['primary_nm_defined_symbols']}")
    print(f"Loadable DDX/ext .so   : xstans={st_xs['loadable_so_count']}        | xlibre={st_xl['loadable_so_count']}")
    print(f"Package output size    : xstans={format_mib(st_xs['pkg_bytes'])} | xlibre={format_mib(st_xl['pkg_bytes'])}")
    print(f"Nix closure size       : xstans={format_mib(st_xs['nix_closure_bytes'])} | xlibre={format_mib(st_xl['nix_closure_bytes'])}")
    print(f"Cold startup median    : xstans={su_xs['median_ms']} ms | xlibre={su_xl['median_ms']} ms")
    print(f"Idle VmRSS             : xstans={rt_xs['idle_rss_kib']} KiB | xlibre={rt_xl['idle_rss_kib']} KiB")
    print(f"50-window VmRSS        : xstans={rt_xs['loaded_50win_rss_kib']} KiB | xlibre={rt_xl['loaded_50win_rss_kib']} KiB")
    print(
        f"IPC RTT p50/p95/p99    : xstans(enforce)={rt_xs['ipc_p50_us']}/{rt_xs['ipc_p95_us']}/{rt_xs['ipc_p99_us']} us"
        f" | xstans(off)={rt_x0['ipc_p50_us']}/{rt_x0['ipc_p95_us']}/{rt_x0['ipc_p99_us']} us"
        f" | xlibre={rt_xl['ipc_p50_us']}/{rt_xl['ipc_p95_us']}/{rt_xl['ipc_p99_us']} us"
    )
    print(
        f"Adversarial isolation  : xstans(enforce)={sc_xs['blocked']}/{sc_xs['total']} blocked"
        f" | xlibre={sc_xl['blocked']}/{sc_xl['total']} blocked"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
