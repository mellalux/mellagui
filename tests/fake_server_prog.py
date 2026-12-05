#!/usr/bin/env python3
"""Stand-ins for the programs mellagui-server's root helper runs, told apart by the name they are called by (links in a folder that
$MELLAGUI_HELPER_BIN names). Every call is appended to $FAKE_HELPER_LOG.

  systemctl ...            exit 0 (1 with a message while the file $MELLAGUI_HELPER_ROOT/fail-systemctl exists)
  sshd -t                  refuses a drop-in file with the word BROKEN in it
  sshd -T                  port 22, password logins on, root with a key only
  apache2ctl configtest    refuses an apache2.conf with the word BROKEN in it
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
sys.exit(0)
