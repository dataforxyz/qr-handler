#!/usr/bin/env bash
# Install qr-handler into ~/.local for the current user.
set -euo pipefail
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

BIN_DIR="$HOME/.local/bin"
APP_DIR="$HOME/.local/share/applications"
ICON_DIR="$HOME/.local/share/icons/hicolor/256x256/apps"
mkdir -p "$BIN_DIR" "$APP_DIR" "$ICON_DIR"

install -m 755 "$SRC/qr-handler" "$BIN_DIR/qr-handler"
install -m 644 "$SRC/assets/qr-handler.png" "$ICON_DIR/qr-handler.png"
# Write the .desktop with an absolute Exec so launchers always find it.
sed "s|^Exec=.*|Exec=$BIN_DIR/qr-handler|" "$SRC/qr-handler.desktop" \
  > "$APP_DIR/qr-handler.desktop"
command -v gtk-update-icon-cache >/dev/null && \
  gtk-update-icon-cache -q "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
command -v update-desktop-database >/dev/null && \
  update-desktop-database "$APP_DIR" 2>/dev/null || true

echo "Installed:"
echo "  $BIN_DIR/qr-handler"
echo "  $APP_DIR/qr-handler.desktop"
echo "  $ICON_DIR/qr-handler.png"

# On Omarchy, add the icon to its icon sets so it is redrawn in the current
# theme's colors, like Omarchy's own apps. A set without a drawing of ours (for
# example `original`) keeps showing the PNG above.
if command -v omarchy-theme-set-icons >/dev/null; then
  OMARCHY_ICONS="$HOME/.config/omarchy/icons"
  for tpl in "$SRC"/icons/*/qr-handler.svg.tpl; do
    set_name="$(basename "$(dirname "$tpl")")"
    install -Dm 644 "$tpl" "$OMARCHY_ICONS/$set_name/qr-handler.svg.tpl"
    echo "  $OMARCHY_ICONS/$set_name/qr-handler.svg.tpl"
  done
  omarchy-theme-set-icons 2>/dev/null || true
fi

# Friendly dependency check (Arch package names in parentheses).
miss=()
for c in qrencode zbarimg zbarcam grim slurp imv magick wl-copy notify-send nmcli; do
  command -v "$c" >/dev/null || miss+=("$c")
done
if ((${#miss[@]})); then
  echo
  echo "Missing optional tools: ${miss[*]}"
  echo "On Arch:  sudo pacman -S --needed qrencode zbar grim slurp imv imagemagick wl-clipboard libnotify networkmanager"
  echo "Wi-Fi connect/share needs NetworkManager running. Menus need Omarchy native pickers or Walker."
fi
echo
echo "Done. Launch it from your app launcher (search \"qr\"), or run: qr-handler"
