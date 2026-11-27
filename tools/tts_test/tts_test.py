#!/usr/bin/env python3
"""Teste de voz TTS na placa: a placa baixa o WAV por HTTP local para o /sdcard e toca do SD.

Uso: python tts_test.py francisca.wav --host 192.168.18.165 [--port COM7] [--http-port 8765]
(sirva a pasta antes com: python -m http.server 8765 --bind <host>)
"""

import argparse
import pathlib
import sys
import time
import wave

import serial


def fnv1a_32(data: bytes) -> int:
    h = 2166136261
    for b in data:
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return h


def open_serial(port: str) -> serial.Serial:
    ser = serial.Serial()
    ser.port = port
    ser.baudrate = 115200
    ser.timeout = 0.5
    ser.dtr = True
    ser.rts = False
    ser.open()
    return ser


def cmd(ser: serial.Serial, line: str, ok_prefix: str, timeout: float, log: list[str]) -> str:
    ser.reset_input_buffer()
    ser.write(("!" + line + "\n").encode())
    ser.flush()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        raw = ser.readline().decode("utf-8", errors="replace").rstrip("\r\n")
        if not raw:
            continue
        log.append(raw)
        if raw.startswith("ERR"):
            raise RuntimeError(raw)
        if raw.startswith(ok_prefix):
            return raw
    raise RuntimeError(f"timeout esperando '{ok_prefix}'")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("wav")
    ap.add_argument("--host", required=True)
    ap.add_argument("--port", default="COM7")
    ap.add_argument("--http-port", type=int, default=8765)
    a = ap.parse_args()

    path = pathlib.Path(a.wav)
    data = path.read_bytes()
    with wave.open(str(path)) as w:
        dur = w.getnframes() / w.getframerate()
        print(f"arquivo {path.name}: {len(data)} bytes, {w.getframerate()} Hz, {w.getnchannels()} ch, {dur:.1f} s")
    want_fnv = fnv1a_32(data)

    log: list[str] = []
    ser = open_serial(a.port)
    try:
        print(cmd(ser, "ping", "OK pong", 5, log))
        url = f"http://{a.host}:{a.http_port}/{path.name}"
        for tries in range(30):
            try:
                got = cmd(ser, f"tts_get {url}", "OK tts_get", 60, log)
                break
            except RuntimeError as e:
                if "wifi_off" not in str(e) or tries == 29:
                    raise
                time.sleep(1)
        print(got)
        fields = dict(kv.split("=") for kv in got.split()[2:])
        if int(fields["bytes"]) != len(data) or int(fields["fnv"], 16) != want_fnv:
            print(f"ERRO: checksum diverge (local bytes={len(data)} fnv={want_fnv:08x})")
            return 1
        print(f"checksum confere: fnv={want_fnv:08x}")
        print(cmd(ser, "play_wav", "OK play_wav", 5, log))

        # Acompanha o log serial até a audio_task dizer como terminou.
        deadline = time.monotonic() + dur + 20
        result = None
        while time.monotonic() < deadline and result is None:
            raw = ser.readline().decode("utf-8", errors="replace").rstrip("\r\n")
            if not raw:
                continue
            log.append(raw)
            if "audio:" in raw or "ERR" in raw or "esp_codec_dev" in raw or "I2S" in raw:
                print("  log:", raw)
            if "wav OK" in raw or "wav ERR" in raw:
                result = raw
        def audio_err(l: str) -> bool:
            low = l.lower()
            return ("wav ERR" in l or "falha esp_codec_dev_write" in l
                    or ("E (" in l and ("audio" in low or "i2s" in low or "codec" in low or "es8311" in low)))
        bad = [l for l in log if audio_err(l)]
        other = [l for l in log if l.startswith("E (") and not audio_err(l)]
        if other:
            print(f"(ignorados {len(other)} erros de outros módulos, ex.: {other[0]})")
        if bad:
            print("linhas de erro de áudio no log:")
            for l in bad:
                print("  ", l)
        if result and "pior_atraso=" in result:
            lag = int(result.split("pior_atraso=")[1].split()[0])
            if lag > 0:
                print(f"ATENÇÃO: o DMA I2S secou por ~{lag} ms (picote audível)")
                bad.append(result)
        if not result or "wav OK" not in result or bad:
            print("FALHOU")
            return 1
        print("TOCOU ATÉ O FIM SEM ERRO")
        return 0
    finally:
        ser.close()


if __name__ == "__main__":
    sys.exit(main())
