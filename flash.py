#!/usr/bin/env python3
"""Auto-detect connected ESP32-S3 or ESP32-C3 board and flash via PlatformIO.

Usage:
  ./flash.py                     # Auto-detect chip over USB and upload
  ./flash.py --monitor           # Auto-detect over USB, upload, then open serial monitor
  ./flash.py --port /dev/cu...   # Probe a specific serial port and upload
  ./flash.py --ota [host_or_ip]  # Auto-detect chip via /api/status and OTA upload
  ./flash.py --dry-run           # Detect board and print command without running PlatformIO
"""

from __future__ import annotations

import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import urllib.error
import urllib.request
from pathlib import Path

CHIP_TO_ENV = {
    "ESP32-S3": "esp32-s3-zero",
    "ESP32-C3": "esp32-c3-supermini",
}

# Per-panel hardware overrides keyed by full uppercase MAC address (USB)
# or 4-character uppercase deviceId (OTA /api/status).
# Add any custom-wired panel here and flash.py will select its env automatically.
BOARD_ENV_OVERRIDES = {
    "AC:A7:04:C0:2A:54": "esp32-c3-legacy-17x15",
    "2A54": "esp32-c3-legacy-17x15",
}

ESPRESSIF_VID = 0x303A
USB_SERIAL_VIDS = {0x303A, 0x10C4, 0x1A86, 0x0403}


def find_pio() -> str:
    for name in ("pio", "platformio"):
        path = shutil.which(name)
        if path:
            return path
    candidates = [
        Path.home() / ".platformio" / "penv" / "bin" / "pio",
        *sorted(Path.home().glob("Library/Python/*/bin/pio"), reverse=True),
        *sorted(Path.home().glob(".local/bin/pio")),
    ]
    for candidate in candidates:
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return str(candidate)
    sys.exit("Error: PlatformIO CLI ('pio') not found on PATH.")


def find_esptool_cmd() -> list[str]:
    pio_core = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    pio_esptool = pio_core / "packages" / "tool-esptoolpy" / "esptool.py"
    if pio_esptool.is_file():
        return [sys.executable, str(pio_esptool)]

    for name in ("esptool.py", "esptool"):
        path = shutil.which(name)
        if path:
            return [path]

    return [sys.executable, "-m", "esptool"]


def list_candidate_ports() -> list[str]:
    try:
        from serial.tools import list_ports  # type: ignore

        scored: list[tuple[int, str]] = []
        for p in list_ports.comports():
            dev = p.device
            dev_lower = dev.lower()
            desc = f"{p.description or ''} {p.manufacturer or ''}".lower()
            if (
                "bluetooth" in desc
                or "bluetooth" in dev_lower
                or "debug-console" in dev_lower
                or "wlan-debug" in dev_lower
            ):
                continue
            if p.vid == ESPRESSIF_VID:
                priority = 0
            elif p.vid in USB_SERIAL_VIDS:
                priority = 1
            elif any(tok in dev_lower for tok in ("usbmodem", "usbserial", "ttyacm", "ttyusb")) or re.match(
                r"^com\d+$", dev_lower
            ):
                priority = 2
            else:
                continue
            scored.append((priority, dev))
        scored.sort(key=lambda item: (item[0], item[1]))
        return [dev for _, dev in scored]
    except ImportError:
        ports: list[str] = []
        for pattern in ("/dev/cu.usbmodem*", "/dev/cu.usbserial*", "/dev/ttyACM*", "/dev/ttyUSB*"):
            ports.extend(sorted(glob.glob(pattern)))
        return ports


def probe_usb_chip(port: str, esptool_cmd: list[str]) -> tuple[str, str | None] | None:
    cmd = [
        *esptool_cmd,
        "--port",
        port,
        "--before",
        "default_reset",
        "--after",
        "hard_reset",
        "chip_id",
    ]
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=15,
        )
    except (subprocess.TimeoutExpired, FileNotFoundError):
        return None

    output = proc.stdout or ""
    chip_match = re.search(r"(?:Detecting chip type\.\.\.\s*|Chip is\s+)(ESP32-[A-Z0-9]+)", output)
    if not chip_match:
        return None
    mac_match = re.search(r"MAC:\s*([0-9a-fA-F:]{17})", output)
    mac = mac_match.group(1).upper() if mac_match else None
    return chip_match.group(1).upper(), mac


def detect_usb_target(explicit_port: str | None) -> tuple[str, str | None, str]:
    esptool_cmd = find_esptool_cmd()
    ports = [explicit_port] if explicit_port else list_candidate_ports()
    if not ports:
        sys.exit(
            "Error: No USB serial ports found. Connect an ESP32-S3 or ESP32-C3 board "
            "or pass --port <device>."
        )

    for port in ports:
        print(f"[flash.py] Probing {port}...")
        res = probe_usb_chip(port, esptool_cmd)
        if res:
            chip, mac = res
            return chip, mac, port

    sys.exit(
        f"Error: Could not detect an ESP32 chip on: {', '.join(ports)}.\n"
        "Tip: Hold BOOT while tapping RESET if the board is not entering bootloader mode."
    )


