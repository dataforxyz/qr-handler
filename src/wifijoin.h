#pragma once

// Join the Wi-Fi network described by a WIFI: QR payload read from stdin.
// Runs NetworkManager in-process through libnm, so the password never appears
// in a command line. Prints a one-line status to stderr on failure and returns
// the process exit code.
int wifiJoinMain();
