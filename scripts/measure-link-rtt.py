#!/usr/bin/env python3
"""Round-trip times of small messages between two Macs over the existing SSH (docs/madoverse/remote-surface.md
chapter 6): a measurement before building the remote surface, not part of the Window.

Run it on the MacBook Air (the remote renderer). It starts `ssh -tt HOST` with the remote end echoing every
line back (`cat` in a raw terminal, so the connection is interactive and sends small packets at once, as the
real link would), sends SIZE-byte lines at RATE per second for SECONDS, and prints the round-trip times'
percentiles, the largest, the gaps and the lost messages as JSON. Nothing listens on the LAN: it uses the
host's Remote Login. Standard library only; nothing is saved unless --output is given.

  python3 measure-link-rtt.py USER@ADDRESS [--seconds 180] [--rate 60] [--size 512] [--identity KEY] [--output FILE.json]

The round trip is the same whichever Mac runs it (the same Wi-Fi path), so it can also run on the host towards the Air.
"""
import argparse
import json
import statistics
import subprocess
import sys
import threading
import time


def percentile(values, q):
    if not values:
        return None
    s = sorted(values)
    k = max(0, min(len(s) - 1, round(q * (len(s) - 1))))
    return s[k]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("host", help="user@address of the host Mac (its Remote Login must be on)")
    ap.add_argument("--seconds", type=float, default=180)
    ap.add_argument("--rate", type=float, default=60, help="messages per second (the remote surface sends up to 60)")
    ap.add_argument("--size", type=int, default=512, help="bytes per message (a view sample is 300-600)")
    ap.add_argument("--output", help="also write the summary and every round-trip time to this JSON file")
    ap.add_argument("--identity", help="the SSH key to log in with (ssh -i)")
    a = ap.parse_args()
    if a.size < 24 or a.rate <= 0 or a.seconds <= 0:
        sys.exit("measure-link-rtt: --size must be at least 24, --rate and --seconds positive")

    # The remote end: a raw terminal without echo, so `cat` returns exactly what it gets.
    ssh = ["ssh", "-tt", "-o", "ServerAliveInterval=15"] + (["-i", a.identity] if a.identity else [])
    proc = subprocess.Popen(ssh + [a.host, "stty raw -echo; exec cat"],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
    sent = {}
    rtts = []
    lock = threading.Lock()
    done = threading.Event()

    def reader():
        buf = b""
        while not done.is_set():
            chunk = proc.stdout.read1(65536) if hasattr(proc.stdout, "read1") else proc.stdout.read(1)
            if not chunk:
                break
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.strip(b"\r")
                if not line.startswith(b"MDV "):
                    continue  # the login banner or the terminal's own bytes
                try:
                    seq = int(line.split(b" ")[1])
                except (IndexError, ValueError):
                    continue
                now = time.perf_counter()
                with lock:
                    t0 = sent.pop(seq, None)
                if t0 is not None:
                    rtts.append((now - t0) * 1000.0)

    threading.Thread(target=reader, daemon=True).start()
    # Wait for the session (a password prompt goes to this terminal), then warm up for a second.
    print("measure-link-rtt: connecting (type the host's password if asked)...", file=sys.stderr)
    proc.stdin.write(b"MDV -1 warmup\n")
    time.sleep(3)
    with lock:
        sent.clear()
    rtts.clear()

    period = 1.0 / a.rate
    total = int(a.seconds * a.rate)
    pad = b"x" * (a.size - 24)
    start = time.perf_counter()
    print(f"measure-link-rtt: sending {total} messages of {a.size} bytes at {a.rate:g}/s for {a.seconds:g} s", file=sys.stderr)
    for seq in range(total):
        target = start + seq * period
        delay = target - time.perf_counter()
        if delay > 0:
            time.sleep(delay)
        line = b"MDV %d " % seq
        line += pad[: max(0, a.size - len(line) - 1)] + b"\n"
        with lock:
            sent[seq] = time.perf_counter()
        try:
            proc.stdin.write(line)
        except BrokenPipeError:
            break
    time.sleep(2)  # the last answers
    done.set()
    proc.terminate()
    with lock:
        lost = len(sent)
    values = list(rtts)
    summary = {
        "host": a.host.split("@")[-1], "messages": total, "answered": len(values), "lost": lost,
        "size_bytes": a.size, "rate_per_s": a.rate, "seconds": a.seconds,
        "rtt_ms": {
            "min": round(min(values), 2) if values else None,
            "p50": round(percentile(values, 0.50), 2) if values else None,
            "p90": round(percentile(values, 0.90), 2) if values else None,
            "p95": round(percentile(values, 0.95), 2) if values else None,
            "p99": round(percentile(values, 0.99), 2) if values else None,
            "max": round(max(values), 2) if values else None,
            "mean": round(statistics.mean(values), 2) if values else None,
        },
        "over_ms": {str(t): sum(1 for v in values if v > t) for t in (10, 20, 30, 50, 100)},
        "note": "round trip over SSH to the host's echo; one way is about half. A remote view sample needs one way within the budget D.",
    }
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    if a.output:
        with open(a.output, "w") as f:
            json.dump(dict(summary, rtts_ms=[round(v, 3) for v in values]), f)


if __name__ == "__main__":
    main()
