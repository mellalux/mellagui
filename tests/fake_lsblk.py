#!/usr/bin/env python3
"""Stand-in for `lsblk -J -b -o ...` for mellagui-server (MELLAGUI_LSBLK): two disks, one with partitions, a loop device the program must leave out.
$FAKE_LSBLK_FAIL = a message makes it fail."""
import json, os, sys
STATIC = {'sda1': ['/boot/efi'], 'sda2': ['/', '/var/snap']}


def mounts():
    """name -> places: the system's own, and what the stand-in mount / umount of the helper kept in $MELLAGUI_SYS_ROOT/lsblk-mounts."""
    m = dict(STATIC)
    try:
        with open(os.environ.get('MELLAGUI_SYS_ROOT', '') + '/lsblk-mounts') as f:
            for l in f.read().splitlines():
                n, d = l.split(' ', 1)
                m[n] = [x for x in m.get(n, []) if x != d] + [d]
    except FileNotFoundError:
        pass
    return m


M = mounts()
if os.environ.get('FAKE_LSBLK_FAIL'):
    print(os.environ['FAKE_LSBLK_FAIL'])
    sys.exit(1)
print(json.dumps({'blockdevices': [
    {'name': 'loop0', 'type': 'loop', 'size': 1000, 'fstype': 'squashfs', 'label': None, 'mountpoints': ['/snap/x/1'], 'model': None, 'rm': False, 'ro': True, 'rota': True},
    {'name': 'sda', 'type': 'disk', 'size': 500107862016, 'fstype': None, 'label': None, 'mountpoints': [None], 'model': 'Samsung SSD 860  ', 'rm': False, 'ro': False, 'rota': False,
     'children': [
         {'name': 'sda1', 'type': 'part', 'size': 536870912, 'fstype': 'vfat', 'label': 'EFI', 'uuid': '0C46-A302', 'partuuid': 'p-1', 'partlabel': None, 'mountpoints': M.get('sda1') or [None], 'model': None, 'rm': False, 'ro': False, 'rota': False},
         {'name': 'sda2', 'type': 'part', 'size': 499570991104, 'fstype': 'ext4', 'label': None, 'uuid': 'eafc6e96-0001', 'partuuid': 'p-2', 'partlabel': None, 'mountpoints': M.get('sda2') or [None], 'model': None, 'rm': False, 'ro': False, 'rota': False}]},
    {'name': 'sdb', 'type': 'disk', 'size': 4000787030016, 'fstype': None, 'label': None, 'mountpoints': [None], 'model': 'WDC WD40EFRX', 'rm': False, 'ro': False, 'rota': True,
     'children': [
         {'name': 'sdb1', 'type': 'part', 'size': 4000785104896, 'fstype': 'ext4', 'label': 'backup', 'uuid': 'bbbb-2222', 'partuuid': 'p-4', 'partlabel': 'BACKUP', 'mountpoints': M.get('sdb1') or [None], 'model': None, 'rm': False, 'ro': False, 'rota': True}]},
]}))
