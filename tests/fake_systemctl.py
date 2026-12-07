#!/usr/bin/env python3
"""A stand-in for systemctl and journalctl in the tests (mellagui-top): one script, told apart by the first word.

  list-units ...                     prints three services (the third is failed)
  [--user] [--no-ask-password] start|stop|restart|enable|disable UNIT     logged, exit 0 (or 1 with "Interactive authentication required." when
                                      FAKE_SYSTEMCTL_DENY is set)
  journalctl -u UNIT ...             prints a few lines (with the unit's name)
Every call is appended to $FAKE_SYSTEMCTL_LOG as one line of its arguments.
"""
import os, sys

args = sys.argv[1:]
log = os.environ.get('FAKE_SYSTEMCTL_LOG')
tool = os.path.basename(sys.argv[0])
if log:
    with open(log, 'a') as f:
        f.write('%s %s\n' % ('journalctl' if 'journal' in tool else 'systemctl', ' '.join(args)))

server = os.environ.get('FAKE_SYSTEMCTL_SERVER')                  # mellagui-server's tests: the services of a small server, a journal in JSON
UNITS = [('apache2.service', 'active', 'running', 'enabled', 'Web server'), ('mariadb.service', 'failed', 'failed', 'enabled', 'Database'),
         ('ssh.service', 'inactive', 'dead', 'disabled', 'Secure Shell server'), ('ssh.socket', 'active', 'listening', 'enabled', 'Secure Shell socket')]

if server and os.environ.get('FAKE_SYSTEMCTL_NET'):                 # (a machine with a network manager: the address form's tests)
    UNITS.append(('NetworkManager.service', 'active', 'running', 'enabled', 'Network Manager'))

if server and os.environ.get('FAKE_SYSTEMCTL_FW'):                  # (a machine with ufw: the firewall form's tests)
    UNITS.append(('ufw.service', 'active', 'exited', 'enabled', 'Firewall'))

if server and os.environ.get('FAKE_SYSTEMCTL_MAIL'):                # (a machine with Postfix: the mail queue)
    UNITS.append(('postfix.service', 'active', 'exited', 'enabled', 'Postfix Mail Transport Agent'))

if server and os.environ.get('FAKE_SYSTEMCTL_CTR'):                 # (a machine with Docker and LXD: the containers)
    UNITS.append(('docker.service', 'active', 'running', 'enabled', 'Docker Application Container Engine'))
    UNITS.append(('snap.lxd.daemon.service', 'active', 'running', 'enabled', 'LXD'))

if server and os.environ.get('FAKE_SYSTEMCTL_NFS'):                 # (a machine with an NFS server: the exports)
    UNITS.append(('nfs-server.service', 'active', 'exited', 'enabled', 'NFS server and services'))
if server and os.environ.get('FAKE_SYSTEMCTL_SMB'):                 # (a machine with Samba: the shared folders)
    UNITS.append(('smbd.service', 'active', 'running', 'enabled', 'Samba SMB Daemon'))

if server and os.environ.get('FAKE_SYSTEMCTL_FORMS'):               # (a machine with PHP, fail2ban, resolved and timesyncd: the services' forms)
    UNITS += [('php8.5-fpm.service', 'active', 'running', 'enabled', 'PHP'), ('fail2ban.service', 'active', 'running', 'enabled', 'Fail2Ban'),
              ('systemd-resolved.service', 'active', 'running', 'enabled', 'DNS'), ('systemd-timesyncd.service', 'active', 'running', 'enabled', 'NTP')]

