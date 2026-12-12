#!/usr/bin/env python3
"""The app's Wi-Fi joiner parses WIFI: QR payloads like the shell helper does."""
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
