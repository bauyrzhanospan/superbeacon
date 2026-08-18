#!/usr/bin/env python3
"""Send newline-delimited status tokens to SuperBeacon and print responses."""

import argparse
import time

import serial


DEFAULT_MESSAGES = ["400", "800", "1200", "5800", "900"]


def parse_args():
    parser = argparse.ArgumentParser(description="SuperBeacon UART/USB tester")
    parser.add_argument("port", help="COM port, for example COM6")
    parser.add_argument(
        "--interval",
        type=float,
        default=30.0,
        help="Seconds between transmitted status lines (default: 30)",
    )
    parser.add_argument(
        "--messages",
        default=",".join(DEFAULT_MESSAGES),
        help="Comma-separated status tokens to send in a loop (examples: 400, 400+1200, 800+5800)",
    )
    return parser.parse_args()


def main():
    args = parse_args()
    messages = [item.strip() for item in args.messages.split(",") if item.strip()]
    if not messages:
        raise SystemExit("No messages provided")

    ser = None
    try:
        baud = 4800
        ser = serial.Serial(args.port, baud, timeout=0.2)
        print(f"Connected to {args.port} at {baud} baud")
        time.sleep(1)

        print("\n--- Initial output ---")
        for _ in range(20):
            try:
                line = ser.readline().decode("utf-8").strip()
            except UnicodeDecodeError:
                print("[WARN] Ignored non-UTF8 serial data")
                continue

            if line:
                print(line)
            else:
                time.sleep(0.05)

        print("\n--- Sending statuses (press Ctrl+C to exit) ---")
        print(f"Interval: {args.interval} s")
        print(f"Messages: {messages}")
        print("(Listening for incoming PEER beacons and debug logs...)\n")

        status_idx = 0
        next_send_at = time.monotonic()

        while True:
            now = time.monotonic()
            if now >= next_send_at:
                status = messages[status_idx % len(messages)]
                ser.write((status + "\n").encode("utf-8"))
                print(f"[SENT] {status}")
                status_idx += 1
                next_send_at = now + args.interval

            try:
                line = ser.readline().decode("utf-8").strip()
            except UnicodeDecodeError:
                print("[WARN] Ignored non-UTF8 serial data")
                line = ""

            if line:
                print(f"[RECV] {line}")

            time.sleep(0.1)

    except serial.SerialException as exc:
        print(f"Error: {exc}")
        print(f"Could not open port {args.port}")
        raise SystemExit(1) from exc
    except KeyboardInterrupt:
        print("\nDone")
    finally:
        if ser is not None and ser.is_open:
            ser.close()


if __name__ == "__main__":
    main()
