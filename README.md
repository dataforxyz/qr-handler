# QR Handler

A small, keyboard-driven QR-code menu for **Wayland / Hyprland** desktops
(built on [Omarchy](https://omarchy.org), but works on any Wayland setup with
the listed tools). Launch it from your app launcher and:

- 📤 **Show your Wi-Fi login QR** — renders the network you're on as a QR code
  with the SSID and password printed underneath, and copies the password to your
  clipboard.
- 📷 **Connect to Wi-Fi by scanning a QR with your camera** — live preview,
  auto-connects.
- 🖥️ **Connect to Wi-Fi by scanning a QR already on your screen** — rubber-band
  select it.
- 🔎 **Read any QR (camera or on-screen), no action** — decodes it, copies it,
  and tells you what it is (Wi-Fi, URL, contact, OTP secret, …) with a suggestion.
- ✍️ **Create a QR code** — choose Wi-Fi, website/link, plain text, email,
  phone call, SMS, or contact card.

Wi-Fi connect/share uses **NetworkManager** (`nmcli`), as used by Omarchy Quattro.
QR creation and inspection are generic. Menus use Omarchy’s native picker, with
Walker is needed only as a fallback on older Omarchy releases or other desktops.

## Screenshot

A generated Wi-Fi QR with the credentials captioned below it:

```
┌───────────────────┐
│   ▄▄▄▄  ▄  ▄▄▄▄    │
│   █  █ ▄▄█ █  █    │   (QR code)
│   ▀▀▀▀ █▀█ ▀▀▀▀    │
└───────────────────┘
  Network:   MyWifi
  Password:  hunter2
```

## Install

```bash
git clone https://github.com/dataforxyz/qr-handler
cd qr-handler
./install.sh
```

The `main` branch targets Omarchy Quattro and NetworkManager. The previous version is preserved
as [`archive/pre-quattro-20261115`](https://github.com/dataforxyz/qr-handler/tree/archive/pre-quattro-20261115).
To inspect that historical version, run `git switch --detach archive/pre-quattro-20261115` after
cloning. It is an archive, not a maintained branch.

This copies `qr-handler` to `~/.local/bin/` and a launcher entry to
`~/.local/share/applications/`. Search **"qr"** in your launcher (via
Super+Space) to run it. Uninstall with `./uninstall.sh`.

On Omarchy, the installer also adds the icon to the Papercraft and Arcade icon
sets (`~/.config/omarchy/icons/<set>/qr-handler.svg.tpl`), so it is redrawn in
your theme's colors whenever you switch themes or `omarchy icons set`. With the
`original` set, or on other desktops, the plain QR icon is used.

## Dependencies

Arch package names:

```bash
sudo pacman -S --needed qrencode zbar grim slurp imv imagemagick wl-clipboard libnotify networkmanager
```

| Tool | Used for |
|------|----------|
| `qrencode` | generating QR codes |
| `zbar` (`zbarimg`, `zbarcam`) | decoding from screen / camera |
| `grim` + `slurp` | capturing an on-screen QR region |
| `imv` | displaying generated QR codes |
| `imagemagick` (`magick`) | captioning the QR with SSID/password |
| `wl-clipboard` (`wl-copy`) | copying passwords / generated payloads / decoded text |
| `libnotify` (`notify-send`) | success / failure notifications |
| `networkmanager` (`nmcli`) | Wi-Fi connection and active-profile credential access |
| `omarchy-menu-select` + `omarchy-menu-input` | native menus supplied by Omarchy Quattro; Walker is the fallback on older releases or other desktops |

The caption font is whatever `fc-match` resolves for `JetBrainsMono:bold`,
falling back to your system monospace.

## Notes

- **Sharing your current Wi-Fi credential** reads the active NetworkManager
  profile using `nmcli --show-secrets`. NetworkManager applies its normal access
  checks; the tool does not read root-owned profile files directly. If the saved
  password is unavailable, enter it manually. Open networks need no password.
  WPA personal and SAE profiles are supported for sharing; enterprise profiles
  require their normal setup. A saved 64-hex WPA key is shared as stored; some QR
  readers may still require the original password.
- Wi-Fi joins support hidden networks and escaped network names/passwords. Only
  the explicit connect actions change the connection; inspecting a QR does not.
- Generated QR images (including credentials) are removed when the image viewer
  exits. Screen captures are removed after decoding. Shared passwords remain in
  the clipboard until replaced or cleared.
- Camera defaults to `/dev/video0`. Edit the script if your webcam is elsewhere.
- Designed for installs where `~/.local/bin` is on `PATH`.

## License

MIT — see [LICENSE](LICENSE).

## Development checks

Run `for f in qr-handler install.sh uninstall.sh; do bash -n "$f"; done`,
`xmllint --noout icons/*/*.svg.tpl` and
`python3 tests/test_networkmanager.py`. The tests use synthetic profiles and
mocked commands; they do not read saved Wi-Fi secrets, connect to networks,
or open camera/display windows. Real camera scanning and Wi-Fi joining still
need a hands-on check.
