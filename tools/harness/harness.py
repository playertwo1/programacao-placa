#!/usr/bin/env python3
"""Serial test harness for ESP32-S3 AMOLED 2.16 UI automation and screen capture."""

import argparse
import base64
import pathlib
import struct
import sys
import time
import zlib

import serial

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
PROTOCOL_PREFIXES = ("OK ", "ERR ", "FAIL ", "!SNAP ", "!ENDSNAP", "!TIMING ", "!TASK ", "!MEM ", "!ALARM ")


def open_serial(port: str, timeout: float) -> serial.Serial:
    """Open serial port with DTR/RTS configured to prevent ESP32-S3 USB-Serial-JTAG reset."""
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = timeout
    ser.dtr = True
    ser.rts = False
    ser.open()
    if hasattr(ser, "set_buffer_size"):
        ser.set_buffer_size(rx_size=65536, tx_size=4096)
    return ser


def send_command(ser: serial.Serial, cmd: str) -> None:
    """Flush stale input, send a newline-terminated UTF-8 command, and flush output."""
    ser.reset_input_buffer()
    ser.write((cmd + "\n").encode("utf-8"))
    ser.flush()


def read_protocol_line(ser: serial.Serial, deadline: float) -> str:
    """Read lines until a protocol response arrives, ignoring normal ESP-IDF log lines."""
    while time.monotonic() < deadline:
        raw = ser.readline()
        if not raw:
            raise RuntimeError("Timeout waiting for serial response")
        line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
        if not line.startswith(PROTOCOL_PREFIXES):
            continue
        if line.startswith("ERR "):
            raise RuntimeError(line)
        return line
    raise RuntimeError("Deadline exceeded waiting for serial response")


def expect_ok(ser: serial.Serial, prefix: str, timeout: float) -> str:
    """Wait for an OK line matching prefix and return it."""
    deadline = time.monotonic() + timeout
    while True:
        line = read_protocol_line(ser, deadline)
        if line.startswith(prefix):
            return line


def encode_rle16(raw: bytes) -> bytes:
    """Compress 16-bit pixels using RLE16 (0x80|cnt-1 + px for runs, cnt-1 + pixels for literals)."""
    if len(raw) % 2 != 0:
        raise ValueError("RGB565 buffer length must be even")
    n_pixels = len(raw) // 2
    out = bytearray()
    i = 0
    while i < n_pixels:
        px = raw[2 * i : 2 * i + 2]
        run = 1
        while i + run < n_pixels and run < 128 and raw[2 * (i + run) : 2 * (i + run) + 2] == px:
            run += 1
        if run >= 2:
            out.append(0x80 | (run - 1))
            out.extend(px)
            i += run
            continue

        lit_start = i
        lit_count = 0
        while i < n_pixels and lit_count < 128:
            cur = raw[2 * i : 2 * i + 2]
            if i + 1 < n_pixels and raw[2 * (i + 1) : 2 * (i + 1) + 2] == cur:
                break
            lit_count += 1
            i += 1
        out.append(lit_count - 1)
        out.extend(raw[2 * lit_start : 2 * (lit_start + lit_count)])
    return bytes(out)


def decode_rle16(data: bytes, pixel_count: int) -> bytes:
    """Decompress RLE16 stream into raw little-endian RGB565 bytes."""
    expected_bytes = pixel_count * 2
    out = bytearray()
    pos = 0
    n = len(data)
    while pos < n and len(out) < expected_bytes:
        hdr = data[pos]
        pos += 1
        if hdr & 0x80:
            cnt = (hdr & 0x7F) + 1
            if pos + 2 > n:
                raise ValueError("Truncated RLE16 run packet")
            px = data[pos : pos + 2]
            pos += 2
            out.extend(px * cnt)
        else:
            cnt = hdr + 1
            end = pos + 2 * cnt
            if end > n:
                raise ValueError("Truncated RLE16 literal packet")
            out.extend(data[pos:end])
            pos = end
    return bytes(out)


def fnv1a_32(data: bytes) -> int:
    """Compute FNV-1a 32-bit hash over data."""
    hval = 0x811C9DC5
    for b in data:
        hval = ((hval ^ b) * 0x01000193) & 0xFFFFFFFF
    return hval


