#!/usr/bin/env python3
"""Read Pipbox status or request one queued playback without Arduino IDE.
No Wi-Fi credentials or bot tokens are read or changed. PLAY1 plays/acknowledges
one message using the same path as a physical tap. The board must be fully
powered (SD and amplifier VIN restored) for that command.
"""
import argparse
from pathlib import Path
import sys
import time
import select

ROOT = Path(__file__).resolve().parents[2]
try:
    import serial
except ImportError:
    sys.path.insert(0, str(ROOT / 'work/firmware/quote_box/vendor'))
    import serial

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--port', default='/dev/cu.usbserial-0001')
parser.add_argument('--command', choices=['STATUS1', 'POLL1', 'PLAY1', 'CODEC1'])
parser.add_argument('--seconds', type=float, default=35)
parser.add_argument('--interactive', action='store_true', help='Keep logging; accept STATUS1, POLL1, PLAY1, CODEC1 or QUIT on stdin')
args = parser.parse_args()
connection = serial.Serial(port=None, baudrate=115200, timeout=0.2)
connection.dtr = False
connection.rts = False
connection.port = args.port
try:
    connection.open()
    started = time.monotonic()
    sent = False
    while args.interactive or time.monotonic() - started < args.seconds:
        if args.interactive and select.select([sys.stdin], [], [], 0)[0]:
            command = sys.stdin.readline().strip()
            if command == 'QUIT' or not command:
                break
            if command not in {'STATUS1', 'POLL1', 'PLAY1', 'CODEC1'}:
                print('Unknown diagnostic command', flush=True)
            else:
                connection.write((command + '\n').encode('ascii'))
                connection.flush()
        if args.command and not sent and time.monotonic() - started >= 2:
            connection.write((args.command + '\n').encode('ascii'))
            connection.flush()
            sent = True
        line = connection.readline()
        if line:
            print(line.decode('utf-8', errors='replace').rstrip(), flush=True)
finally:
    connection.close()
