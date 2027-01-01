#!/usr/bin/env bash
# Build and install QR Handler for the current Omarchy user.
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BIN_DIR="${HOME}/.local/bin"
LIB_DIR="${HOME}/.local/lib/qr-handler"
APP_DIR="${HOME}/.local/share/applications"
ICON_DIR="${HOME}/.local/share/icons/hicolor/256x256/apps"
OWNERSHIP_MARKER="$LIB_DIR/user-install.sha256"

usage() {
  cat <<'EOF'
Usage: ./install.sh

Builds QR Handler and installs it for the current user. On Omarchy, missing
build or runtime packages are installed with omarchy-pkg-add.
EOF
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
  usage
  exit 0
fi
if [[ "$#" -gt 0 ]]; then
  echo "Unknown option: $1" >&2
  usage >&2
  exit 2
fi

# Check every destination before installing dependencies or changing files.
desktop="$APP_DIR/qr-handler.desktop"
icon="$ICON_DIR/qr-handler.png"
legacy="$LIB_DIR/legacy"
managed_install=false
if [[ -f "$BIN_DIR/qr-handler" && -f "$OWNERSHIP_MARKER" ]]; then
  expected_hash="$(cat "$OWNERSHIP_MARKER")"
  actual_hash="$(sha256sum "$BIN_DIR/qr-handler" | cut -d ' ' -f 1)"
  [[ "$expected_hash" == "$actual_hash" ]] && managed_install=true
fi
is_legacy=false
if [[ -f "$BIN_DIR/qr-handler" ]] &&
   head -n 2 "$BIN_DIR/qr-handler" | grep -Fq '# qr-handler — scan, read, and generate QR codes'; then
  is_legacy=true
fi
if [[ -e "$OWNERSHIP_MARKER" && "$managed_install" != true && "$is_legacy" != true ]]; then
  echo "Refusing to replace unverified install marker: $OWNERSHIP_MARKER" >&2
  exit 1
fi
if [[ -e "$desktop" ]] && {
     ! grep -qx '\[Desktop Entry\]' "$desktop" ||
     ! grep -qx 'Name=QR Handler' "$desktop" ||
     ! grep -qxE "Exec=(qr-handler|$BIN_DIR/qr-handler|$ROOT/build/qr-handler)" "$desktop";
   }; then
  echo "Refusing to replace unrelated launcher: $desktop" >&2
  exit 1
fi
if [[ -e "$icon" && "$managed_install" != true ]] && ! cmp -s "$icon" "$ROOT/assets/qr-handler.png"; then
  echo "Refusing to replace unrelated icon: $icon" >&2
  exit 1
fi
if [[ -e "$legacy" && "$managed_install" != true ]] &&
   ! head -n 2 "$legacy" | grep -Fq '# qr-handler — scan, read, and generate QR codes'; then
  echo "Refusing to replace unrelated helper: $legacy" >&2
  exit 1
fi
if [[ -e "$BIN_DIR/qr-handler" || -L "$BIN_DIR/qr-handler" ]]; then
  existing="$(readlink -f -- "$BIN_DIR/qr-handler" 2>/dev/null || true)"
  if [[ "$existing" != "$ROOT/build/qr-handler" && "$managed_install" != true && "$is_legacy" != true ]]; then
    echo "Refusing to replace unrelated file: $BIN_DIR/qr-handler" >&2
    exit 1
  fi
fi

packages=(base-devel qt6-base qt6-declarative qt6-wayland qrencode zbar zxing-cpp v4l-utils grim slurp imv imagemagick wl-clipboard libnotify networkmanager)
required=(qmake6 make g++ pkg-config qrencode zbarimg zbarcam v4l2-ctl grim slurp imv magick wl-copy notify-send nmcli)
missing=()
for command_name in "${required[@]}"; do
  command -v "$command_name" >/dev/null 2>&1 || missing+=("$command_name")
done

qt_modules_ready() {
  local qml plugins
  qml=$(qmake6 -query QT_INSTALL_QML 2>/dev/null) || return 1
  plugins=$(qmake6 -query QT_INSTALL_PLUGINS 2>/dev/null) || return 1
  [[ -f "$qml/QtQuick/Controls/Material/qmldir" ]] &&
    compgen -G "$plugins/platforms/libqwayland*.so" >/dev/null
}

if ((${#missing[@]})) || ! qt_modules_ready; then
  if command -v omarchy-pkg-add >/dev/null 2>&1; then
    echo "Installing QR Handler dependencies with omarchy-pkg-add..."
    omarchy-pkg-add "${packages[@]}"
  else
    (("${#missing[@]}" == 0)) || echo "Missing required commands: ${missing[*]}" >&2
    qt_modules_ready || echo "Missing Qt Quick or Qt Wayland runtime modules." >&2
    echo "Install the Arch packages first: ${packages[*]}" >&2
    exit 1
  fi
fi

for command_name in "${required[@]}"; do
  if ! command -v "$command_name" >/dev/null 2>&1; then
    echo "Required command '$command_name' is still unavailable after dependency installation." >&2
    exit 1
  fi
done

qt_modules_ready || { echo "Qt Quick or Qt Wayland runtime modules are unavailable." >&2; exit 1; }

"$ROOT/bin/build"

mkdir -p "$BIN_DIR" "$LIB_DIR" "$APP_DIR" "$ICON_DIR"
# Refresh the action helper so an older installed script gains native UI adapters.
install -m 755 "$ROOT/qr-handler" "$legacy"
install -m 755 "$ROOT/build/qr-handler" "$BIN_DIR/qr-handler"
install -m 644 "$ROOT/assets/qr-handler.png" "$icon"
sha256sum "$BIN_DIR/qr-handler" | cut -d ' ' -f 1 > "$OWNERSHIP_MARKER"
sed "s|^Exec=.*|Exec=$BIN_DIR/qr-handler|" "$ROOT/qr-handler.desktop" > "$desktop"
chmod 644 "$desktop"

command -v gtk-update-icon-cache >/dev/null 2>&1 && \
  gtk-update-icon-cache -q "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
command -v update-desktop-database >/dev/null 2>&1 && \
  update-desktop-database "$APP_DIR" 2>/dev/null || true
"$ROOT/bin/omarchy-icons" install
"$ROOT/bin/omarchy-menu" install || true

cat <<EOF
Installed QR Handler.
  Launch it with Super+Space and search for QR Handler, or run:
  $BIN_DIR/qr-handler
EOF