def rgb565_to_rgb888(raw: bytes, width: int, height: int) -> bytes:
    """Convert little-endian RGB565 bytes to packed RGB888 bytes."""
    pixels = struct.unpack("<" + "H" * (width * height), raw)
    rgb = bytearray(width * height * 3)
    idx = 0
    for c in pixels:
        r5 = (c >> 11) & 0x1F
        g6 = (c >> 5) & 0x3F
        b5 = c & 0x1F
        rgb[idx] = (r5 * 527 + 23) >> 6
        rgb[idx + 1] = (g6 * 259 + 33) >> 6
        rgb[idx + 2] = (b5 * 527 + 23) >> 6
        idx += 3
    return bytes(rgb)


def _png_chunk(chunk_type: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + chunk_type + data + struct.pack(">I", crc)


def rgb565_to_png(raw: bytes, width: int, height: int) -> bytes:
    """Encode little-endian RGB565 buffer as an RGB888 PNG without Pillow."""
    rgb = rgb565_to_rgb888(raw, width, height)
    stride = width * 3
    scanlines = bytearray()
    for y in range(height):
        scanlines.append(0x00)
        start = y * stride
        scanlines.extend(rgb[start : start + stride])

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    idat = zlib.compress(bytes(scanlines))
    return (
        PNG_SIGNATURE
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"IDAT", idat)
        + _png_chunk(b"IEND", b"")
    )


def cmd_snap(ser: serial.Serial, output: pathlib.Path, timeout: float) -> str:
    """Capture a screen snapshot over serial and write it as a PNG file."""
    send_command(ser, "!snap")
    deadline = time.monotonic() + timeout

    while True:
        line = read_protocol_line(ser, deadline)
        if line.startswith("!SNAP "):
            break

    parts = line.split()
    if len(parts) != 5 or parts[0] != "!SNAP":
        raise RuntimeError(f"Malformed !SNAP header: {line}")
    width = int(parts[1])
    height = int(parts[2])
    rle_len = int(parts[3])
    fnv_hex = parts[4]
    if width <= 0 or height <= 0 or rle_len < 0:
        raise RuntimeError(f"Invalid !SNAP dimensions: {line}")

    b64_chunks: list[str] = []
    while time.monotonic() < deadline:
        raw_line = ser.readline()
        if not raw_line:
            raise RuntimeError("Timeout waiting for !ENDSNAP")
        chunk = raw_line.decode("utf-8", errors="replace").strip()
        if not chunk:
            continue
        if chunk == "!ENDSNAP":
            break
        if chunk.startswith("ERR "):
            raise RuntimeError(chunk)
        b64_chunks.append(chunk)
    else:
        raise RuntimeError("Deadline exceeded waiting for !ENDSNAP")

    while True:
        done_line = read_protocol_line(ser, deadline)
        if done_line.startswith("OK snap"):
            break

    rle_bytes = base64.b64decode("".join(b64_chunks), validate=True)
    if len(rle_bytes) != rle_len:
        raise RuntimeError(f"RLE length mismatch: expected {rle_len}, got {len(rle_bytes)}")

    raw = decode_rle16(rle_bytes, width * height)
    expected_raw_len = width * height * 2
    if len(raw) != expected_raw_len:
        raise RuntimeError(f"Raw length mismatch: expected {expected_raw_len}, got {len(raw)}")

    expected_fnv = int(fnv_hex, 16)
    actual_fnv = fnv1a_32(raw)
    if actual_fnv != expected_fnv:
        raise RuntimeError(
            f"FNV-1a mismatch: expected 0x{expected_fnv:08x}, got 0x{actual_fnv:08x}"
        )

    png_bytes = rgb565_to_png(raw, width, height)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(png_bytes)
    return f"OK snap -> {output} ({width}x{height}, rle={rle_len} bytes)"


