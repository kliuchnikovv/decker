#!/usr/bin/env python3
"""Mosh latency benchmark over Decker's USB-serial console.

Connects to Decker, launches SSH, connects to the selected saved host,
sends a series of keystrokes + Enter probes, and summarizes Mosh RTT,
frame latency, duplicates, and rebases.
"""
import argparse
import re
import statistics
import sys
import time
import serial

STAT_RE = re.compile(
    r"\[mosh\]\s+frames=(\d+)\s+connected=(\d+).*?dup=(\d+)\s+rebase=(\d+)\s+state=(\d+)"
)
LAT_RE = re.compile(
    r"\[mosh\]\s+pending=(\d+)\s+outbytes=(\d+)\s+acked=(\d+)\s+rtt=(\d+)ms\s+rx_age=(\d+)ms\s+lat=(\d+)ms"
)


def percentile(sorted_vals, pct):
    if not sorted_vals:
        return 0.0
    k = (len(sorted_vals) - 1) * (pct / 100.0)
    f = int(k)
    c = min(f + 1, len(sorted_vals) - 1)
    if f == c:
        return float(sorted_vals[f])
    return sorted_vals[f] + (sorted_vals[c] - sorted_vals[f]) * (k - f)


def send_text(ser, text, delay_s):
    for ch in text:
        ser.write(f"app key {ord(ch):02x}\n".encode())
        time.sleep(delay_s)


def main():
    ap = argparse.ArgumentParser(description="Decker Mosh latency benchmark")
    ap.add_argument("--port", default="/dev/cu.usbmodem2101", help="Serial port")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--host-index", type=int, default=0, help="Saved SSH entry index")
    ap.add_argument("--rounds", type=int, default=5, help="Number of command rounds")
    ap.add_argument("--key-delay", type=float, default=0.04, help="Delay between keys (s)")
    args = ap.parse_args()

    ser = serial.Serial(args.port, args.baud, timeout=0.1)
    time.sleep(0.2)
    # Reboot first so no stale background mosh task or SH_FORM state exists.
    print(f"[bench] Rebooting {args.port} for clean state...")
    ser.write(b"\nreboot\n")
    t_boot = time.time()
    while time.time() - t_boot < 10:
        if b"[boot]" in ser.read(4096):
            break
        time.sleep(0.05)
    # Wait for eppp LINK_UP (or up to 4s)
    t_link = time.time()
    while time.time() - t_link < 4.5:
        if b"LINK_UP" in ser.read(4096):
            break
        time.sleep(0.05)
    time.sleep(0.3)
    ser.read(16384)

    print(f"[bench] Launching SSH on {args.port} (host #{args.host_index})...")
    ser.write(b"app SSH\n")
    time.sleep(0.35)
    for _ in range(args.host_index):
        ser.write(b"app key b6\n")  # K_DOWN
        time.sleep(0.15)
    ser.write(b"app key 0d\n")  # Enter

    t0 = time.time()
    buf = ""
    session_up = False
    connected = False
    while time.time() - t0 < 25:
        chunk = ser.read(4096).decode(errors="replace")
        if chunk:
            buf += chunk
            if "[mosh] session up, polling" in buf:
                session_up = True
            if session_up and "connected=1" in buf:
                connected = True
                break
            if "bootstrap failed" in buf or "xTaskCreate failed" in buf or "resolve FAIL" in buf or "auth FAIL" in buf:
                print(buf)
                ser.close()
                return 1
        time.sleep(0.05)

    if not connected:
        print("[bench] Timed out waiting for mosh session")
        ser.close()
        return 1

    print(f"[bench] Connected in {time.time() - t0:.2f}s. Running {args.rounds} rounds...")

    rtts = []
    lats = []
    frames_start = dup_start = rebase_start = None
    frames_end = dup_end = rebase_end = 0

    for i in range(args.rounds):
        marker = f"B{i}"
        cmd = f"echo {marker}\r"
        t_cmd = time.time()
        send_text(ser, cmd, args.key_delay)

        round_buf = ""
        got_sample = False
        deadline = time.time() + 2.0
        while time.time() < deadline:
            chunk = ser.read(4096).decode(errors="replace")
            if chunk:
                round_buf += chunk
                for m in STAT_RE.finditer(chunk):
                    fr, _, du, rb, _ = map(int, m.groups())
                    if frames_start is None:
                        frames_start, dup_start, rebase_start = fr, du, rb
                    frames_end, dup_end, rebase_end = fr, du, rb
                for m in LAT_RE.finditer(chunk):
                    pend, _, _, rtt, _, lat = map(int, m.groups())
                    if rtt > 0:
                        rtts.append(rtt)
                    if lat > 0:
                        lats.append(lat)
                    if pend == 0:
                        got_sample = True
                if got_sample:
                    break
            time.sleep(0.03)
        print(f"  round {i+1}/{args.rounds}: elapsed={time.time()-t_cmd:.2f}s")

    # Exit SSH cleanly (double-tap Esc)
    ser.write(b"app key 1b\n")
    time.sleep(0.1)
    ser.write(b"app key 1b\n")
    time.sleep(0.2)
    ser.close()

    rtts_s = sorted(rtts)
    lats_s = sorted(lats)
    print("\n=== MOSH LATENCY BENCHMARK ===")
    if rtts_s:
        print(
            f"RTT (ms) : min={rtts_s[0]}  avg={statistics.mean(rtts_s):.1f}  "
            f"p50={percentile(rtts_s, 50):.1f}  p95={percentile(rtts_s, 95):.1f}  max={rtts_s[-1]}"
        )
    else:
        print("RTT (ms) : no samples")
    if lats_s:
        print(
            f"LAT (ms) : min={lats_s[0]}  avg={statistics.mean(lats_s):.1f}  "
            f"p50={percentile(lats_s, 50):.1f}  p95={percentile(lats_s, 95):.1f}  max={lats_s[-1]}"
        )
    else:
        print("LAT (ms) : no samples")
    if frames_start is not None:
        print(
            f"Frames   : +{frames_end - frames_start}  "
            f"dup=+{dup_end - dup_start}  rebase=+{rebase_end - rebase_start}"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
