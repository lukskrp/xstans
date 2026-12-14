#!/usr/bin/env python3
"""xstans-starah-bridge — AF_UNIX JSON-lines XSTANS_CAP_ASK delegate daemon.

Bridges xstans display capability ASK prompts to TulsiOS Starah (org.starah.Broker1
on system D-Bus) for Starah-sandboxed agents, or applies standalone desktop policy.
Zero third-party Python dependencies.
"""
import argparse
import json
import os
import pwd
import signal
import socket
import subprocess
import sys
import threading


def starah_agent_for_request(uid: int, cgroup: str) -> str | None:
    if "/starah-" in cgroup:
        part = cgroup.split("/starah-", 1)[1]
        agent = part.split(".", 1)[0].split("/", 1)[0]
        if agent:
            return agent
    try:
        name = pwd.getpwuid(uid).pw_name
        if name.startswith("starah-"):
            return name[len("starah-") :]
    except KeyError:
        pass
    return None


def query_starah_agent_level(agent: str) -> int | None:
    """Query org.starah.Broker1.AgentLevel via busctl (fail-closed -> None)."""
    try:
        out = subprocess.check_output(
            [
                "busctl",
                "--system",
                "--json=short",
                "call",
                "org.starah.Broker1",
                "/org/starah/Broker1",
                "org.starah.Broker1",
                "ListAgents",
            ],
            stderr=subprocess.DEVNULL,
            timeout=2.0,
            text=True,
        )
        data = json.loads(out)
        # Parse returned agent table for matching agent name & level
        for item in data.get("data", [[]])[0]:
            if isinstance(item, list) and len(item) >= 2 and item[0] == agent:
                return int(item[1])
    except Exception:
        pass
    return None


def decide(req: dict, mode: str, allow_caps: set[str]) -> dict:
    req_id = int(req.get("request_id", 0))
    uid = int(req.get("uid", 65534))
    cgroup = str(req.get("cgroup", ""))
    cap = str(req.get("capability", ""))

    if mode == "deny":
        return {"request_id": req_id, "verdict": "deny"}

    if mode == "allow":
        if not allow_caps or cap in allow_caps:
            return {"request_id": req_id, "verdict": "allow", "scope": "session", "ttl_ms": 0}
        return {"request_id": req_id, "verdict": "deny"}

    # mode == "starah": map Starah privilege levels for Starah agents; fail closed otherwise
    agent = starah_agent_for_request(uid, cgroup)
    if agent is not None:
        level = query_starah_agent_level(agent)
        if level is None:
            return {"request_id": req_id, "verdict": "deny"}
        # Level 0 (Observe) / 1 (Propose): deny automatic display grants without human prompt
        # Level 2-3 (Routine/Administer): allow read-only display.introspect
        # Level 4 (Delegate): allow non-hotkey/inject or explicit allow_caps
        if level >= 4:
            return {"request_id": req_id, "verdict": "allow", "scope": "session", "ttl_ms": 0}
        if level >= 2 and cap == "display.introspect":
            return {"request_id": req_id, "verdict": "allow", "scope": "once", "ttl_ms": 10000}
        return {"request_id": req_id, "verdict": "deny"}

    if cap in allow_caps:
        return {"request_id": req_id, "verdict": "allow", "scope": "session", "ttl_ms": 0}
    return {"request_id": req_id, "verdict": "deny"}


def handle_client(conn: socket.socket, mode: str, allow_caps: set[str]) -> None:
    try:
        conn.settimeout(3.0)
        buf = b""
        while b"\n" not in buf and len(buf) < 4096:
            chunk = conn.recv(1024)
            if not chunk:
                break
            buf += chunk
        line = buf.split(b"\n", 1)[0].decode("utf-8", errors="replace").strip()
        if not line:
            return
        req = json.loads(line)
        reply = decide(req, mode, allow_caps)
        conn.sendall((json.dumps(reply) + "\n").encode("utf-8"))
    except Exception:
        try:
            conn.sendall(b'{"verdict":"deny"}\n')
        except Exception:
            pass
    finally:
        conn.close()


def main() -> int:
    ap = argparse.ArgumentParser(description="xstans XSTANS_CAP_ASK Starah/desktop delegate bridge")
    ap.add_argument("--socket", default="/run/xstans/delegate.sock", help="AF_UNIX listen socket path")
    ap.add_argument("--mode", choices=["starah", "deny", "allow"], default="starah")
    ap.add_argument("--allow-caps", default="", help="Comma-separated capabilities to auto-allow for non-Starah users")
    ap.add_argument("--socket-mode", default="0666", help="Octal chmod mode for listen socket")
    args = ap.parse_args()

    allow_caps = {c.strip() for c in args.allow_caps.split(",") if c.strip()}
    sock_dir = os.path.dirname(args.socket)
    if sock_dir:
        os.makedirs(sock_dir, exist_ok=True)
    if os.path.exists(args.socket):
        os.unlink(args.socket)

    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(args.socket)
    os.chmod(args.socket, int(args.socket_mode, 8))
    srv.listen(32)

    stop = False

    def on_sig(_sig, _frame):
        nonlocal stop
        stop = True
        srv.close()

    signal.signal(signal.SIGTERM, on_sig)
    signal.signal(signal.SIGINT, on_sig)

    while not stop:
        try:
            conn, _ = srv.accept()
        except OSError:
            break
        t = threading.Thread(target=handle_client, args=(conn, args.mode, allow_caps), daemon=True)
        t.start()

    try:
        if os.path.exists(args.socket):
            os.unlink(args.socket)
    except OSError:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
