#!/usr/bin/env python3
"""Stand-ins for the programs mellagui-server's root helper runs, told apart by the name they are called by (links in a folder that
$MELLAGUI_HELPER_BIN names). Every call is appended to $FAKE_HELPER_LOG.

  systemctl ...            exit 0 (1 with a message while the file $MELLAGUI_HELPER_ROOT/fail-systemctl exists)
  sshd -t                  refuses a drop-in file with the word BROKEN in it
  sshd -T                  port 22, password logins on, root with a key only
  apache2ctl configtest    refuses an apache2.conf with the word BROKEN in it
  useradd / userdel / groupadd / groupdel / gpasswd    edit $MELLAGUI_HELPER_ROOT/etc/passwd and etc/group the way the real ones do
  chpasswd                 puts "NAME PASSWORD" lines into $MELLAGUI_HELPER_ROOT/passwords (the log has the name only)
"""
import os, sys

name, args = os.path.basename(sys.argv[0]), sys.argv[1:]
root = os.environ.get('MELLAGUI_HELPER_ROOT', '')
if os.environ.get('FAKE_HELPER_LOG'):
    with open(os.environ['FAKE_HELPER_LOG'], 'a') as f:
        f.write('%s %s\n' % (name, ' '.join(args)))


def text(path):
    try:
        with open(root + path) as f:
            return f.read()
    except FileNotFoundError:
        return ''


if name == 'systemctl' and os.path.exists(root + '/fail-systemctl'):
    print('Job for the unit failed.')
    sys.exit(1)
if name == 'sshd' and args == ['-t'] and 'BROKEN' in text('/etc/ssh/sshd_config.d/00-mellagui.conf'):
    print('00-mellagui.conf line 2: Bad configuration option')
    sys.exit(255)
if name == 'sshd' and args == ['-T']:
    print('port 22\naddressfamily any\npasswordauthentication yes\npermitrootlogin without-password')
if name == 'apache2ctl' and 'BROKEN' in text('/etc/apache2/apache2.conf'):
    print('AH00526: Syntax error on line 2 of apache2.conf')
    sys.exit(1)


def lines(path):
    return [l for l in text(path).split('\n') if l]


def save(path, rows):
    with open(root + path, 'w') as f:
        f.write(''.join(l + '\n' for l in rows))


def free_id():
    ids = [int(l.split(':')[2]) for l in lines('/etc/passwd') + lines('/etc/group')]
    return max([999] + [i for i in ids if i < 60000]) + 1


if name == 'useradd':
    who, i = args[-1], free_id()
    full = args[args.index('-c') + 1]
    save('/etc/passwd', lines('/etc/passwd') + ['%s:x:%d:%d:%s,,,:/home/%s:%s' % (who, i, i, full, who, args[args.index('-s') + 1])])
    save('/etc/group', lines('/etc/group') + ['%s:x:%d:' % (who, i)])
if name == 'userdel':
    who = args[-1]
    save('/etc/passwd', [l for l in lines('/etc/passwd') if l.split(':')[0] != who])
    save('/etc/group', [l for l in lines('/etc/group') if l.split(':')[0] != who])
if name == 'groupadd':
    save('/etc/group', lines('/etc/group') + ['%s:x:%d:' % (args[-1], free_id())])
if name == 'groupdel':
    g = [l for l in lines('/etc/group') if l.split(':')[0] == args[-1]][0].split(':')[2]
    for l in lines('/etc/passwd'):
        if l.split(':')[3] == g:
            print('groupdel: cannot remove the primary group of user %s' % l.split(':')[0])
            sys.exit(8)
    save('/etc/group', [l for l in lines('/etc/group') if l.split(':')[0] != args[-1]])
if name == 'gpasswd':
    verb, who, grp = args
    rows = []
    for l in lines('/etc/group'):
        f = l.split(':')
        if f[0] == grp:
            m = [x for x in f[3].split(',') if x and x != who]
            f[3] = ','.join(m + [who] if verb == '-a' else m)
        rows.append(':'.join(f))
    save('/etc/group', rows)
if name == 'chpasswd':
    with open(root + '/passwords', 'a') as f:
        f.write(sys.stdin.readline().replace(':', ' ', 1))
sys.exit(0)
