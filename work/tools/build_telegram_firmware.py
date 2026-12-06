#!/usr/bin/env python3
"""Build Telegram firmware using the installed Arduino ESP32 core."""
from __future__ import annotations
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
CLI = Path('/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli')
if os.environ.get('ARDUINO_CLI'):
    CLI = Path(os.environ['ARDUINO_CLI'])
FIRMWARE = ROOT / 'work/firmware/voice_box_telegram_v1'
LIBRARIES = ROOT / 'work/libraries'
OUTPUT = ROOT / 'work/build/telegram'
FQBN = 'esp32:esp32:esp32:PartitionScheme=huge_app'

if not CLI.is_file():
    raise SystemExit(f'Arduino CLI not found at {CLI}; set ARDUINO_CLI to its path.')
OUTPUT.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix='pipbox-telegram-build-') as temp:
    temp = Path(temp)
    staged_firmware = temp / 'voice_box_telegram_v1'
    staged_libraries = temp / 'libraries'
    shutil.copytree(FIRMWARE, staged_firmware)
    shutil.copytree(LIBRARIES, staged_libraries,
                    ignore=shutil.ignore_patterns('.git', '__pycache__'))
    cli_config = temp / 'arduino-cli.yaml'
    user_dir = temp / 'arduino-user'
    cli_config.write_text(
        'directories:\n'
        '  data: ' + str(Path.home() / 'Library/Arduino15') + '\n'
        '  user: ' + str(user_dir) + '\n', encoding='utf-8')
    build_dir = temp / 'build'
    command = [str(CLI), 'compile', '--config-file', str(cli_config), '--fqbn', FQBN,
               '--libraries', str(staged_libraries), '--jobs', '4', '--build-path', str(build_dir),
               str(staged_firmware)]
    result = subprocess.run(command, text=True, capture_output=True)
    print(result.stdout, end='')
    print(result.stderr, end='')
    if result.returncode:
        raise SystemExit(result.returncode)
    products = {
        'voice_box_telegram_v1.ino.bin': 'application.bin',
        'voice_box_telegram_v1.ino.elf': 'application.elf',
        'voice_box_telegram_v1.ino.bootloader.bin': 'bootloader.bin',
        'voice_box_telegram_v1.ino.partitions.bin': 'partitions.bin',
        'boot_app0.bin': 'boot_app0.bin',
    }
    for source_name, destination_name in products.items():
        source = build_dir / source_name
        if not source.is_file():
            raise SystemExit(f'Expected build artifact missing: {source_name}')
        shutil.copy2(source, OUTPUT / destination_name)
lines = []
for path in sorted(OUTPUT.glob('*.bin')):
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    lines.append(f'{digest}  {path.name}')
(OUTPUT / 'SHA256SUMS.txt').write_text('\n'.join(lines) + '\n', encoding='utf-8')
print(f'Firmware artifacts exported to {OUTPUT}')
print('Flash the application through Arduino IDE/CLI so existing NVS is preserved; do not flash a merged full image.')