if server and ('journal' in tool or os.environ.get('FAKE_AS_JOURNAL')) and 'json' in args:
    if 'err' not in args:
        print('{"__REALTIME_TIMESTAMP":"1796471828000000","PRIORITY":"6","SYSLOG_IDENTIFIER":"sshd","MESSAGE":"all is well"}')
    print('{"__REALTIME_TIMESTAMP":"1796471829000000","PRIORITY":"3","SYSLOG_IDENTIFIER":"apache2","MESSAGE":"it broke"}')
    if 'err' not in args:
        print('{"__REALTIME_TIMESTAMP":"1796471830000000","PRIORITY":"6","SYSLOG_IDENTIFIER":"long","MESSAGE":"%s"}' % ('a long line ' * 30))
    if os.environ.get('FAKE_JOURNAL_SECRET'):                       # (the assistant's tests: a line that names a stranger's address and a name)
        print('{"__REALTIME_TIMESTAMP":"1796471831000000","PRIORITY":"4","SYSLOG_IDENTIFIER":"sshd","MESSAGE":"Failed password for invalid user mallory from 203.0.113.9 port 4242 ssh2"}')
    sys.exit(0)

if 'journal' in tool or os.environ.get('FAKE_AS_JOURNAL'):
    unit = args[args.index('-u') + 1] if '-u' in args else '?'
    for i in range(1, 8):
        print('Nov 10 12:00:%02d fakehost %s[%d]: line %d of the journal' % (i, unit, 100 + i, i))
    print('Nov 10 12:00:09 fakehost %s[107]: failed to do something' % unit)
    sys.exit(0)

verbs = [a for a in args if not a.startswith('--')]
scope = 'user' if '--user' in args else 'system'
if server and verbs and verbs[0] == 'list-timers':                   # (the Schedule page: three timers, times counted from now)
    import json, time
    now = int(time.time() * 1000000)
    print(json.dumps([{'next': now + 3 * 3600 * 1000000, 'left': 0, 'last': now - 3600 * 1000000, 'passed': 0, 'unit': 'backup.timer', 'activates': 'backup.service'},
                      {'next': now + 40 * 1000000, 'left': 0, 'last': now - 600 * 1000000, 'passed': 0, 'unit': 'systemd-tmpfiles-clean.timer', 'activates': 'systemd-tmpfiles-clean.service'},
                      {'next': 0, 'left': 0, 'last': 0, 'passed': 0, 'unit': 'cleanup.timer', 'activates': 'cleanup.service'}]))
    sys.exit(0)
if server and verbs and verbs[0] == 'list-unit-files' and '--type=timer' in args:
    states = {'backup.timer': 'enabled', 'systemd-tmpfiles-clean.timer': 'static', 'cleanup.timer': 'disabled'}
    try:
        with open(os.environ.get('MELLAGUI_HELPER_ROOT', '') + '/timers-state') as f:
            for l in f.read().splitlines():
                n, st = l.split()
                states[n] = st
    except FileNotFoundError:
        pass
    for n, st in states.items():
        print('%s %s %s' % (n, st, 'enabled' if st == 'enabled' else '-'))
    sys.exit(0)
if server and verbs and verbs[0] == 'list-units':
    for name, active, sub, file, desc in UNITS:
        print('%s loaded %s %s %s' % (name, active, sub, desc))
    sys.exit(0)
if verbs and verbs[0] == 'list-unit-files':
    for name, active, sub, file, desc in UNITS if server else []:
        print('%s %s enabled' % (name, file))
    sys.exit(0)
if verbs and verbs[0] == 'show':
    print('Id=%s\nActiveState=active\nSubState=running\nMainPID=42\nUnitFileState=enabled' % verbs[1])
    sys.exit(0)
if verbs and verbs[0] == 'list-units':
    print('alpha-%s.service        loaded active   running Alpha daemon' % scope)
    print('beta-%s.service         loaded inactive dead    Beta job' % scope)
    print('gamma-%s.service        loaded failed   failed  Gamma that broke' % scope)
    sys.exit(0)
if verbs and verbs[0] in ('start', 'stop', 'restart', 'enable', 'disable'):
    if os.environ.get('FAKE_SYSTEMCTL_DENY'):
        print('Failed to %s %s: Interactive authentication required.' % (verbs[0], verbs[1]))
        sys.exit(1)
    sys.exit(0)
print('unknown command', args)
sys.exit(2)
