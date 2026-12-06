#!/usr/bin/env python3
"""Stand-ins for the programs mellagui-server's root helper runs, told apart by the name they are called by (links in a folder that
$MELLAGUI_HELPER_BIN names). Every call is appended to $FAKE_HELPER_LOG.

  systemctl ...            exit 0 (1 with a message while the file $MELLAGUI_HELPER_ROOT/fail-systemctl exists)
  sshd -t                  refuses a drop-in file with the word BROKEN in it
  sshd -T                  port 22, password logins on, root with a key only
  apache2ctl configtest    refuses an apache2.conf with the word BROKEN in it
  useradd / userdel / groupadd / groupdel / gpasswd    edit $MELLAGUI_HELPER_ROOT/etc/passwd and etc/group the way the real ones do
  ufw ...                  a firewall in $MELLAGUI_HELPER_ROOT/etc/ufw/{ufw.conf,user.rules} and etc/default/ufw: status numbered, --force enable|disable,
                           default POLICY DIR, [--force] [delete] VERB [proto P] from SRC to any port PORT, --force delete N (a rule for "any" has a v6 twin row)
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



def ufw_rules():
    out = []
    for l in lines('/etc/ufw/user.rules'):
        f = l.split()
        out.append({'verb': f[0], 'proto': f[1], 'src': f[2], 'port': f[3], 'mask': f[4]})
    return out


def ufw_save(rules):
    save('/etc/ufw/user.rules', ['%s %s %s %s %s' % (r['verb'], r['proto'], r['src'], r['port'], r['mask']) for r in rules if r['mask']])


def ufw_rows(rules):
    rows = []
    for r in rules:
        if '4' in r['mask']:
            rows.append((r, '4'))
    for r in rules:
        if '6' in r['mask'] and r['src'] == 'any':
            rows.append((r, '6'))
    return rows


if name == 'ufw':
    a = [x for x in args if x != '--force']
    if not os.path.exists(root + '/etc/ufw'):
        os.makedirs(root + '/etc/ufw')
    if a[:2] == ['status', 'numbered']:
        on = 'ENABLED=yes' in text('/etc/ufw/ufw.conf')
        print('Status: active' if on else 'Status: inactive')
        if on:
            print('\n     To                         Action      From\n     --                         ------      ----')
            for i, (r, fam) in enumerate(ufw_rows(ufw_rules()), 1):
                to = r['port'] + ('' if r['proto'] == 'any' else '/' + r['proto']) + (' (v6)' if fam == '6' else '')
                frm = ('Anywhere' if r['src'] == 'any' else r['src']) + (' (v6)' if fam == '6' else '')
                print('[%2d] %-26s %-11s %s' % (i, to, r['verb'].upper() + ' IN', frm))
    elif a in (['enable'], ['disable']):
        save('/etc/ufw/ufw.conf', ['ENABLED=' + ('yes' if a[0] == 'enable' else 'no')])
    elif a[0] == 'default':
        pol = {'deny': 'DROP', 'allow': 'ACCEPT', 'reject': 'REJECT'}[a[1]]
        key = 'DEFAULT_INPUT_POLICY' if a[2] == 'incoming' else 'DEFAULT_OUTPUT_POLICY'
        rows = [l for l in lines('/etc/default/ufw') if not l.startswith(key)]
        save('/etc/default/ufw', rows + ['%s="%s"' % (key, pol)])
    elif a[0] == 'delete' and len(a) == 2 and a[1].isdigit():
        rows = ufw_rows(ufw_rules())
        if not 1 <= int(a[1]) <= len(rows):
            print('ERROR: Could not find rule \'%s\'' % a[1])
            sys.exit(1)
        r, fam = rows[int(a[1]) - 1]
        r['mask'] = r['mask'].replace(fam, '')
        rules = []
        seen = set()
        for x in ufw_rules():
            if (x['verb'], x['proto'], x['src'], x['port']) == (r['verb'], r['proto'], r['src'], r['port']):
                x['mask'] = r['mask']
            rules.append(x)
        ufw_save(rules)
    else:
        delete = a[0] == 'delete'
        if delete:
            a = a[1:]
        verb, a = a[0], a[1:]
        proto = 'any'
        if a[0] == 'proto':
            proto, a = a[1], a[2:]
        src, port = a[1], a[-1]
        rules = ufw_rules()
        key = (verb, proto, src, port)
        have = [r for r in rules if (r['verb'], r['proto'], r['src'], r['port']) == key]
        if delete and not have:
            print('Could not delete non-existent rule')
            sys.exit(0)
        if delete:
            rules = [r for r in rules if r not in have]
        elif not have:
            rules.append({'verb': verb, 'proto': proto, 'src': src, 'port': port, 'mask': '46'})
        ufw_save(rules)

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
