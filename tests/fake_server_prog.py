#!/usr/bin/env python3
"""Stand-ins for the programs mellagui-server's root helper runs, told apart by the name they are called by (links in a folder that
$MELLAGUI_HELPER_BIN names). Every call is appended to $FAKE_HELPER_LOG.

  systemctl enable|disable X.timer     also appends "X.timer enabled|disabled" to $root/timers-state (tests/fake_systemctl.py's list-unit-files reads it)
  systemctl ...            exit 0 (1 with a message while the file $MELLAGUI_HELPER_ROOT/fail-systemctl exists)
  sshd -t                  refuses a drop-in file with the word BROKEN in it
  sshd -T                  port 22 (or $FAKE_SSHD_PORTS: "22,22222"), password logins on, root with a key only
  apache2ctl configtest    refuses an apache2.conf with the word BROKEN in it
  useradd / userdel / groupadd / groupdel / gpasswd    edit $MELLAGUI_HELPER_ROOT/etc/passwd and etc/group the way the real ones do
  ufw ...                  a firewall in $MELLAGUI_HELPER_ROOT/etc/ufw/{ufw.conf,user.rules} and etc/default/ufw: status numbered, --force enable|disable,
                           default POLICY DIR, [--force] [delete] VERB [proto P] from SRC to any port PORT, --force delete N (a rule for "any" has a v6 twin row)
  a2ensite / a2dissite / a2enmod / a2dismod -q NAME    link or unlink NAME.conf (.load) of sites-available (mods-available) in sites-enabled (mods-enabled);
                           apache2ctl configtest also refuses an enabled site that has the word BROKEN in it
  apt-get                  -s upgrade: lists $root/var/lib/fakeapt/upgradable ("name|old|new|suite" a line; kept-back names in .../kept); update / upgrade /
                           dist-upgrade / autoremove: take FAKE_APT_SLEEP seconds (0.6), print what they do, an upgrade empties the list; update fails when
                           $root/fail-apt is there
  testparm -s              refuses an smb.conf with the word broken in it (any case)
  pdbedit -L               the names of $MELLAGUI_HELPER_ROOT/samba-users ("name:uid:Full name" lines, as the real one)
  smbpasswd -a -s NAME     reads the password twice; adds NAME to samba-users and puts "NAME PASSWORD" into smbpasswords; -x NAME takes it out
  smartctl -t short DEV    starts a self test (the file $root/selftest-DEV; -l selftest then says "in progress")
  smartctl -H -A -i [-l selftest] DEV    sda: an ATA disk that is fine; sdb: FAILED with reallocated sectors; $FAKE_SMARTCTL_NONE = no SMART at all
  findmnt -rn -o TARGET -S DEV | -o SOURCE -M DIR     where a device is mounted (the system's own: sda1 /boot/efi, sda2 / and /var/snap; the rest $root/lsblk-mounts "name dir")
  findmnt --verify         refuses an etc/fstab with the word BROKEN in it (or while the file $root/fail-findmnt exists)
  mount DEV DIR / umount DEV    add / take away a line of $root/lsblk-mounts
  exportfs -ra             refuses an etc/exports with the word BROKEN in it (or while $root/fail-exportfs exists)
  docker ps / lxc list     the containers of $root/docker-state ("NAME IMAGE STATE") and $root/lxd-state ("NAME TYPE STATE ADDRESS"), a default pair each;
                           docker fails while $root/fail-docker exists; docker|lxc start|stop|restart NAME change the state
  blkid -o value -s TYPE DEV    the file system of $root/blkid-DEV (sdb1: ext4); mkfs.ext4|xfs|vfat ... DEV    logged, makes $root/formatted-DEV
  postqueue -j / -f, postsuper -d ID    Postfix's queue: $root/mailq (JSON lines, two letters to begin with); -d takes one out
  chpasswd                 puts "NAME PASSWORD" lines into $MELLAGUI_HELPER_ROOT/passwords (the log has the name only)
"""
import os, sys

