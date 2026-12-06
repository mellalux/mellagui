#!/usr/bin/env python3
"""Stand-in for `lsblk -J -b -o ...` for mellagui-server (MELLAGUI_LSBLK): two disks, one with partitions, a loop device the program must leave out.
$FAKE_LSBLK_FAIL = a message makes it fail."""
import json, os, sys
if os.environ.get('FAKE_LSBLK_FAIL'):
    print(os.environ['FAKE_LSBLK_FAIL'])
    sys.exit(1)
print(json.dumps({'blockdevices': [
    {'name': 'loop0', 'type': 'loop', 'size': 1000, 'fstype': 'squashfs', 'label': None, 'mountpoints': ['/snap/x/1'], 'model': None, 'rm': False, 'ro': True, 'rota': True},
    {'name': 'sda', 'type': 'disk', 'size': 500107862016, 'fstype': None, 'label': None, 'mountpoints': [None], 'model': 'Samsung SSD 860  ', 'rm': False, 'ro': False, 'rota': False,
     'children': [
         {'name': 'sda1', 'type': 'part', 'size': 536870912, 'fstype': 'vfat', 'label': 'EFI', 'mountpoints': ['/boot/efi'], 'model': None, 'rm': False, 'ro': False, 'rota': False},
         {'name': 'sda2', 'type': 'part', 'size': 499570991104, 'fstype': 'ext4', 'label': None, 'mountpoints': ['/', '/var/snap'], 'model': None, 'rm': False, 'ro': False, 'rota': False}]},
    {'name': 'sdb', 'type': 'disk', 'size': 4000787030016, 'fstype': None, 'label': None, 'mountpoints': [None], 'model': 'WDC WD40EFRX', 'rm': False, 'ro': False, 'rota': True,
     'children': [
         {'name': 'sdb1', 'type': 'part', 'size': 4000785104896, 'fstype': 'ext4', 'label': 'backup', 'mountpoints': [None], 'model': None, 'rm': False, 'ro': False, 'rota': True}]},
]}))
