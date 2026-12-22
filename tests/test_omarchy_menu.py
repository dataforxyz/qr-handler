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
        'trigger.qr-handler.scan-wifi', 'trigger.qr-handler.scan-camera',
        'trigger.qr-handler.scan-screen', 'trigger.qr-handler.create']
BEGIN = '  // >>> qr-handler: added by the QR Handler installer, replaced on update'
END = '  // <<< qr-handler'


def ok(name):
    print('PASS:', name, flush=True)


# JavaScript's \s; its ^ with the m flag also matches after \r, U+2028 and U+2029.
JS_SPACE = '\t\n\x0b\x0c\r \xa0\u1680\u2000-\u200a\u2028\u2029\u202f\u205f\u3000\ufeff'


def menu(raw):
    """Parse like the Omarchy menu's MenuModel.js stripJsonc + JSON.parse."""
    text = raw.decode() if isinstance(raw, bytes) else raw
    text = text.removeprefix('\ufeff')
    text = re.sub(rf'(?:^|(?<=[\n\r\u2028\u2029]))[{JS_SPACE}]*//[^\n]*(?:\n|\Z)', '', text)
    text = re.sub(rf',([{JS_SPACE}]*[}}\]])', r'\1', text)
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
    scan = parsed['trigger.qr-handler.scan-wifi']
    assert scan['label'] == 'Scan Wi-Fi' and 'scan wifi' in scan['aliases']
    assert scan['action'] == 'qr-handler open scan-camera'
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
    assert path.is_symlink() and list(menu(real.read_text()))[:len(ROWS)] == ROWS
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
    (stubs / 'mv').write_text('#!/bin/sh\n'
                              'if [ ! -e "$MARK" ]; then : > "$MARK"; printf \'{\\n  "edited": {}\\n}\\n\' > "$EDITED"; fi\n'
                              'exec /usr/bin/mv "$@"\n')
    (stubs / 'mv').chmod(0o755)
    path.write_text(original)
    result = subprocess.run([str(HELPER), 'install'],
                            env=dict(env, PATH=f'{stubs}:{env["PATH"]}', EDITED=str(path), MARK=str(home / 'mark1')),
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

    # Menus Omarchy reads that a stricter parser would refuse.
    for text in ['{\n\u00a0 // pasted comment\n  "mine": {}\n}\n',
                 '{\r  // after a bare carriage return\n  "mine": {}\n}\n',
                 '{\n  "mine": {"label":"\\ud800"}\n}\n']:
        path.write_bytes(text.encode())
        run('install')
        assert list(menu(path.read_bytes())) == ROWS + ['mine'], (text, path.read_bytes())
        run('remove')
        assert path.read_bytes() == text.encode()
    ok('Reads menus the way Omarchy does: Unicode spaces, bare CR line starts, lone surrogates')

    # A dotfile manager retargets the menu link while the helper waits for the lock.
    import fcntl
    old, new = home / 'dotfiles/old.jsonc', home / 'dotfiles/new.jsonc'
    old.write_text(original)
    new.write_text(original)
    path.unlink()
    path.symlink_to(old)
    folder = os.open(old.parent, os.O_RDONLY)
    fcntl.flock(folder, fcntl.LOCK_EX)
    helper = subprocess.Popen([str(HELPER), 'install'], env=env, stderr=subprocess.PIPE, text=True)
    time.sleep(0.5)
    swap = home / '.config/omarchy/extensions/swap'
    swap.symlink_to(new)
    os.replace(swap, path)
    fcntl.flock(folder, fcntl.LOCK_UN)
    os.close(folder)
    _, stderr = helper.communicate(timeout=30)
    assert helper.returncode == 0 and 'changed while' in stderr, stderr
    assert old.read_text() == original and new.read_text() == original
    path.unlink()
    ok('Leaves the menu alone when its symlink is retargeted while waiting')

    # If swapping an edit back fails, the edit is kept next to the menu, not deleted.
    (stubs / 'mv').write_text('#!/bin/sh\n'
                              'if [ -e "$MARK" ]; then exit 1; fi\n'
                              ': > "$MARK"\n'
                              'printf \'{\\n  "edited": {}\\n}\\n\' > "$EDITED"\n'
                              'exec /usr/bin/mv "$@"\n')
    path.write_text(original)
    result = subprocess.run([str(HELPER), 'install'],
                            env=dict(env, PATH=f'{stubs}:{env["PATH"]}', EDITED=str(path), MARK=str(home / 'mark2')),
                            capture_output=True, text=True, timeout=30, check=True)
    [kept] = [f for f in path.parent.iterdir() if f.name != path.name]
    assert menu(kept.read_text()) == {'edited': {}} and str(kept) in result.stderr, result.stderr
    assert list(menu(path.read_text()))[:len(ROWS)] == ROWS
    ok('Keeps an edit saved while it runs even if swapping it back fails')
    kept.unlink()

    # Byte-size cap (1 MiB) for install, remove, sparse huge files, and near-limit growth.
    max_bytes = 1024 * 1024
    prefix = b'{\n  "big": {"label":"'
    suffix = b'"}\n}\n'
    over = prefix + b'a' * (max_bytes - len(prefix) - len(suffix) + 1) + suffix
    assert len(over) == max_bytes + 1
    for action in ('install', 'remove'):
        result = unchanged(over, action)
        assert 'larger than 1 MiB' in result.stderr, (action, result.stderr)

    with open(path, 'wb') as fh:
        fh.truncate(256 * 1024 * 1024)
    start = time.monotonic()
    for action in ('install', 'remove'):
        result = run(action)
        assert 'larger than 1 MiB' in result.stderr, (action, result.stderr)
        assert path.stat().st_size == 256 * 1024 * 1024
    assert time.monotonic() - start < 5

    near = prefix + b'a' * (max_bytes - len(prefix) - len(suffix) - 64) + suffix
    result = unchanged(near, 'install')
    assert 'larger than 1 MiB' in result.stderr, result.stderr

    # A file right at 1 MiB that already has the managed block can still be cleaned on remove.
    block = f'{BEGIN}\n  "trigger.qr-handler": {{"label":"Old"}},\n{END}\n'.encode()
    exact_prefix = b'{\n' + block + b'  "big": {"label":"'
    exact = exact_prefix + b'a' * (max_bytes - len(exact_prefix) - len(suffix)) + suffix
    assert len(exact) == max_bytes
    path.write_bytes(exact)
    run('remove')
    assert BEGIN.encode() not in path.read_bytes() and 'big' in menu(path.read_bytes())
    ok('Caps menu file size at 1 MiB for install and remove, including huge sparse files')

    # JSON nesting depth cap (32 levels).
    at_limit_arr = '{\n  "mine": ' + '[' * 31 + '1' + ']' * 31 + '\n}\n'
    at_limit_obj = '{\n  "mine": ' + '{"a":' * 31 + '1' + '}' * 31 + '\n}\n'
    for text in (at_limit_arr, at_limit_obj):
        path.write_text(text)
        run('install')
        assert set(ROWS) <= set(menu(path.read_text())), text
        run('remove')
        assert path.read_text() == text

    too_deep_arr = '{\n  "mine": ' + '[' * 32 + '1' + ']' * 32 + '\n}\n'
    too_deep_obj = '{\n  "mine": ' + '{"a":' * 32 + '1' + '}' * 32 + '\n}\n'
    huge_deep = '{\n  "mine": ' + '[' * 100_000 + '1' + ']' * 100_000 + '\n}\n'
    start = time.monotonic()
    for text in (too_deep_arr, too_deep_obj, huge_deep):
        for action in ('install', 'remove'):
            result = unchanged(text.encode(), action)
            assert 'nested deeper than 32' in result.stderr, (action, result.stderr)
    assert time.monotonic() - start < 5
    ok('Caps JSON nesting depth at 32 levels without stack exhaustion')

    # An oversized concurrent save right before mv --exchange is swapped back intact.
    oversized_edit = home / 'oversized-edit.jsonc'
    oversized_edit.write_bytes(over)
    (stubs / 'mv').write_text('#!/bin/sh\n'
                              'if [ ! -e "$MARK" ]; then : > "$MARK"; cp "$OVER" "$EDITED"; fi\n'
                              'exec /usr/bin/mv "$@"\n')
    path.write_text(original)
    result = subprocess.run([str(HELPER), 'install'],
                            env=dict(env, PATH=f'{stubs}:{env["PATH"]}', EDITED=str(path),
                                     OVER=str(oversized_edit), MARK=str(home / 'mark3')),
                            capture_output=True, text=True, timeout=30, check=True)
    assert path.read_bytes() == over and 'changed while' in result.stderr, result.stderr
    assert not [f for f in path.parent.iterdir() if f.name != path.name], list(path.parent.iterdir())
    ok('Preserves an oversized concurrent save without reading past the byte cap')

    # A FIFO at the menu path is rejected immediately without blocking, both up front
    # and if swapped in right before mv --exchange (descriptor-level protection).
    path.unlink()
    os.mkfifo(path)
    start = time.monotonic()
    for action in ('install', 'remove'):
        result = run(action)
        assert 'not a regular file' in result.stderr, (action, result.stderr)
    assert time.monotonic() - start < 5 and not path.is_file() and path.exists()
    path.unlink()

    (stubs / 'mv').write_text('#!/bin/sh\n'
                              'if [ ! -e "$MARK" ]; then : > "$MARK"; rm -f "$EDITED" && mkfifo "$EDITED"; fi\n'
                              'exec /usr/bin/mv "$@"\n')
    path.write_text(original)
    start = time.monotonic()
    result = subprocess.run([str(HELPER), 'install'],
                            env=dict(env, PATH=f'{stubs}:{env["PATH"]}', EDITED=str(path), MARK=str(home / 'mark4')),
                            capture_output=True, text=True, timeout=30, check=True)
    assert time.monotonic() - start < 5 and 'changed while' in result.stderr, result.stderr
    assert not path.is_file() and path.exists()
    assert not [f for f in path.parent.iterdir() if f.name != path.name], list(path.parent.iterdir())
    path.unlink()
    ok('Rejects a FIFO at the menu path without blocking, including during a concurrent swap')

    # PERL_UNICODE=D/SDA must not break raw sysread/write on install or remove.
    for flag in ('D', 'SDA'):
        path.write_text(original)
        subprocess.run([str(HELPER), 'install'], env=dict(env, PERL_UNICODE=flag),
                       capture_output=True, text=True, timeout=30, check=True)
        assert BEGIN in path.read_text() and list(menu(path.read_text())) == ROWS + ['personal', 'personal.notes']
        subprocess.run([str(HELPER), 'remove'], env=dict(env, PERL_UNICODE=flag),
                       capture_output=True, text=True, timeout=30, check=True)
        assert path.read_text() == original
    ok('Works cleanly under PERL_UNICODE=D and PERL_UNICODE=SDA')

    # Near-limit multi-byte UTF-8 and 360 KB invalid UTF-8 stay fast and accurate.
    utf8_big = ('{\n  "big": {"label":"' + '✓' * 300_000 + '"}\n}\n').encode('utf-8')
    assert 900_000 < len(utf8_big) < max_bytes
    path.write_bytes(utf8_big)
    start = time.monotonic()
    run('install')
    assert BEGIN.encode() in path.read_bytes()
    run('remove')
    assert path.read_bytes() == utf8_big and time.monotonic() - start < 5

    invalid_utf8 = b'{\n  "raw": {"label":"' + b'\xff' * 360_000 + b'"}\n}\n'
    path.write_bytes(invalid_utf8)
    run('install')
    assert BEGIN.encode() in path.read_bytes()
    run('remove')
    assert path.read_bytes() == invalid_utf8
    ok('Handles near-limit UTF-8 quickly and does not misreport 360 KB invalid UTF-8 as oversized')

    # Malformed JSON mentioning limit keywords is not misclassified as size/depth errors.
    for bad in ('{\n  "mine": max_size\n}\n', '{\n  "mine": maximum nesting level\n}\n'):
        result = unchanged(bad.encode(), 'install')
        assert 'Omarchy cannot read it' in result.stderr, (bad, result.stderr)
        assert 'larger than 1 MiB' not in result.stderr and 'nested deeper' not in result.stderr, result.stderr
    ok('Does not misclassify malformed JSON containing limit error text')