def run_self_test() -> None:
    """Verify RLE16 round-trip, FNV-1a, RGB565->RGB888 conversion, and PNG encoding."""
    width, height = 16, 16
    pixels: list[int] = []
    for y in range(height):
        for x in range(width):
            if y < 8:
                # Repeated solid blocks (exercises RLE16 run packets)
                color = 0xF800 if y < 4 else 0x07E0
            else:
                # Varied gradient (exercises RLE16 literal packets)
                r5 = (x * 2) & 0x1F
                g6 = ((y - 8) * 8) & 0x3F
                b5 = (x + y) & 0x1F
                color = (r5 << 11) | (g6 << 5) | b5
            pixels.append(color)

    raw = struct.pack("<" + "H" * (width * height), *pixels)
    rle = encode_rle16(raw)
    assert len(rle) < len(raw), "Expected RLE16 compression on synthetic image with solid rows"
    decoded = decode_rle16(rle, width * height)
    assert decoded == raw, "RLE16 round-trip mismatch"
    assert fnv1a_32(decoded) == fnv1a_32(raw), "FNV-1a mismatch after decode"

    png_bytes = rgb565_to_png(decoded, width, height)
    assert png_bytes.startswith(PNG_SIGNATURE), "Invalid PNG signature"

    chunks: dict[bytes, bytes] = {}
    pos = len(PNG_SIGNATURE)
    while pos < len(png_bytes):
        length = struct.unpack(">I", png_bytes[pos : pos + 4])[0]
        ctype = png_bytes[pos + 4 : pos + 8]
        cdata = png_bytes[pos + 8 : pos + 8 + length]
        crc_actual = struct.unpack(">I", png_bytes[pos + 8 + length : pos + 12 + length])[0]
        crc_expected = zlib.crc32(ctype + cdata) & 0xFFFFFFFF
        assert crc_actual == crc_expected, f"PNG CRC mismatch in chunk {ctype!r}"
        chunks[ctype] = cdata
        pos += 12 + length

    ihdr_w, ihdr_h, bit_depth, color_type, comp, flt, interlace = struct.unpack(
        ">IIBBBBB", chunks[b"IHDR"]
    )
    assert (ihdr_w, ihdr_h) == (width, height), "IHDR dimensions mismatch"
    assert (bit_depth, color_type, comp, flt, interlace) == (8, 2, 0, 0, 0), "IHDR format mismatch"
    assert b"IEND" in chunks and chunks[b"IEND"] == b"", "Missing or invalid IEND chunk"

    expected_rgb = rgb565_to_rgb888(raw, width, height)
    decompressed = zlib.decompress(chunks[b"IDAT"])
    row_bytes = width * 3
    assert len(decompressed) == height * (1 + row_bytes), "Unexpected IDAT scanline byte length"

    extracted_rgb = bytearray()
    for y in range(height):
        offset = y * (1 + row_bytes)
        assert decompressed[offset] == 0x00, f"Expected filter 0x00 on row {y}"
        extracted_rgb.extend(decompressed[offset + 1 : offset + 1 + row_bytes])
    assert bytes(extracted_rgb) == expected_rgb, "IDAT RGB payload mismatch"

    print("SELF-TEST OK")


