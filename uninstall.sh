#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BIN="$HOME/.local/bin/qr-handler"
LIB="$HOME/.local/lib/qr-handler"
MARKER="$LIB/user-install.sha256"
DESKTOP="$HOME/.local/share/applications/qr-handler.desktop"
ICON="$HOME/.local/share/icons/hicolor/256x256/apps/qr-handler.png"

managed_install=false
if [[ -f "$BIN" && -f "$MARKER" ]]; then
  expected_hash="$(cat "$MARKER")"
  actual_hash="$(sha256sum "$BIN" | cut -d ' ' -f 1)"
  [[ "$expected_hash" == "$actual_hash" ]] && managed_install=true
fi

is_legacy=false
if [[ -f "$BIN" ]] && head -n 2 "$BIN" | grep -Fq '# qr-handler — scan, read, and generate QR codes'; then
  is_legacy=true
fi

if [[ "$managed_install" == true || "$is_legacy" == true ]]; then
  rm -f -- "$BIN"
  [[ "$managed_install" != true ]] || rm -f -- "$MARKER"
else
  echo "Kept $BIN because it is not a verified QR Handler install."
fi

if [[ -f "$DESKTOP" ]] && \
   grep -Fxq '[Desktop Entry]' "$DESKTOP" && \
   grep -Fxq 'Name=QR Handler' "$DESKTOP" && \
   { grep -Fxq "Exec=$BIN" "$DESKTOP" || grep -Fxq 'Exec=qr-handler' "$DESKTOP"; }; then
  rm -f -- "$DESKTOP"
fi

if [[ -f "$ICON" ]] && cmp -s "$ICON" "$ROOT/assets/qr-handler.png"; then
  rm -f -- "$ICON"
fi

if [[ -f "$LIB/legacy" ]] && \
   head -n 2 "$LIB/legacy" | grep -Fq '# qr-handler — scan, read, and generate QR codes'; then
  rm -f -- "$LIB/legacy"
fi
rmdir "$LIB" 2>/dev/null || true
"$ROOT/bin/omarchy-icons" remove
[[ ${QR_HANDLER_KEEP_MENU:-} == 1 ]] || "$ROOT/bin/omarchy-menu" remove || true

command -v update-desktop-database >/dev/null 2>&1 && \
  update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
command -v gtk-update-icon-cache >/dev/null 2>&1 && \
  gtk-update-icon-cache -q "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
echo "Uninstalled QR Handler user files."