name, args = os.path.basename(sys.argv[0]), sys.argv[1:]
root = os.environ.get('MELLAGUI_HELPER_ROOT', '')
if os.environ.get('FAKE_HELPER_LOG') and not (name == 'apt-get' and '-s' in args):                  # (the window's own look at what waits is not the helper's)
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
if name == 'systemctl' and args[:1] in (['enable'], ['disable']) and args[-1].endswith('.timer'):      # (the Schedule page: the state the stand-in list-unit-files tells)
    with open(root + '/timers-state', 'a') as f:
        f.write('%s %sd\n' % (args[-1], args[0]))
if name == 'sshd' and args == ['-t'] and 'BROKEN' in text('/etc/ssh/sshd_config.d/00-mellagui.conf'):
    print('00-mellagui.conf line 2: Bad configuration option')
    sys.exit(255)
if name == 'sshd' and args == ['-T']:
    print('\n'.join('port ' + p for p in os.environ.get('FAKE_SSHD_PORTS', '22').split(',')) + '\naddressfamily any\npasswordauthentication yes\npermitrootlogin without-password')
if name == 'apt-get':
    import time
    state = root + '/var/lib/fakeapt'
    pkgs = [l.split('|') for l in text('/var/lib/fakeapt/upgradable').splitlines() if l.strip()]
    kept = text('/var/lib/fakeapt/kept').split()
    verb = [a for a in args if not a.startswith('-') and '=' not in a and a != 'Dpkg::Options::'][-1:] or ['']
    verb = verb[0]
    if '-s' in args:
        print('Reading package lists...\nBuilding dependency tree...\nReading state information...')
        if kept:
            print('The following packages have been kept back:\n  ' + ' '.join(kept))
        for n, old, new, suite in pkgs:
            print('Inst %s [%s] (%s %s [amd64])' % (n, old, new, suite))
        print('%d upgraded, 0 newly installed, 0 to remove and %d not upgraded.' % (len(pkgs), len(kept)))
        sys.exit(0)
    if verb == 'update' and os.path.exists(root + '/fail-apt'):
        print('E: Could not resolve archive.example.org')
        sys.exit(100)
    time.sleep(float(os.environ.get('FAKE_APT_SLEEP', '0.6')))
    if verb == 'update':
        print('Hit:1 http://archive.example.org stable InRelease\nReading package lists...')
    elif verb in ('upgrade', 'dist-upgrade'):
        for n, old, new, suite in pkgs:
            print('Unpacking %s (%s) over (%s) ...' % (n, new, old))
        print('%d upgraded.' % len(pkgs))
        os.makedirs(state, exist_ok=True)
        open(state + '/upgradable', 'w').close()
    elif verb == 'autoremove':
        print('Removing oldpackage (1.0) ...')
    sys.exit(0)
if name in ('a2ensite', 'a2dissite', 'a2enmod', 'a2dismod'):
    site, on = name in ('a2ensite', 'a2dissite'), name in ('a2ensite', 'a2enmod')
    n = [a for a in args if not a.startswith('-')][0]
    src = '%s/etc/apache2/%s-available/%s.%s' % (root, 'sites' if site else 'mods', n, 'conf' if site else 'load')
    dst = '%s/etc/apache2/%s-enabled/%s.%s' % (root, 'sites' if site else 'mods', n, 'conf' if site else 'load')
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if on and not os.path.exists(dst):
        os.symlink(src, dst)
    if not on and os.path.lexists(dst):
        os.remove(dst)
    sys.exit(0)
if name == 'apache2ctl' and os.path.isdir(root + '/etc/apache2/sites-enabled'):
    for f in os.listdir(root + '/etc/apache2/sites-enabled'):
        if 'BROKEN' in text('/etc/apache2/sites-enabled/' + f):
            print('AH00526: Syntax error in %s' % f)
            sys.exit(1)
if name == 'testparm' and 'broken' in text('/etc/samba/smb.conf').lower():
    print('Unknown parameter encountered: "broken"')
    sys.exit(1)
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
if name == 'pdbedit' and args == ['-L']:
    for l in text('/samba-users').splitlines():
        if l.strip():
            print('%s:1001:%s' % (l.strip(), l.strip()))
