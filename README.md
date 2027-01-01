# QR Handler

Scan, create, and share QR codes in a desktop app for **Omarchy Quattro**. The
window follows your Omarchy theme and uses NetworkManager for Wi-Fi.

[![Omarchy Plugin Marketplace](https://img.shields.io/badge/Omarchy-Plugin_Marketplace-blue)](https://plugins.omarchy.org/plugin.html?id=dataforxyz.qr-handler)

![QR Handler generating a QR code for example.org in its Create workspace](assets/screenshot.png)

## Install on Omarchy

```bash
git clone https://github.com/dataforxyz/qr-handler.git
cd qr-handler
./bin/install
```

The installer builds an Arch package from the checkout and installs it and any
missing dependencies with pacman. It also removes QR Handler files from a
previous per-user install so the launcher uses the new package. To launch,
press **Super+Space**, search for **QR Handler**, and press Enter. You can also
run `qr-handler`.

- **Update** from the same checkout with `git pull --ff-only && ./bin/install`.
- **Uninstall** with
  `sudo pacman -R qr-handler && ./bin/omarchy-icons remove && ./bin/omarchy-menu remove`.
- **Install for your user** with `./install.sh` if you already have the
  dependencies or prefer to keep the app under `~/.local`. Run the same
  script again to update, and `./uninstall.sh` to remove it.

On Omarchy, both installers also add the icon to the Papercraft and Arcade icon
sets (`~/.config/omarchy/icons/<set>/qr-handler.svg.tpl`), so it is redrawn in
your theme's colors whenever you switch themes or `omarchy icons set`. With the
`original` set, or on other desktops, the plain QR icon is used.

## Install as an Omarchy plugin

QR Handler also comes as an Omarchy bar plugin:

```bash
omarchy plugin add https://github.com/dataforxyz/qr-handler.git --enable
```

The QR button is hidden by default. Open QR Handler from the launcher and
enable **Settings → Show icon in Omarchy bar**. If you only installed the
plugin, run `~/.config/omarchy/plugins/dataforxyz.qr-handler/bin/plugin-setup`
first to install the app.
Click the button to open QR Handler. The first time,
or whenever you right-click it, it asks before building and installing the app
from the plugin's checkout with `./bin/install`. To update, run
`omarchy plugin update dataforxyz.qr-handler`, then right-click the button.

To remove everything, run `sudo pacman -R qr-handler`, then
`~/.config/omarchy/plugins/dataforxyz.qr-handler/bin/omarchy-icons remove` and
`~/.config/omarchy/plugins/dataforxyz.qr-handler/bin/omarchy-menu remove`, then
`omarchy plugin remove dataforxyz.qr-handler`.

## Use QR Handler

| Workspace | What you can do |
| --- | --- |
| **Scan** | Select a screen region or use the camera. Inspect and copy the decoded contents. For a Wi-Fi code, choose **Join Wi-Fi** to connect. |
| **Create** | Make codes for links, text, Wi-Fi, email, phone, SMS, or contacts. The code appears as soon as you choose **Generate QR code**. |
| **Share Wi-Fi** | Generate a code for the current network or search saved NetworkManager Wi-Fi profiles. Show or copy its password on demand, or enter network details manually. |

Recent Scan and Create results appear beside the result or preview when space
allows. Select an item to reopen it. **History** opens the full list of up to
50 results and offers **Clear history** for the current tab. History is
stored locally. Wi-Fi and authenticator QR payloads are excluded.

Choose **Enlarge QR code** if a dense QR is difficult to scan.

**Settings** brings together the camera device, exposure, and resolution, with
controls to clear Scan and Create history independently. Camera preferences
are saved locally. The window follows Omarchy's theme and language.

Camera scans start with the camera’s normal exposure. If the code takes time
to read, **Adaptive** cycles through shorter and longer exposures about every
half second on supported V4L2 cameras. The preview keeps running, and the app
restores the original exposure when the scan ends. **Scan → Camera settings**
also offers fixed exposure presets and a resolution request for the next scan.
The app selects the first available camera by default. **Camera settings** lists
detected cameras and offers **Custom device…** for a specific path. For screen capture, use a Wayland compositor that supports `grim`
and `slurp`, such as Hyprland.

Scan results stay in the window until you scan again, switch workflows, or close
the app. Links never open automatically. The desktop app keeps QR images and
screen captures in memory. NetworkManager applies its usual access rules when
the app requests a saved Wi-Fi password. Sharing supports open, WPA-Personal,
and SAE profiles. Enterprise Wi-Fi still uses its normal setup. Joining a
network from a code uses NetworkManager inside the app. If a saved profile
matches, the app tests the QR password on a temporary copy. It updates the
saved profile or saves a new one only after connecting. The password never
appears in a command line.

The window supports English and Spanish and follows the language set in
Omarchy. Other languages fall back to English.

### Keyboard shortcuts

| Key | Action |
| --- | --- |
| `Alt+1` / `Alt+2` / `Alt+3` | Scan / Create / Share Wi-Fi |
| `Ctrl+Enter` | Select screen area, generate a QR, or show the current network |
| `Ctrl+Shift+C` | Copy QR contents |
| `Esc` | Cancel camera scanning or close a dialog |
| `F1` or `?` | Show shortcuts |
| `Ctrl+Q` or `Q` | Quit |

Single-letter shortcuts work outside text fields.

### Omarchy launcher triggers

The installers add these actions to the Omarchy menu under **Super+Space ›
Trigger › QR Handler**, and they are searchable from Super+Space. The rows from
[omarchy-menu.jsonc](omarchy-menu.jsonc) go between marker comments in
`~/.config/omarchy/extensions/omarchy-menu.jsonc`. Updates replace only that
block and uninstall removes it. If you already copied the rows in yourself,
the installer leaves them alone, and it leaves files it cannot edit safely
unchanged with a note. The rows hide themselves while `qr-handler` is not
installed.

| Trigger | Opens directly to |
| --- | --- |
| **Share My Wi-Fi** | QR for the current network |
| **Share Saved Wi-Fi** | Searchable saved-network picker |
| **Scan Wi-Fi** | Camera scan for a Wi-Fi QR code. Choose **Join Wi-Fi** to connect. |
| **Scan QR with Camera** | Camera scan using your saved settings |
| **Scan QR from Screen** | Screen area selection |
| **Create QR Code** | Create form |

## Development

```bash
./bin/build
./build/qr-handler
for script in qr-handler install.sh uninstall.sh bin/build bin/install bin/omarchy-icons bin/plugin-setup; do
  bash -n "$script" || break
done
python3 tests/test_networkmanager.py
python3 tests/test_camera.py
python3 tests/test_wifi_qr.py
perl -c bin/omarchy-menu
python3 tests/test_omarchy_menu.py
xmllint --noout icons/*/*.svg.tpl
omarchy plugin validate .
```

The native window uses Qt 6 Quick, `qrencode`, ZBar, `grim`, `slurp`, and
NetworkManager. The existing action arguments, such as `qr-handler share` and
`qr-handler inspect-screen`, still use the original shell workflows and their
viewer, clipboard, and notification tools. Run `qr-handler open` for the desktop
window.

The [pre-Quattro archive](https://github.com/dataforxyz/qr-handler/tree/archive/pre-quattro-20261115)
is available for older setups.

[MIT license](LICENSE)
