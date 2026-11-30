#!/usr/bin/env python3
"""Synthetic NetworkManager and temporary-image regression checks."""
import json
import os
from pathlib import Path
import subprocess
import tempfile


def ok(name):
    print('PASS:', name, flush=True)


STUB = '''#!/usr/bin/env python3
import json,os,pathlib,sys
name=pathlib.Path(sys.argv[0]).name
args=sys.argv[1:]
with open(os.environ['AUDIT_LOG'],'a') as f:
 f.write(json.dumps([name,*args])+'\\n')
if name=='nmcli':
 if 'status' in args:
  if os.environ.get('LC_ALL') != 'C': sys.exit(5)
  print('enp0:ethernet:connected\\nwlp2:wifi:disconnected\\nwlp3:wifi:connected\\nwg0:wireguard:connected (externally)')
 elif 'UUID,TYPE,NAME' in args:
  if os.environ.get('NM_LARGE_LIST'):
   print('\\n'.join(f'profile-{i}:802-11-wireless:Saved {i}' for i in range(1000)))
  else:
   print('test-profile-uuid:802-11-wireless:Current\\nsaved-wifi:802-11-wireless:Saved profile\\nwired:802-3-ethernet:Wired')
 elif 'connection.uuid,802-11-wireless.ssid' in args:
  for idx, arg in enumerate(args):
   if arg == 'uuid':
    print('connection.uuid:' + args[idx + 1])
    print('802-11-wireless.ssid:Coffee; Room:5G\\n')
 elif '--active' in args:
  print('test-profile-uuid')
 elif '--get-values' in args:
  field=args[args.index('--get-values')+1]
  if field=='GENERAL.CON-UUID': print('test-profile-uuid')
  elif field=='802-11-wireless.ssid': print(os.environ.get('NM_SSID','Coffee; Room:5G'))
  elif field=='connection.id': print('Saved profile')
  elif field=='802-11-wireless.hidden': print(os.environ.get('NM_HIDDEN','no'))
  elif field=='802-11-wireless-security.key-mgmt':
   if os.environ.get('FAIL_SECURITY'): sys.exit(10)
   print(os.environ.get('NM_SECURITY','wpa-psk'))
  elif field=='802-11-wireless-security.psk':
   if os.environ.get('FAIL_SECRETS'): sys.exit(10)
   print('synthetic;secret:1')
elif name=='omarchy':
 with open(os.environ['THEME_LOG'],'w') as f:
  json.dump({'args':args,'skip_background':os.environ.get('OMARCHY_THEME_SKIP_BACKGROUND')},f)
elif name=='qrencode': pathlib.Path(args[args.index('-o')+1]).write_bytes(b'fake-png')
'''