if name == 'smbpasswd' and args[:1] == ['-a']:
    who = args[-1]
    one, two = sys.stdin.readline().rstrip('\n'), sys.stdin.readline().rstrip('\n')
    if one != two:
        print('Mismatch - password unchanged.')
        sys.exit(1)
    have = [l for l in text('/samba-users').splitlines() if l.strip() and l.strip() != who]
    with open(root + '/samba-users', 'w') as f:
        f.write('\n'.join(have + [who]) + '\n')
    with open(root + '/smbpasswords', 'a') as f:
        f.write('%s %s\n' % (who, one))
if name == 'smbpasswd' and args[:1] == ['-x']:
    keep = ''.join(l + '\n' for l in text('/samba-users').splitlines() if l.strip() and l.strip() != args[-1])
    with open(root + '/samba-users', 'w') as f:
        f.write(keep)
if name == 'smartctl':
    dev = args[-1]
    if os.environ.get('FAKE_SMARTCTL_NONE'):
        print('Smartctl open device: %s failed: INQUIRY failed' % dev)
        sys.exit(2)
    bad = dev.endswith('sdb')
    if args[:2] == ['-t', 'short']:                                                # a short self test: it is "in progress" in the log from now on
        open(root + '/selftest-' + os.path.basename(dev), 'w').close()
        print('smartctl 7.4\nSending command: "Execute SMART Short self-test routine immediately in off-line mode".\nTesting has begun.\nPlease wait 2 minutes for test to complete.')
        sys.exit(0)
    print('smartctl 7.4\n=== START OF INFORMATION SECTION ===\nDevice Model:     %s\nSerial Number:    SECRET123' % ('WDC WD40EFRX' if bad else 'Samsung SSD 860'))
    print('=== START OF READ SMART DATA SECTION ===\nSMART overall-health self-assessment test result: %s' % ('FAILED!' if bad else 'PASSED'))
    print('SMART Attributes Data Structure revision number: 16\nVendor Specific SMART Attributes with Thresholds:')
    print('ID# ATTRIBUTE_NAME          FLAG     VALUE WORST THRESH TYPE      UPDATED  WHEN_FAILED RAW_VALUE')
    print('  5 Reallocated_Sector_Ct   0x0033   %s   100   010    Pre-fail  Always       -       %s' % ('080' if bad else '100', '88' if bad else '0'))
    print('  9 Power_On_Hours          0x0032   097   097   000    Old_age   Always       -       12,345'.replace(',', ''))
    print('194 Temperature_Celsius     0x0022   066   050   000    Old_age   Always       -       34 (Min/Max 20/45)')
    print('197 Current_Pending_Sector  0x0032   100   100   000    Old_age   Always       -       %s' % ('3' if bad else '0'))
    if '-l' in args:                                                               # the self-test log: sda has a good one (or the one that was started), sdb none
        print('SMART Self-test log structure revision number 1\nNum  Test_Description    Status                  Remaining  LifeTime(hours)  LBA_of_first_error')
        if bad:
            print('No self-tests have been logged.  [To run self-tests, use: smartctl -t]')
        elif os.path.exists(root + '/selftest-' + os.path.basename(dev)):
            print('# 1  Short offline       Self-test routine in progress 90%     12345         -')
        else:
            print('# 1  Short offline       Completed without error       00%     12000         -')
    sys.exit(8 if bad else 0)
STATIC = {'sda1': ['/boot/efi'], 'sda2': ['/', '/var/snap']}


def mount_table():
    m = {k: list(v) for k, v in STATIC.items()}
    for l in text('/lsblk-mounts').splitlines():
        if l.strip():
            n, d = l.split(' ', 1)
            m.setdefault(n, []).append(d)
    return m


if name == 'findmnt' and args == ['--verify']:
    if 'BROKEN' in text('/etc/fstab') or os.path.exists(root + '/fail-findmnt'):
        print('/mnt/x\n   [E] unreachable source')
        sys.exit(1)
if name == 'findmnt' and '-S' in args:
    for d in mount_table().get(args[args.index('-S') + 1].replace('/dev/', ''), []):
        print(d)
