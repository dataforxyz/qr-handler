#!/usr/bin/env python3
"""bin/omarchy-menu adds and removes only its own Omarchy menu rows."""
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
HELPER = ROOT / 'bin' / 'omarchy-menu'
ROWS = ['trigger.qr-handler', 'trigger.qr-handler.share-wifi', 'trigger.qr-handler.saved-wifi',
        'trigger.qr-handler.scan-camera', 'trigger.qr-handler.scan-screen', 'trigger.qr-handler.create']
BEGIN = '  // >>> qr-handler: added by the QR Handler installer, replaced on update'
END = '  // <<< qr-handler'


def ok(name):
    print('PASS:', name, flush=True)


def menu(raw):
    """Parse like the Omarchy menu's MenuModel.js stripJsonc + JSON.parse."""
    text = raw.decode() if isinstance(raw, bytes) else raw
    text = text.removeprefix('\ufeff')
    text = re.sub(r'^\s*//[^\n]*(\n|$)', '', text, flags=re.M)
    text = re.sub(r',(\s*[}\]])', r'\1', text)
    return json.loads(text) if text.strip() else {}


with tempfile.TemporaryDirectory(prefix='qr-menu-') as directory:
    home = Path(directory)
    env = {k: v for k, v in os.environ.items() if not k.startswith('XDG_')}
    env['HOME'] = str(home)
    path = home / '.config/omarchy/extensions/omarchy-menu.jsonc'

    def run(action):
        return subprocess.run([str(HELPER), action], env=env, capture_output=True,
                              text=True, timeout=30, check=True)

    def unchanged(data, action='install'):
        path.write_bytes(data)
        result = run(action)
        assert path.read_bytes() == data, (data, path.read_bytes())
        return result

    run('install')
    run('remove')
    assert not (home / '.config').exists()
    ok('Does nothing without an Omarchy config directory')

    (home / '.config/omarchy').mkdir(parents=True)
    run('install')
    assert list(menu(path.read_text())) == ROWS and path.read_text().endswith('}\n')
    first = path.read_text()
    run('install')
    assert path.read_text() == first
    run('remove')
    assert menu(path.read_text()) == {}
    ok('Creates the menu file when missing, idempotently, and removes its rows')

    original = '''{
  // Extend the Quickshell Omarchy menu with JSONC.
  // "trigger.qr-handler": {"label":"An example someone commented out"},
  "personal": {"icon":"","label":"Personal"},
  "personal.notes": {"icon":"","label":"Notes","action":"omarchy-launch-editor ~/notes"}

  // "system.about": {"icon":"","label":"About"},
}
'''
    path.write_text(original)
    path.chmod(0o600)
    run('install')
    parsed = menu(path.read_text())
    assert list(parsed) == ROWS + ['personal', 'personal.notes'], list(parsed)
    assert parsed['trigger.qr-handler.scan-camera']['action'] == 'qr-handler open scan-camera'
    assert all(row['when'] == '[ -x "$(command -v qr-handler)" ]' for key, row in parsed.items() if key in ROWS)
    assert path.stat().st_mode & 0o777 == 0o600
    run('remove')
    assert path.read_text() == original
    ok("Inserts guarded rows next to the user's entries (ignoring commented rows) and restores the file on remove")

    # An update replaces the block where it is, even after the user moved it.
    moved = original.replace('  "personal.notes"', BEGIN + '\n  "trigger.qr-handler": {"label":"Old"},\n' + END
                             + '\n  "personal.notes"')
    path.write_text(moved)
    run('install')
    text = path.read_text()
    assert text.index('"personal"') < text.index(BEGIN) < text.index('"personal.notes"'), text
    assert list(menu(text)) == ['personal'] + ROWS + ['personal.notes'] and 'Old' not in text
    ok('Replaces an existing block in place')

    for data in [b'{\r\n  "mine": {"label":"Mine"}\r\n}', b'\xef\xbb\xbf{\n  "mine": {}\n}\n\n\n']:
        path.write_bytes(data)
        run('install')
        new = path.read_bytes()
        assert list(menu(new)) == ROWS + ['mine'], new
        assert new.startswith(data[:3]) and new.endswith(data[-3:]), new
        if b'\r\n' in data:
            assert b'\n' not in new.replace(b'\r\n', b''), new
        run('remove')
        assert path.read_bytes() == data, path.read_bytes()
    ok('Keeps CRLF line endings, a BOM and the final newlines byte for byte')

    for data in [b'// No custom menu rows yet\n', b'{"mine": {},\n  "other": {}\n}\n', b'{}\n']:
        path.write_bytes(data)
        run('install')
        assert set(menu(path.read_bytes())) == set(ROWS) | set(menu(data)), path.read_bytes()
        run('remove')
        assert menu(path.read_bytes()) == menu(data)
    ok('Handles comment-only files and an opening brace that shares its line')

    own = (ROOT / 'omarchy-menu.jsonc').read_bytes()
    result = unchanged(own)
    assert 'yourself' in result.stdout
    unchanged(own, 'remove')
    ok('Leaves rows the user copied in by hand alone')

    cases = {
        'reversed markers': f'{{\n  "mine": {{}}\n{END}\n{BEGIN}\n}}\n// notes\n',
        'two blocks': f'{{\n{BEGIN}\n{END}\n{BEGIN}\n{END}\n}}\n',
        'items wrapper': '{\n  "items": {"mine": {}}\n}\n',
        'missing value': '{\n  "mine": \n}\n',
        'inline comment': '{\n  "mine": {} // note\n}\n',
        'two objects': '{}\n{}\n',
        'NaN': '{\n  "mine": {"value": NaN}\n}\n',
        'no brace': '"mine": {}\n',
    }
    for name, text in cases.items():
        result = unchanged(text.encode())
        assert 'Left' in result.stderr, (name, result.stderr)
        unchanged(text.encode(), 'remove')
    ok('Refuses files it cannot edit safely: ' + ', '.join(cases))

    path.write_text(original)
    path.chmod(0o444)
    run('install')
    assert path.read_text() == original
    path.chmod(0o644)
    path.parent.chmod(0o555)
    try:
        run('install')
        assert path.read_text() == original
    finally:
        path.parent.chmod(0o755)
    ok('Leaves read-only files and folders alone without failing')

    path.unlink()
    path.symlink_to(path)
    run('install')
    assert path.is_symlink() and os.readlink(path) == str(path)
    path.unlink()
    path.mkdir()
    run('install')
    assert path.is_dir() and not list(path.iterdir())
    path.rmdir()
    real = home / 'dotfiles/menu.jsonc'
    real.parent.mkdir()
    real.write_text(original)
    path.symlink_to(real)
    run('install')
    assert path.is_symlink() and list(menu(real.read_text()))[:6] == ROWS
    run('remove')
    assert real.read_text() == original
    ok('Edits through a symlink and leaves loops and directories alone')

    path.unlink()
    big = '{\n  "big": {"label":"' + ' ' * 1_000_000 + '"}\n}\n'
    path.write_text(big)
    start = time.monotonic()
    run('install')
    run('remove')
    assert path.read_text() == big and time.monotonic() - start < 5
    ok('Handles a 1 MB menu quickly')

    # An edit saved just before the swap is kept: the helper swaps back.
    stubs = home / 'stubs'
    stubs.mkdir()
    (stubs / 'mv').write_text('#!/bin/sh\nprintf \'{\\n  "edited": {}\\n}\\n\' > "$EDITED"\nexec /usr/bin/mv "$@"\n')
    (stubs / 'mv').chmod(0o755)
    path.write_text(original)
    result = subprocess.run([str(HELPER), 'install'], env=dict(env, PATH=f'{stubs}:{env["PATH"]}', EDITED=str(path)),
                            capture_output=True, text=True, timeout=30, check=True)
    assert menu(path.read_text()) == {'edited': {}} and 'changed while' in result.stderr, result.stderr
    assert not [f for f in path.parent.iterdir() if f.name != path.name], list(path.parent.iterdir())
    ok('Keeps an edit saved while it runs')

    mixed = b'{\n  "mine": {}\r\n}\n'
    unchanged(mixed, 'remove')
    path.write_bytes(mixed)
    run('install')
    assert list(menu(path.read_bytes())) == ROWS + ['mine']
    run('remove')
    assert path.read_bytes() == mixed
    ok('Leaves mixed line endings as they are')

    for text in ['{\n  "trigger.qr-handler-settings": {"action":"other"}\n}\n',
                 '{\n  "items": null,\n  "mine": {}\n}\n']:
        path.write_text(text)
        run('install')
        assert set(ROWS) <= set(menu(path.read_text())), path.read_text()
    ok('Installs next to a similarly named row and a flat menu with "items": null')

    blank = '\n' * 100_000 + '{\n  "mine": {"action":"cat /tmp/notes"}\n}\n'
    path.write_text(blank)
    start = time.monotonic()
    run('install')
    run('remove')
    assert path.read_text() == blank and time.monotonic() - start < 5
    ok('Handles 100,000 blank lines quickly')

    path.write_text(original)
    path.parent.chmod(0o300)
    try:
        result = run('install')
    finally:
        path.parent.chmod(0o755)
    assert path.read_text() == original and 'Left' in result.stderr
    ok('Leaves a folder it cannot lock alone without failing')