def build_parser() -> argparse.ArgumentParser:
    """Construct CLI argument parser."""
    parser = argparse.ArgumentParser(description="ESP32-S3 AMOLED 2.16 serial UI harness")
    parser.add_argument("--port", default="COM7", help="Serial port (default: COM7)")
    parser.add_argument(
        "--timeout", type=float, default=10.0, help="Serial timeout in seconds (default: 10.0)"
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Run offline RLE16/FNV-1a/PNG self-test without hardware",
    )

    subparsers = parser.add_subparsers(dest="command")

    subparsers.add_parser("mqtt", help="Executa o autoteste MQTT").add_argument("action", choices=("selftest",))
    subparsers.add_parser("ping", help="Send !ping and verify pong response")
    subparsers.add_parser("agent-history-test", help="Verifica o parser, corte e envelope de histórico")

    tap_p = subparsers.add_parser("tap", help="Send !tap x y [ms]")
    tap_p.add_argument("x", type=int, help="X coordinate")
    tap_p.add_argument("y", type=int, help="Y coordinate")
    tap_p.add_argument("--ms", type=int, default=80, help="Press duration in ms (default: 80)")

    swipe_p = subparsers.add_parser("swipe", help="Send !swipe x1 y1 x2 y2 [ms]")
    swipe_p.add_argument("x1", type=int, help="Start X coordinate")
    swipe_p.add_argument("y1", type=int, help="Start Y coordinate")
    swipe_p.add_argument("x2", type=int, help="End X coordinate")
    swipe_p.add_argument("y2", type=int, help="End Y coordinate")
    swipe_p.add_argument("--ms", type=int, default=240, help="Swipe duration in ms (default: 240)")

    snap_p = subparsers.add_parser("snap", help="Capture framebuffer and save as PNG")
    snap_p.add_argument("output", type=pathlib.Path, help="Output PNG file path")

    sd_p = subparsers.add_parser("sd", help="Check, rescan, or FAT32-format microSD card")
    sd_p.add_argument("action", nargs="?", choices=("status", "rescan", "format"), default="status")
    subparsers.add_parser("state", help="Send !state and print audio/ai/gpio18/memory state")
    subparsers.add_parser("timings", help="Send !timings and print recorded conversation timings")
    tasks_p = subparsers.add_parser("tasks", help="List or clear persistent tasks on the board")
    tasks_p.add_argument("action", nargs="?", choices=("list", "clear"), default="list")
    mem_p = subparsers.add_parser("memories", help="List, test prune, or clear persistent memories")
    mem_p.add_argument("action", nargs="?", choices=("list", "clear", "test_prune"), default="list")
    alm_p = subparsers.add_parser("alarms", help="List or clear alarms")
    alm_p.add_argument("action", nargs="?", choices=("list", "clear"), default="list")
    subparsers.add_parser("weather", help="Print current weather state")
    prt_p = subparsers.add_parser("portal", help="Start, stop, or self-test configuration HTTP portal")
    prt_p.add_argument("action", choices=("on", "off", "test"))
    subparsers.add_parser("hub", help="Run loopback self-test for hub/usage/agents/agenda/lumen")
    subparsers.add_parser("extras", help="Run extras self-test (web search, home, persona)")
    rp_p = subparsers.add_parser("remind_past", help="Inject past-due reminder to test missed alert")
    rp_p.add_argument("title", type=str)

    ask_p = subparsers.add_parser("ask", help="Send !ask <prompt> and print response")
    ask_p.add_argument("prompt", type=str, help="Question text to send")

    bento_p = subparsers.add_parser("bento", help="Send !bento off or !bento <char_idx> [state_idx]")
    bento_p.add_argument("target", type=str, help="'off' or character index (0..3)")
    bento_p.add_argument("state", type=int, nargs="?", default=1, help="State index (0..3, default: 1)")

    ui_p = subparsers.add_parser("ui", help="Send !ui <mode> to force or reset UI mode")
    ui_p.add_argument(
        "mode",
        choices=("idle", "listening", "thinking", "speaking", "tasks", "task_added", "reminder", "alarms", "sd_info", "usage", "usage_forecast_preview", "agents_preview", "agents_multi_preview", "agents_chat_preview", "agents_usage_preview", "agent_turn", "agent_approve", "needs_you_question", "needs_you_permission", "needs_you_pc_only", "needs_you_private", "agentes", "agenda", "history", "agent_history_preview", "pair", "notif", "settings", "err_wifi", "err_ai", "err_limit", "page", "auto"),
        help="Target UI mode ('page' precisa do numero 0-5)",
    )
    ui_p.add_argument("pagina", nargs="?", type=int, choices=range(6), metavar="0-5", help="Pagina para 'ui page': 0 Uso, 1 Agentes, 2 Descanso, 3 Tarefas, 4 Alarmes, 5 Agenda")

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    if args.self_test:
        run_self_test()
        return 0

    if not args.command:
        parser.print_help(sys.stderr)
        return 2

    prompt_clean = ""
    bento_cmd = ""
    if args.command == "ask":
        if not args.prompt.strip():
            parser.error("prompt must not be empty")
        prompt_clean = args.prompt.replace("\r", " ").replace("\n", " ")
    elif args.command == "bento":
        if args.target == "off":
            bento_cmd = "!bento off"
        else:
            try:
                char_idx = int(args.target)
            except ValueError:
                parser.error(f"invalid bento target: {args.target!r} (expected 'off' or 0..3)")
            if not (0 <= char_idx <= 3):
                parser.error(f"char_idx must be in 0..3, got {char_idx}")
            if not (0 <= args.state <= 3):
                parser.error(f"state_idx must be in 0..3, got {args.state}")
            bento_cmd = f"!bento {char_idx} {args.state}"

    try:
        ser = open_serial(args.port, args.timeout)
    except serial.SerialException as exc:
        print(f"Serial error: {exc}", file=sys.stderr)
        return 1

    try:
        if args.command == "mqtt":
            send_command(ser, "!h mqtt selftest")
            deadline = time.monotonic() + args.timeout
            falhou = False
            while True:
                line = read_protocol_line(ser, deadline)
                print(line)
                falhou |= line.startswith("FAIL")
                if "mqtt selftest fim" in line:
                    return int(falhou)

        if args.command == "ping":
            send_command(ser, "!ping")
            print(expect_ok(ser, "OK pong ", args.timeout))
        elif args.command == "tap":
            send_command(ser, f"!tap {args.x} {args.y} {args.ms}")
            print(expect_ok(ser, "OK tap ", args.timeout))
        elif args.command == "swipe":
            send_command(ser, f"!swipe {args.x1} {args.y1} {args.x2} {args.y2} {args.ms}")
            print(expect_ok(ser, "OK swipe ", args.timeout))
        elif args.command == "agent-history-test":
            send_command(ser, "!h agent_history selftest")
            print(expect_ok(ser, "OK agent_history selftest", args.timeout))

        elif args.command == "snap":
            print(cmd_snap(ser, args.output, args.timeout))
        elif args.command == "sd":
            cmd = "!sd" if args.action == "status" else f"!sd {args.action}"
            send_command(ser, cmd)
            wait = max(args.timeout, 60.0) if args.action == "format" else args.timeout
            print(expect_ok(ser, "OK sd ", wait))
        elif args.command == "state":
            send_command(ser, "!state")
            print(expect_ok(ser, "OK state ", args.timeout))
        elif args.command == "timings":
            send_command(ser, "!timings")
            deadline = time.monotonic() + args.timeout
            while True:
                line = read_protocol_line(ser, deadline)
                print(line)
                if line.startswith("OK timings "):
                    break
        elif args.command == "tasks":
            cmd = "!tasks clear" if args.action == "clear" else "!tasks"
            send_command(ser, cmd)
            deadline = time.monotonic() + args.timeout
            while True:
                line = read_protocol_line(ser, deadline)
                print(line)
                if line.startswith("OK tasks"):
                    break
        elif args.command == "memories":
            cmd = "!memories" if args.action == "list" else f"!memories {args.action}"
            send_command(ser, cmd)
            deadline = time.monotonic() + args.timeout
            while True:
                line = read_protocol_line(ser, deadline)
                print(line)
                if line.startswith("OK memories"):
                    break
        elif args.command == "alarms":
            cmd = "!alarms clear" if args.action == "clear" else "!alarms"
            send_command(ser, cmd)
            deadline = time.monotonic() + args.timeout
            while True:
                line = read_protocol_line(ser, deadline)
                print(line)
                if line.startswith("OK alarms"):
                    break
        elif args.command == "weather":
            send_command(ser, "!weather")
            print(expect_ok(ser, "OK weather", args.timeout))
        elif args.command == "portal":
            send_command(ser, f"!portal {args.action}")
            print(expect_ok(ser, "OK portal", args.timeout))
        elif args.command == "hub":
            send_command(ser, "!hub test")
            print(expect_ok(ser, "OK hub test", max(args.timeout, 15.0)))
        elif args.command == "extras":
            send_command(ser, "!extras test")
            print(expect_ok(ser, "OK extras test", max(args.timeout, 15.0)))
        elif args.command == "remind_past":
            send_command(ser, f"!remind_past {args.title}")
            print(expect_ok(ser, "OK remind_past", args.timeout))
        elif args.command == "ask":
            send_command(ser, f"!ask {prompt_clean}")
            print(expect_ok(ser, "OK ask", args.timeout))
        elif args.command == "bento":
            send_command(ser, bento_cmd)
            print(expect_ok(ser, "OK bento", args.timeout))
        elif args.command == "ui":
            if args.mode == "page" and args.pagina is None:
                parser.error("ui page exige a pagina 0-5")
            send_command(ser, f"!ui page {args.pagina}" if args.mode == "page" else f"!ui {args.mode}")
            print(expect_ok(ser, "OK ui", args.timeout))
        else:
            parser.error(f"Unknown command: {args.command}")
    except (RuntimeError, ValueError, serial.SerialException) as exc:
        print(f"Error: {exc}", file=sys.stderr)
        return 1
    finally:
        ser.close()

    return 0


if __name__ == "__main__":
    sys.exit(main())