def resolve_base_env(chip: str, mac: str | None = None, device_id: str | None = None) -> str:
    if mac:
        mac_norm = mac.upper().strip()
        if mac_norm in BOARD_ENV_OVERRIDES:
            return BOARD_ENV_OVERRIDES[mac_norm]
        derived_id = mac_norm.replace(":", "")[-4:]
        if derived_id in BOARD_ENV_OVERRIDES:
            return BOARD_ENV_OVERRIDES[derived_id]
    if device_id:
        id_norm = device_id.upper().strip()
        if id_norm in BOARD_ENV_OVERRIDES:
            return BOARD_ENV_OVERRIDES[id_norm]
    env_name = CHIP_TO_ENV.get(chip)
    if not env_name:
        sys.exit(f"Error: Unsupported chip '{chip}'. Supported: {', '.join(CHIP_TO_ENV)}")
    return env_name


def load_env_device_ip(project_dir: Path) -> str | None:
    env_file = project_dir / ".env"
    if not env_file.is_file():
        return None
    for line in env_file.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            key, val = line.split("=", 1)
            if key.strip() == "DEVICE_IP":
                cleaned = val.strip().strip('"').strip("'")
                if cleaned:
                    return cleaned
    return None


def detect_ota_target(host: str) -> tuple[str, str | None]:
    url = f"http://{host}/api/status"
    print(f"[flash.py] Querying {url} for chip type & panel ID...")
    try:
        with urllib.request.urlopen(url, timeout=5) as resp:
            data = json.loads(resp.read().decode("utf-8"))
    except (urllib.error.URLError, TimeoutError, json.JSONDecodeError) as exc:
        sys.exit(f"Error: Failed to query {url}: {exc}")

    chip = str(data.get("chip", "")).upper().strip()
    if not chip:
        sys.exit(
            f"Error: Device at {host} did not report a 'chip' field in /api/status "
            "(older firmware). Flash once over USB or run pio with -e <env>_ota."
        )
    device_id = str(data.get("deviceId", "")).upper().strip() or None
    return chip, device_id


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Auto-detect ESP32-S3 / ESP32-C3 board and flash with PlatformIO."
    )
    parser.add_argument("--port", help="Explicit serial port to probe and flash over USB")
    parser.add_argument(
        "--ota",
        nargs="?",
        const="__DEFAULT__",
        help="Flash over OTA (optionally pass hostname or IP; defaults to DEVICE_IP in .env or aurora.local)",
    )
    parser.add_argument("-e", "--env", dest="explicit_env", help="Force a specific PlatformIO environment")
    parser.add_argument("-m", "--monitor", action="store_true", help="Open serial monitor after USB upload")
    parser.add_argument("-b", "--build-only", action="store_true", help="Detect board and compile without uploading")
    parser.add_argument("--dry-run", action="store_true", help="Detect board and print PlatformIO command only")
    args = parser.parse_args()

    project_dir = Path(__file__).resolve().parent
    pio = find_pio()

    if args.ota is not None:
        host = (
            args.ota
            if args.ota != "__DEFAULT__"
            else (os.environ.get("DEVICE_IP") or load_env_device_ip(project_dir) or "aurora.local")
        )
        chip, device_id = detect_ota_target(host)
        base_env = args.explicit_env or resolve_base_env(chip, device_id=device_id)
        env_name = base_env if base_env.endswith("_ota") else f"{base_env}_ota"
        id_str = f" (ID {device_id})" if device_id else ""
        print(f"[flash.py] Detected {chip}{id_str} at {host} -> environment '{env_name}'")
        cmd = [pio, "run", "-e", env_name]
        if not args.build_only:
            cmd += ["-t", "upload", "--upload-port", host]
    else:
        chip, mac, port = detect_usb_target(args.port)
        env_name = args.explicit_env or resolve_base_env(chip, mac=mac)
        mac_str = f" (MAC {mac})" if mac else ""
        print(f"[flash.py] Detected {chip}{mac_str} on {port} -> environment '{env_name}'")
        cmd = [pio, "run", "-e", env_name]
        if not args.build_only:
            cmd += ["-t", "upload", "--upload-port", port]
            if args.monitor:
                cmd += ["-t", "monitor", "--monitor-port", port]

    print(f"[flash.py] Command: {' '.join(cmd)}")
    if args.dry_run:
        return 0

    return subprocess.call(cmd, cwd=str(project_dir))


if __name__ == "__main__":
    sys.exit(main())