qr = (Path(__file__).resolve().parents[1] / 'qr-handler').read_text()
definitions = qr[:qr.index('# ---- menu ')]
with tempfile.TemporaryDirectory(prefix='desktop-sweep-') as directory:
    root = Path(directory)
    stubs = root / 'bin'
    stubs.mkdir()
    log = root / 'calls.jsonl'
    output = root / 'output.txt'
    for name in ['nmcli', 'notify-send', 'omarchy', 'qrencode', 'imv']:
        p = stubs / name
        p.write_text(STUB)
        p.chmod(0o755)
    env = dict(os.environ, PATH=f'{stubs}:' + os.environ['PATH'],
               AUDIT_LOG=str(log), AUDIT_OUTPUT=str(output))

    def shell(code, **extra):
        log.write_text('')
        output.write_text('')
        subprocess.run(['bash', '-c', definitions + '\n' + code],
                       env=dict(env, **extra), capture_output=True, text=True,
                       timeout=15, check=True)
        return [json.loads(line) for line in log.read_text().splitlines()]

    shell('wifi_device > "$AUDIT_OUTPUT"')
    assert output.read_text().strip() == 'wlp3'
    shell('current_ssid wlp3 > "$AUDIT_OUTPUT"')
    assert output.read_text().strip() == 'Coffee; Room:5G'
    ok('QR helper selects connected Wi-Fi rather than Ethernet/VPN and reads its active profile')

    capture = 'show_qr() { printf "%s\\n" "$@" > "$AUDIT_OUTPUT"; }; action_manual() { printf "manual\\n" > "$AUDIT_OUTPUT"; }; '
    shell(capture + 'action_share')
    expected = 'WIFI:T:WPA;S:Coffee\\; Room\\:5G;P:synthetic\\;secret\\:1;;'
    assert output.read_text().splitlines()[-1] == expected
    shell('window_share > "$AUDIT_OUTPUT"', NM_HIDDEN='yes')
    assert output.read_bytes().split(b'\0') == [
        b'Coffee; Room:5G', b'synthetic;secret:1',
        (expected[:-1] + 'H:true;').encode(), b'',
    ]
    shell('window_share > "$AUDIT_OUTPUT"', FAIL_SECRETS='1', NM_HIDDEN='yes')
    assert output.read_bytes().split(b'\0') == [b'Coffee; Room:5G', b'yes', b'']
    shell(capture + 'action_share', NM_SECURITY='')
    assert output.read_text().splitlines()[-1] == 'WIFI:T:nopass;S:Coffee\\; Room\\:5G;;'
    shell(capture + 'action_share', FAIL_SECRETS='1')
    assert output.read_text().strip() == 'manual'
    shell(capture + 'action_share || true', FAIL_SECURITY='1')
    assert not output.read_text()
    ok('QR sharing handles WPA, open Wi-Fi, inaccessible secrets and profile errors without root file reads')

    calls = shell('window_saved_wifi > "$AUDIT_OUTPUT"')
    assert output.read_bytes().split(b'\0') == [b'saved-wifi', b'Coffee; Room:5G (Saved profile)', b'']
    assert all('--show-secrets' not in c for c in calls)
    calls = shell('window_saved_wifi > "$AUDIT_OUTPUT"', NM_LARGE_LIST='1')
    assert len(output.read_bytes().split(b'\0')) == 2001
    assert len(calls) == 6, calls
    calls = shell('window_share saved-wifi > "$AUDIT_OUTPUT"', NM_HIDDEN='yes')
    assert output.read_bytes().split(b'\0')[2] == (expected[:-1] + 'H:true;').encode()
    assert all(c[-1] == 'saved-wifi' for c in calls)
    ok('Saved Wi-Fi listing excludes active and wired profiles and shares only the selected profile')

    calls = shell("connect_from_qr 'wifi:T:WPA;S:Coffee\\; Room\\:5G;P:synthetic\\;secret\\:1;H:true;;'")
    connects = [c for c in calls if c[0] == 'nmcli' and 'connect' in c]
    assert connects == [['nmcli', '--wait', '25', 'device', 'wifi', 'connect',
                         'Coffee; Room:5G', 'ifname', 'wlp3', 'hidden', 'yes',
                         'password', 'synthetic;secret:1']], connects
    calls = shell("connect_from_qr 'WIFI:T:nopass;S:Coffee\\; Room\\:5G;;'")
    assert not any('password' in c for c in calls if c[0] == 'nmcli')
    calls = shell("printf '%s' 'WIFI:T:WPA;S:Coffee\\;P:decoy;P:real;H:true;;' | window_join",
                  NM_SSID='Coffee;P:decoy')
    connects = [c for c in calls if c[0] == 'nmcli' and 'connect' in c]
    assert len(connects) == 1 and connects[0][-2:] == ['password', 'real'], connects
    ok('QR joining preserves escaped SSID/password, lowercase prefix, hidden flag and open-network behavior (NM mocked)')

    images = root / 'images'
    images.mkdir()
    shell('render_qr "Test QR" "Test" ""; wait', TMPDIR=str(images))
    assert not list(images.iterdir())
    ok('Generated QR image is removed when its viewer exits')