if name == 'findmnt' and '-M' in args:
    where = args[args.index('-M') + 1]
    for n, ds in mount_table().items():
        if where in ds:
            print('/dev/' + n)
if name == 'mount':
    with open(root + '/lsblk-mounts', 'a') as f:
        f.write('%s %s\n' % (args[0].replace('/dev/', ''), args[1]))
if name == 'umount':
    who = args[0].replace('/dev/', '')
    keep = [l for l in text('/lsblk-mounts').splitlines() if l.split(' ')[0] != who]
    with open(root + '/lsblk-mounts', 'w') as f:
        f.write(''.join(l + '\n' for l in keep))
if name == 'exportfs' and ('BROKEN' in text('/etc/exports') or os.path.exists(root + '/fail-exportfs')):
    print('exportfs: /etc/exports [2]: Invalid option')
    sys.exit(1)
CTR_DEFAULT = {'docker': 'web nginx:1.27 running\ndb postgres:16 exited\n', 'lxc': 'dev container running 10.10.0.5\nbox virtual-machine stopped -\n'}


def ctr_rows(prog):
    """The containers of the stand-in docker / lxc: $root/docker-state ("NAME IMAGE STATE") and $root/lxd-state ("NAME TYPE STATE ADDRESS")."""
    path = root + ('/docker-state' if prog == 'docker' else '/lxd-state')
    if not os.path.exists(path):
        with open(path, 'w') as f:
            f.write(CTR_DEFAULT[prog])
    with open(path) as f:
        return path, [l.split() for l in f.read().splitlines() if l.strip()]


if name in ('docker', 'lxc'):
    path, rows = ctr_rows(name)
    if name == 'docker' and os.path.exists(root + '/fail-docker'):
        print('Cannot connect to the Docker daemon at unix:///var/run/docker.sock. Is the docker daemon running?')
        sys.exit(1)
    if args[:1] == ['ps'] or args[:1] == ['list']:
        import json
        if name == 'docker':
            for n, image, state in rows:
                print(json.dumps({'Names': n + (',extra' if n == 'web' else ''), 'Image': image, 'State': state, 'Ports': '0.0.0.0:8080->80/tcp' if n == 'web' else '',
                                  'Status': 'Up 2 hours' if state == 'running' else 'Exited (0) 3 days ago'}))
        else:
            out = []
            for n, kind, state, addr in rows:
                o = {'name': n, 'type': kind, 'status': state.capitalize(), 'config': {'image.description': 'Ubuntu 24.04 LTS'}, 'state': None}
                if state == 'running':
                    o['state'] = {'network': {'lo': {'addresses': [{'family': 'inet', 'address': '127.0.0.1', 'scope': 'local'}]},
                                              'eth0': {'addresses': [{'family': 'inet6', 'address': 'fd42::1', 'scope': 'global'}, {'family': 'inet', 'address': addr, 'scope': 'global'}]}}}
                out.append(o)
            print(json.dumps(out))
        sys.exit(0)
    if name == 'docker' and (args[:1] == ['images'] or args[:1] == ['rmi'] or args[:2] == ['volume', 'ls'] or args[:2] == ['volume', 'rm']):
        import json
        ipath, vpath = root + '/docker-images', root + '/docker-volumes'
        for p, default in ((ipath, 'a1b2c3d4e5f6 nginx 1.27 187MB\n0f9e8d7c6b5a postgres 16 432MB\n123456789abc <none> <none> 55MB\n'), (vpath, 'pgdata local\nolddata local\n')):
            if not os.path.exists(p):
                with open(p, 'w') as f:
                    f.write(default)
        imgs = [l.split() for l in open(ipath).read().splitlines() if l.strip()]
        vols = [l.split() for l in open(vpath).read().splitlines() if l.strip()]
        if args[0] == 'images':
            for i, r, t, sz in imgs:
                print(json.dumps({'ID': i, 'Repository': r, 'Tag': t, 'Size': sz, 'CreatedSince': '3 weeks ago'}))
        elif args[:2] == ['volume', 'ls']:
            for n, d in vols:
                print(json.dumps({'Name': n, 'Driver': d, 'Scope': 'local'}))
        elif args[0] == 'rmi':
            if args[-1] == 'a1b2c3d4e5f6':
                print('Error response from daemon: conflict: unable to delete a1b2c3d4e5f6 (cannot be forced) - image is being used by running container 4f5e6d7c8b9a')
                sys.exit(1)
            if args[-1] not in [r[0] for r in imgs]:
                print('Error response from daemon: No such image: %s' % args[-1])
                sys.exit(1)
            with open(ipath, 'w') as f:
                f.write(''.join(' '.join(r) + '\n' for r in imgs if r[0] != args[-1]))
            print('Deleted: sha256:' + args[-1])
        else:
            if args[-1] == 'pgdata':
                print('Error response from daemon: remove pgdata: volume is in use - [4f5e6d7c8b9a]')
                sys.exit(1)
            with open(vpath, 'w') as f:
                f.write(''.join(' '.join(r) + '\n' for r in vols if r[0] != args[-1]))
            print(args[-1])
        sys.exit(0)
    verb, target = args[0], (args[1] if args[0] == 'info' else args[-1])
    hit = [r for r in rows if r[0] == target]
    if verb in ('logs', 'info') and hit:
        for i in range(1, 4):
            print('%s line %d of %s' % ('log' if name == 'docker' else 'lxc', i, target))
        sys.exit(0)
    if verb in ('rm', 'delete') and hit:
        if hit[0][2] == 'running':
            print('Error response from daemon: cannot remove a running container' if name == 'docker' else 'Error: The instance is running. Use --force to delete')
            sys.exit(1)
        with open(path, 'w') as f:
            for r in rows:
                if r[0] != target:
                    f.write(' '.join(r) + '\n')
        print(target)
        sys.exit(0)
    if verb in ('start', 'stop', 'restart', 'logs', 'info', 'rm', 'delete') and not hit:
        print('Error response from daemon: No such container: %s' % target)
        sys.exit(1)
    if verb in ('start', 'stop', 'restart'):
        hit[0][2 if name == 'docker' else 2] = 'exited' if (verb == 'stop' and name == 'docker') else 'stopped' if verb == 'stop' else 'running'
        with open(path, 'w') as f:
            for r in rows:
                f.write(' '.join(r) + '\n')
        print(target)
    sys.exit(0)
