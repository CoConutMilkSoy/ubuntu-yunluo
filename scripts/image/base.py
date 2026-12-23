"""Check LFS payload and reject an incomplete or personalized desktop base."""
from pathlib import Path
import hashlib
import re
import sys

BASE = Path('runtime/base/ubuntu-26.04-gnome50-arm64.tar.zst')


def check(base=BASE):
    if not base.is_file():
        raise SystemExit(f'Missing GNOME base: {base}. Fetch the published Git LFS object first.')
    with base.open('rb') as f:
        if f.read(96).startswith(b'version https://git-lfs.github.com/spec/v1'):
            raise SystemExit('Git LFS pointer only: run git lfs pull')
        f.seek(0)
        digest = hashlib.file_digest(f, 'sha256').hexdigest()
    checksum = base.with_name('SHA256SUMS')
    if not checksum.is_file() or checksum.read_text().strip() != f'{digest}  {base.name}':
        raise SystemExit('Missing or mismatched GNOME base checksum')


def validate(root):
    if 'VERSION_ID="26.04"' not in (root/'usr/lib/os-release').read_text():
        raise SystemExit('Expected Ubuntu 26.04')
    packages = {}
    for row in (root/'var/lib/dpkg/status').read_text().split('\n\n'):
        fields = dict(line.split(': ',1) for line in row.splitlines() if ': ' in line and not line.startswith(' '))
        if fields.get('Status') == 'install ok installed':
            packages[fields['Package']] = fields
    required = 'gnome-shell gdm3 gnome-session gnome-control-center network-manager bluez ibus-libpinyin libgl1-mesa-dri alsa-ucm-conf iio-sensor-proxy python3-dbus python3-gi'.split()
    missing = [p for p in required if p not in packages]
    if missing:
        raise SystemExit('Incomplete desktop base: '+', '.join(missing))
    shell = packages['gnome-shell']
    if shell['Architecture'] != 'arm64' or not re.match(r'^(?:\d+:)?50\.',shell['Version']):
        raise SystemExit('Expected GNOME Shell 50 arm64')
    if packages['gnome-control-center']['Version'] not in ('1:50.3-0ubuntu0.3+yunluo1', '1:50.3-0ubuntu0.3+yunluo2'):
        raise SystemExit('Expected patched GNOME Control Center')
    for name in ('usr/bin/gnome-shell','usr/sbin/gdm3','usr/lib/systemd/systemd'):
        f=root/name
        if f.is_symlink() or not f.is_file() or not f.stat().st_mode & 0o111:
            raise SystemExit('Missing executable: '+name)
        with f.open('rb') as fd:
            header=fd.read(20)
        if header[:4]!=b'\x7fELF' or header[18:20]!=b'\xb7\x00':
            raise SystemExit('Not AArch64 ELF: '+name)
    for pat in ('etc/ssh/ssh_host_*','etc/NetworkManager/system-connections/*','home/*','root/.ssh/*','var/lib/bluetooth/*'):
        if any(root.glob(pat)):
            raise SystemExit('Unexpected local state: '+pat)
    machine=root/'etc/machine-id'
    if machine.exists() and machine.read_text().strip():
        raise SystemExit('Base has machine-id')
    for row in (root/'etc/shadow').read_text().splitlines():
        if not row.split(':')[1].startswith(('!', '*')):
            raise SystemExit('Base must have locked accounts')
    if not any(line.startswith('gdm:') for line in (root/'etc/passwd').read_text().splitlines()):
        raise SystemExit('GDM account not provisioned')
    print('Desktop base: Ubuntu 26.04, GNOME',shell['Version'],shell['Architecture'])


if __name__=='__main__':
    if sys.argv[1:] == ['check']:check()
    elif len(sys.argv)==3 and sys.argv[1]=='validate':validate(Path(sys.argv[2]))
    else:raise SystemExit('usage: base.py check | validate ROOT')
