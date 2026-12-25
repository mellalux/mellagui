#!/usr/bin/env python3
"""A stand-in for both `lsblk` and `udisksctl` (MELLAGUI_LSBLK, MELLAGUI_UDISKSCTL): the drives of the file $FAKE_DRIVES_STATE.

{"stick": true, "mounted": false, "busy": false}: a system disk that must never show, and a USB stick while "stick" is true.
What udisksctl was asked goes into $FAKE_DRIVES_LOG, one line a call."""
import json
import os
import sys

path = os.environ['FAKE_DRIVES_STATE']
state = json.load(open(path))


def save():
    with open(path + '.new', 'w') as f:
        json.dump(state, f)
    os.replace(path + '.new', path)


args = sys.argv[1:]
if args[:1] == ['monitor']:
    sys.exit(0)                                                      # (no monitor: the program asks every few seconds)
if '-J' in args:
    def part(name, label, mount, uuid):
        return {'name': name, 'path': '/dev/' + name, 'type': 'part', 'fstype': 'vfat', 'label': label, 'uuid': uuid, 'mountpoints': [mount] if mount else []}
    disks = [{'name': 'sda', 'path': '/dev/sda', 'type': 'disk', 'tran': 'sata', 'model': 'System disk', 'rm': False, 'hotplug': False,
              'children': [part('sda1', None, '/', 'AAAA')]},
             {'name': 'sdb', 'path': '/dev/sdb', 'type': 'disk', 'tran': 'usb', 'model': 'Set up SSD', 'rm': False, 'hotplug': False,
              'children': [part('sdb1', 'DATA', '/disks/data', 'BBBB')]}]
    if state['stick']:
        disks.append({'name': 'sdc', 'path': '/dev/sdc', 'type': 'disk', 'tran': 'usb', 'model': 'Test Stick', 'rm': True, 'hotplug': True,
                      'children': [dict(part('sdc1', 'PHOTOS', '/media/t/PHOTOS' if state['mounted'] else None, 'CCCC'), size=16000000000)]})
    print(json.dumps({'blockdevices': disks}))
    sys.exit(0)
verb, dev = args[0], args[args.index('-b') + 1]
with open(os.environ['FAKE_DRIVES_LOG'], 'a') as f:
    f.write('%s %s\n' % (verb, dev))
if verb == 'mount':
    state['mounted'] = True
    save()
    print('Mounted %s at /media/t/PHOTOS.' % dev)
elif verb == 'unmount':
    if state.get('busy'):
        print('Error unmounting %s: target is busy' % dev)
        sys.exit(1)
    state['mounted'] = False
    save()
    print('Unmounted %s.' % dev)
elif verb == 'power-off':
    state['stick'] = False
    save()
