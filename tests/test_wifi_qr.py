#!/usr/bin/env python3
"""The app's Wi-Fi joiner parses WIFI: QR payloads like the shell helper does, and
only reuses a saved profile of a hidden network when it is a client profile whose
security fits the QR."""
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

# Include the joiner's source to reach its parser; every case prints one JSON line.
HARNESS = r'''
#include "%s"
#include <iostream>
int main() {
    std::string line;
    while (std::getline(std::cin, line)) {
        WifiQr qr;
        const bool ok = parseWifiQr(line, qr);
        auto q = [](const std::string &s) {
            std::string out = "\"";
            for (char c : s) { if (c == '"' || c == '\\') out += '\\'; out += c; }
            return out + "\"";
        };
        std::cout << "[" << ok << "," << q(qr.ssid) << "," << q(qr.password) << "," << q(qr.type)
                  << "," << qr.hidden << "]\n";
    }
}
''' % (ROOT / 'src' / 'wifijoin.cpp')

CASES = [
    ('WIFI:T:WPA;S:Coffee\\; Room\\:5G;P:synthetic\\;secret\\:1;H:true;;',
     [1, 'Coffee; Room:5G', 'synthetic;secret:1', 'WPA', 1]),
    ('wifi:S:home;T:nopass;;', [1, 'home', '', 'nopass', 0]),
    ('WIFI:T:WPA;S:Coffee\\;P:decoy;P:real;H:true;;', [1, 'Coffee;P:decoy', 'real', 'WPA', 1]),
    ('WIFI:S:a\\\\b;P: spaced \\\\pass ;H:TRUE;;', [1, 'a\\b', ' spaced \\pass ', '', 1]),
    ('WIFI:S:x;P:trailing\\', [1, 'x', 'trailing\\', '', 0]),
    ('WIFI:T:WPA;P:nossid;;', [0, '', 'nossid', 'WPA', 0]),
    ('https://example.com', [0, '', '', '', 0]),
]

# Saved profile (mode, key-mgmt; "-" for none) against a QR type; prints 1 if reused.
PROFILE_HARNESS = r'''
#include "%s"
#include <iostream>
int main() {
    std::string mode, key, type;
    while (std::cin >> mode >> key >> type) {
        NMConnection *connection = nm_simple_connection_new();
        auto *wireless = nm_setting_wireless_new();
        if (mode != "-")
            g_object_set(wireless, NM_SETTING_WIRELESS_MODE, mode.c_str(), nullptr);
        nm_connection_add_setting(connection, wireless);
        if (key != "-") {
            auto *security = nm_setting_wireless_security_new();
            g_object_set(security, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, key.c_str(), nullptr);
            nm_connection_add_setting(connection, security);
        }
        WifiQr qr;
        qr.type = type == "-" ? "" : type;
        qr.password = type == "nopass" ? "" : "secret";
        std::cout << profileFitsQr(connection, qr) << "\n";
        g_object_unref(connection);
    }
}
''' % (ROOT / 'src' / 'wifijoin.cpp')

PROFILE_CASES = [
    ('infrastructure', '-', 'nopass', '1'),
    ('-', 'owe', 'nopass', '1'),
    ('ap', '-', 'nopass', '0'),
    ('ap', 'wpa-psk', 'WPA', '0'),
    ('adhoc', 'wpa-psk', 'WPA', '0'),
    ('infrastructure', 'wpa-psk', 'nopass', '0'),
    ('infrastructure', '-', 'WPA', '0'),
    ('infrastructure', 'wpa-psk', 'WPA', '1'),
    ('-', 'sae', 'SAE', '1'),
    ('infrastructure', 'wpa-eap', 'WPA', '0'),
    ('infrastructure', 'none', 'WEP', '1'),
    ('infrastructure', 'wpa-psk', 'WEP', '0'),
    ('infrastructure', 'none', '-', '1'),
]

with tempfile.TemporaryDirectory(prefix='qr-wifi-') as directory:
    source = Path(directory) / 'harness.cpp'
    binary = Path(directory) / 'harness'
    source.write_text(HARNESS)
    flags = subprocess.run(['pkg-config', '--cflags', '--libs', 'libnm'], capture_output=True,
                           text=True, check=True).stdout.split()
    subprocess.run(['g++', '-std=c++17', '-o', str(binary), str(source), *flags], check=True)
    result = subprocess.run([str(binary)], input='\n'.join(c for c, _ in CASES) + '\n',
                            capture_output=True, text=True, check=True, timeout=15)
    for (payload, expected), line in zip(CASES, result.stdout.splitlines(), strict=True):
        assert json.loads(line) == expected, (payload, line)
    print('PASS: joiner parses escaped, repeated, open and malformed Wi-Fi QRs', flush=True)

    source.write_text(PROFILE_HARNESS)
    subprocess.run(['g++', '-std=c++17', '-o', str(binary), str(source), *flags], check=True)
    lines = '\n'.join(' '.join(c[:3]) for c in PROFILE_CASES) + '\n'
    result = subprocess.run([str(binary)], input=lines, capture_output=True, text=True, check=True, timeout=15)
    for case, line in zip(PROFILE_CASES, result.stdout.splitlines(), strict=True):
        assert line == case[3], (case, line)
    print('PASS: hidden networks reuse only client profiles whose security fits the QR', flush=True)