if name == 'blkid':                                                                # the file system a device has now: $root/blkid-DEV, else ext4 for sdb1 and nothing for the rest
    dev = os.path.basename(args[-1])
    got = text('/blkid-' + dev).strip() or ('ext4' if dev == 'sdb1' else '')
    if got:
        print(got)
    sys.exit(0 if got else 2)
if name.startswith('mkfs.'):
    print('Creating filesystem on %s' % args[-1])
    open(root + '/formatted-' + os.path.basename(args[-1]), 'w').write(name + '\n')
    sys.exit(0)
if name == 'sfdisk':                                                               # the third disk's table: $root/table-sdc ("label: gpt" when it has one) and its partitions in $root/lsblk-sdc ("sdc1 SIZE")
    dev = [a for a in args if a.startswith('/dev/')]
    disk = os.path.basename(dev[0]) if dev else ''
    state, parts = root + '/table-' + disk, root + '/lsblk-' + disk
    if os.path.exists(root + '/fail-sfdisk'):
        print('sfdisk: failed to write the table')
        sys.exit(1)
    plist = [l.split() for l in text('/lsblk-' + disk).splitlines() if len(l.split()) == 2 and l.split()[0].startswith(disk)]

    def put(ps):
        with open(parts, 'w') as f:
            f.write(''.join('%s %s\n' % (n, sz) for n, sz in ps))
        for n, _ in ps:
            os.makedirs(root + '/sys/block/%s/%s' % (disk, n), exist_ok=True)
            os.makedirs(root + '/sys/class/block/' + n, exist_ok=True)
            with open(root + '/sys/class/block/%s/partition' % n, 'w') as f:
                f.write(n[len(disk):].lstrip('p') + '\n')
    if args[:1] == ['-d']:
        if not os.path.exists(state):
            print('sfdisk: %s: does not contain a recognized partition table' % dev[0])
            sys.exit(1)
        print('label: gpt\ndevice: %s\nunit: sectors\n' % dev[0])
        sys.exit(0)
    if args[:1] == ['--delete']:
        nr = args[-1]
        keep = [(n, sz) for n, sz in plist if n != disk + nr]
        if len(keep) == len(plist):
            print('sfdisk: partition %s does not exist' % nr)
            sys.exit(1)
        put(keep)
        sys.exit(0)
    given = sys.stdin.read()
    if args[:1] == ['--append']:
        if not os.path.exists(state):
            print('sfdisk: no table')
            sys.exit(1)
        sz = given.strip().lstrip(',').strip()
        size = {'M': 1 << 20, 'G': 1 << 30, 'T': 1 << 40}[sz[-1]] * int(sz[:-1]) if sz else 7000000000
        put(plist + [('%s%d' % (disk, max([int(n[len(disk):]) for n, _ in plist] or [0]) + 1), size)])
        print('Created a new partition.\nThe partition table has been altered.')
        sys.exit(0)
    if given.strip() == 'label: gpt':
        open(state, 'w').write('label: gpt\n')
        put([])
        print('The partition table has been altered.')
        sys.exit(0)
    print('sfdisk: usage error: %r' % given)
    sys.exit(1)
