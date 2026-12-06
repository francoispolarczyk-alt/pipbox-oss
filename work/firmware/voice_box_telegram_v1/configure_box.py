"""Send Wi-Fi and relay settings to one ESP32 over its USB serial port.

Install pyserial first: python3 -m pip install pyserial
The settings are prompted without echo for secrets and stored in ESP32 NVS.
"""

import argparse
import base64
import getpass
import json
import subprocess
import sys
import time
from pathlib import Path
from urllib.parse import urlparse

try:
    import serial
except ImportError:
    raise SystemExit("pyserial is needed: python3 -m pip install pyserial")


def encoded(value: str) -> str:
    return base64.b64encode(value.encode("utf-8")).decode("ascii")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="USB serial port, e.g. /dev/cu.usbserial-0001")
    parser.add_argument("role", choices=("box-a", "box-b"))
    parser.add_argument("--relay-url", default="https://YOUR_WORKER_URL")
    parser.add_argument("--secrets-file", type=Path,
                        help="Private local JSON file containing BOX_A_TOKEN and BOX_B_TOKEN")
    parser.add_argument("--ssid", help="Wi-Fi network name; prompted if omitted")
    parser.add_argument("--mac-password-prompt", action="store_true",
                        help="Ask for Wi-Fi password in a hidden macOS dialog")
    args = parser.parse_args()

    ssid = (args.ssid or input("Wi-Fi network name: ")).strip()
    if args.mac_password_prompt:
        result = subprocess.run(
            ["osascript", "-e", 'text returned of (display dialog "Enter the 2.4 GHz Wi-Fi password for the voice box" default answer "" with hidden answer buttons {"Cancel", "OK"} default button "OK")'],
            capture_output=True, text=True, check=False,
        )
        if result.returncode:
            raise SystemExit("Password entry was cancelled")
        password = result.stdout.rstrip("\n")
    else:
        password = getpass.getpass("Wi-Fi password (hidden): ")
    url = args.relay_url.strip().rstrip("/")
    if args.secrets_file:
        if args.secrets_file.stat().st_mode & 0o077:
            raise SystemExit("Secrets file must be private (permissions 0600)")
        key = "BOX_A_TOKEN" if args.role == "box-a" else "BOX_B_TOKEN"
        token = json.loads(args.secrets_file.read_text(encoding="utf-8"))[key]
    else:
        token = getpass.getpass(f"Secret token for {args.role} (hidden): ").strip()
    parsed = urlparse(url)
    if not ssid or parsed.scheme != "https" or not parsed.netloc or len(token) < 24:
        raise SystemExit("Missing Wi-Fi name, HTTPS relay URL, or valid token")
    if any("\t" in value or "\n" in value for value in (ssid, password, url, token)):
        raise SystemExit("Settings cannot contain tab or newline characters")

    line = "\t".join(
        ("CFG1", args.role, encoded(ssid), encoded(password), encoded(url), encoded(token))
    ) + "\n"
    try:
        with serial.Serial(args.port, 115200, timeout=1, write_timeout=3) as device:
            time.sleep(2)  # Opening a serial port can reset an ESP32.
            device.reset_input_buffer()
            device.write(line.encode("ascii"))
            device.flush()
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                response = device.readline().decode("utf-8", errors="replace").strip()
                if response == "CONFIG_SAVED":
                    print("Settings saved on the ESP32. It is restarting.")
                    return 0
                if response.startswith("CONFIG_ERROR:"):
                    print(response, file=sys.stderr)
                    return 1
    except serial.SerialException as error:
        raise SystemExit(f"Cannot communicate with {args.port}: {error}") from error
    print("No confirmation from the ESP32; settings may not have been saved.", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
