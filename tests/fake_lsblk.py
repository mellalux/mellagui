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


def sdc():
    """A third disk, only when a test puts $MELLAGUI_SYS_ROOT/lsblk-sdc there: its lines are "sdc1 SIZE" a partition (the stand-in sfdisk changes the file); where it is mounted the
    stand-in mount tells like for the others. Missing: no sdc at all."""
    try:
        with open(os.environ.get('MELLAGUI_SYS_ROOT', '') + '/lsblk-sdc') as f:
            lines = f.read().splitlines()
    except FileNotFoundError:
        return []
    kids = []
    for l in lines:
        w = l.split()
        if len(w) == 2 and w[0].startswith('sdc'):
            kids.append({'name': w[0], 'type': 'part', 'size': int(w[1]), 'fstype': 'ext4' if os.path.exists(os.environ.get('MELLAGUI_SYS_ROOT', '') + '/formatted-' + w[0]) else None, 'label': None, 'uuid': 'cccc-' + w[0], 'partuuid': 'p-' + w[0], 'partlabel': None,
                         'mountpoints': M.get(w[0]) or [None], 'model': None, 'rm': False, 'ro': False, 'rota': True})
    d = {'name': 'sdc', 'type': 'disk', 'size': 8000000000, 'fstype': None, 'label': None, 'mountpoints': [None], 'model': 'Test disk', 'rm': False, 'ro': False, 'rota': True}
    if kids:
        d['children'] = kids
    return [d]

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
] + sdc()}))