if name == 'crontab':                                                              # crontab -u USER - : the text on the input becomes the person's crontab ($root/var/spool/cron/crontabs/USER)
    if args[:1] == ['-u'] and args[2:] == ['-'] and os.path.exists(root + '/fail-crontab'):
        print('"-":3: bad minute\nerrors in crontab file, can\'t install.')
        sys.exit(1)
    if args[:1] == ['-u'] and args[2:] == ['-']:
        with open(root + '/var/spool/cron/crontabs/' + args[1], 'w') as f:
            f.write(sys.stdin.read())
        sys.exit(0)
    print('crontab: usage error')
    sys.exit(1)
if name in ('postqueue', 'postsuper'):
    import json, time
    qpath = root + '/mailq'
    if not os.path.exists(qpath):                                                  # two letters that wait: one deferred with a reason, one fresh
        now = int(time.time())
        with open(qpath, 'w') as f:
            f.write(json.dumps({'queue_name': 'deferred', 'queue_id': '4F1A2B3C4D', 'arrival_time': now - 7200, 'message_count': 1, 'message_size': 2048, 'forced_expire': False,
                                'sender': 'ada@example.org', 'recipients': [{'address': 'bob@far.example', 'delay_reason': 'connect to far.example[203.0.113.7]:25: Connection timed out'}, {'address': 'cy@far.example', 'delay_reason': 'x'}]}) + '\n')
            f.write(json.dumps({'queue_name': 'active', 'queue_id': '9Z8Y7X6W5V', 'arrival_time': now - 30, 'message_count': 1, 'message_size': 512, 'forced_expire': False,
                                'sender': '', 'recipients': [{'address': 'root@localhost'}]}) + '\n')
    lines = [l for l in open(qpath).read().splitlines() if l.strip()]
    if name == 'postqueue' and args == ['-j']:
        print('\n'.join(lines))
        sys.exit(0)
    if name == 'postqueue' and args == ['-f']:
        sys.exit(0)
    if name == 'postsuper' and args[:1] == ['-d']:
        keep = [l for l in lines if json.loads(l)['queue_id'] != args[1]]
        if len(keep) == len(lines):
            print('postsuper: Error: %s: No such queue file' % args[1])
            sys.exit(1)
        open(qpath, 'w').write(''.join(l + '\n' for l in keep))
        print('postsuper: %s: removed\npostsuper: Deleted: 1 message' % args[1])
        sys.exit(0)
if name == 'chpasswd':
    with open(root + '/passwords', 'a') as f:
        f.write(sys.stdin.readline().replace(':', ' ', 1))
sys.exit(0)
