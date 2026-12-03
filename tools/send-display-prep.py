"""Send the display-preparation command using ESP-IDF's pyserial stack."""

import argparse
import sys
import time

import serial


COMMAND = b"MORSE_SCOUT_PREPARE_FLASH\n"
ACK = b"MORSE_SCOUT_PREPARE_FLASH_OK"
ERROR = b"MORSE_SCOUT_PREPARE_FLASH_ERROR"
COMPLETION_LOG = b"Web flasher display shutdown complete"
FAILURE_LOG = b"Web flasher display shutdown failed"
SLEEP_IN_LOG = b"EK79007 entered Sleep-In before video shutdown"
GUARD_READY = b"Web flasher guard ready:"
BACKGROUND_READY = b"Background bring-up complete. All tasks running."


def read_available(port: serial.Serial, output: bytearray) -> None:
    waiting = port.in_waiting
    if waiting:
        output.extend(port.read(waiting))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", required=True)
    parser.add_argument("--settle-ms", type=int, required=True)
    parser.add_argument("--ack-timeout-ms", type=int, required=True)
    parser.add_argument("--retry-ms", type=int, required=True)
    args = parser.parse_args()

    output = bytearray()
    guard_reported = False
    port = serial.serial_for_url(args.port, do_not_open=True)
    port.baudrate = 115200
    port.bytesize = serial.EIGHTBITS
    port.parity = serial.PARITY_NONE
    port.stopbits = serial.STOPBITS_ONE
    port.timeout = 0
    port.write_timeout = 1
    port.dtr = False
    port.rts = False

    try:
        port.open()
        ready_deadline = time.monotonic() + args.settle_ms / 1000
        while time.monotonic() < ready_deadline:
            read_available(port, output)
            if not guard_reported and GUARD_READY in output:
                guard_reported = True
                print(
                    "Web flasher guard started; waiting for UART initialization "
                    "to settle.",
                    flush=True,
                )
            if BACKGROUND_READY in output:
                print("Device background bring-up is complete.", flush=True)
                break
            time.sleep(0.025)

        deadline = time.monotonic() + args.ack_timeout_ms / 1000
        next_command_at = 0.0
        sleep_in_seen_at = None
        while time.monotonic() < deadline:
            now = time.monotonic()
            if now >= next_command_at:
                port.write(COMMAND)
                port.flush()
                next_command_at = now + args.retry_ms / 1000
            read_available(port, output)
            if ACK in output:
                print(f"Display preparation acknowledged by {args.port}.", flush=True)
                return 0
            if COMPLETION_LOG in output:
                print(
                    f"Display preparation acknowledged by {args.port} "
                    "(completion log).",
                    flush=True,
                )
                return 0
            if ERROR in output or FAILURE_LOG in output:
                print("Device reported that display preparation failed.", file=sys.stderr)
                return 2
            if sleep_in_seen_at is None and SLEEP_IN_LOG in output:
                sleep_in_seen_at = time.monotonic()
            # Build 0560 writes its raw ACK through stdout, which is not visible
            # on every UART console configuration. Sleep-In is followed only by
            # synchronous LEDC/GPIO hold calls; all failures are logged. Allow
            # those calls a bounded interval, then accept the observed sequence.
            if sleep_in_seen_at is not None and now - sleep_in_seen_at >= 0.5:
                print(
                    f"Display preparation acknowledged by {args.port} "
                    "(Sleep-In compatibility log).",
                    flush=True,
                )
                return 0
            time.sleep(0.025)
    finally:
        port.close()

    print("Device output captured while waiting:", file=sys.stderr)
    print(output[-1200:].decode("utf-8", errors="replace"), file=sys.stderr)
    print(
        f"No display-preparation acknowledgement received from {args.port} "
        f"within {args.ack_timeout_ms} ms.",
        file=sys.stderr,
    )
    return 3


if __name__ == "__main__":
    raise SystemExit(main())
