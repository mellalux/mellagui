#!/usr/bin/env python3
"""A stand-in for `scanimage` (MELLAGUI_SCANIMAGE): one scanner found by two drivers; a scan writes a small PPM, red at the top left.

$FAKE_SCAN_LOG gets one line with the arguments of every scan; with $FAKE_SCAN_FAIL the scan fails."""
import os
import sys

args = sys.argv[1:]
if '--formatted-device-list' in args:
    print('<html>noise of a driver</html>')
    print('escl:http://192.0.2.1:80\tCanon\tTest scanner')
    print('airscan:e0:Canon Test scanner\teSCL\tCanon Test scanner')
    sys.exit(0)
with open(os.environ['FAKE_SCAN_LOG'], 'a') as f:
    f.write(' '.join(a for a in args if not a.startswith('/')) + '\n')
if os.environ.get('FAKE_SCAN_FAIL'):
    sys.stderr.write('scanimage: open of device failed: Device busy\n')
    sys.exit(1)
sys.stderr.write('Progress: 50.0%\rProgress: 100.0%\r')
w, h = 160, 240
with open(args[args.index('-o') + 1], 'wb') as f:
    f.write(b'P6\n%d %d\n255\n' % (w, h))
    for y in range(h):
        f.write(b''.join(b'\xd0\x20\x20' if x < 40 and y < 40 else b'\xf4\xf4\xf4' for x in range(w)))
