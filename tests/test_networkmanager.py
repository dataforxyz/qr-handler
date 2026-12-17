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
 if name=='app':
  f.write(json.dumps(['app-stdin', sys.stdin.read()])+'\\n')
  f.write(json.dumps(['app-env', *os.environ.values()])+'\\n')
if name=='app' and os.environ.get('APP_FAIL'):
 sys.stderr.write(os.environ['APP_FAIL']+'\\n'); sys.exit(1)
if name=='app' and os.environ.get('APP_NOTE'):
 sys.stderr.write(os.environ['APP_NOTE']+'\\n')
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
    for name in ['nmcli', 'notify-send', 'omarchy', 'qrencode', 'imv', 'wl-copy', 'app']:
        p = stubs / name
        p.write_text(STUB)
        p.chmod(0o755)
    env = dict(os.environ, PATH=f'{stubs}:' + os.environ['PATH'], QR_HANDLER_APP=str(stubs / 'app'),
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

    secret = 'synthetic;secret:1'
    wpa_qr = 'WIFI:T:WPA;S:Coffee\\; Room\\:5G;P:synthetic\\;secret\\:1;H:true;;'

    def no_secret_in_argv(calls, value=secret):
        assert not any(value in a for c in calls if not c[0].startswith('app-') for a in c), calls

    def app_calls(calls):
        return [c for c in calls if c[0] == 'app']

    calls = shell(f"connect_from_qr '{wpa_qr}'")
    no_secret_in_argv(calls)
    assert app_calls(calls) == [['app', '_wifi-join']], calls
    assert ['app-stdin', wpa_qr] in calls
    assert not [c for c in calls if c[0] == 'nmcli'], calls
    assert ['notify-send', '-a', 'QR Handler', '-u', 'normal', '✅ Connected to “Coffee; Room:5G”',
            "You're online."] in calls
    ok('QR joining hands the QR to the app on stdin, never in arguments')

    calls = shell(f"connect_from_qr '{wpa_qr}' || true", APP_FAIL='Check the Wi-Fi password and try again.')
    no_secret_in_argv(calls)
    assert ['notify-send', '-a', 'QR Handler', '-u', 'critical', '❌ Could not connect to “Coffee; Room:5G”',
            'Check the Wi-Fi password and try again.'] in calls, calls
    calls = shell(f"connect_from_qr '{wpa_qr}'", APP_NOTE='Connected, but the Wi-Fi network could not be saved.')
    assert ['notify-send', '-a', 'QR Handler', '-u', 'normal', '✅ Connected to “Coffee; Room:5G”',
            'Connected, but the Wi-Fi network could not be saved.'] in calls, calls
    ok("QR joining reports the app's errors and notes")

    scan = f"decode_camera() {{ printf '%s' '{wpa_qr}'; }}; "
    # Inherited exports of the script's variable names, and an inherited allexport.
    inherited = [dict(d='inherited', data='inherited', **{'pass': 'p', 'payload': 'y'}),
                 dict(SHELLOPTS='allexport')]
    for code in [f"connect_from_qr '{wpa_qr}'", scan + 'action_scan_camera']:
        for extra in inherited:
            calls = shell(code, **extra)
            no_secret_in_argv(calls)
            [leaked] = [c for c in calls if c[0] == 'app-env']
            # Report only the leaked values: the rest of the environment may hold secrets.
            assert not [v for v in leaked[1:] if secret in v or 'Coffee' in v], 'QR leaked into the environment'
    calls = shell(scan + 'action_inspect_camera', d='inherited')
    no_secret_in_argv(calls)
    calls = shell(f"inspect_data '{wpa_qr}'", data='inherited')
    no_secret_in_argv(calls)
    calls = shell("inspect_data 'otpauth://totp/x?secret=ABCDEF'")
    no_secret_in_argv(calls, 'ABCDEF')
    ok('Exported variable names and inspect notifications do not leak QR secrets')

    calls = shell("connect_from_qr 'https://example.com'")
    assert not app_calls(calls)
    calls = shell("connect_from_qr 'WIFI:T:WPA;P:x;;' || true")
    assert not app_calls(calls)
    ok('Non-Wi-Fi and nameless Wi-Fi QRs never reach the joiner')

    images = root / 'images'
    images.mkdir()
    calls = shell('render_qr "WIFI:S:x;P:render-secret;;" "Test" ""; wait', TMPDIR=str(images))
    assert not list(images.iterdir())
    no_secret_in_argv(calls, 'render-secret')
    ok('Generated QR image is removed when its viewer exits')

