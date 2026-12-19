#!/usr/bin/env python3
"""Verify plugin/BarWidget.qml quotes plugin-setup safely across both shell layers."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
BAR_WIDGET = ROOT / "plugin" / "BarWidget.qml"

# Mirrors /usr/share/omarchy/bin/omarchy-launch-floating-terminal-with-presentation,
# which joins its arguments into a bash -c presentation script.
FAKE_PRESENTATION_LAUNCHER = """#!/usr/bin/env bash
set -euo pipefail
cmd="$*"
presentation_script="true; $cmd; code=\\$?; exit \\$code"
exec bash -c "$presentation_script"
"""

FAKE_SETUP = """#!/usr/bin/env bash
printf '%s\\n' "$0" >> "$SETUP_LOG"
"""

FAKE_APP = """#!/usr/bin/env bash
printf '%s\\n' "$*" >> "$APP_LOG"
"""

QS_COMMONS_QMDIR = """module qs.Commons
Stub 1.0 Stub.qml
"""
STUB_COMMONS = "import QtQuick\nQtObject {}\n"
QS_UI_QMDIR = """module qs.Ui
BarWidget 1.0 BarWidget.qml
BarIconButton 1.0 BarIconButton.qml
"""

STUB_BAR_WIDGET = """import QtQuick
Item {
  property string moduleName: ""
  property var bar: null
  function setting(key, fallback) { return fallback }
}
"""

STUB_BAR_ICON_BUTTON = """import QtQuick
Item {
  property var bar: null
  property string text: ""
  property string tooltipText: ""
  signal pressed(int mouseButton)
}
"""

HARNESS_QML = """import QtQuick

Item {
  id: harness
  property var commands: []
  property var fakeBar: QtObject {
    function run(command) {
      harness.commands.push(command)
    }
  }

  Component.onCompleted: {
    const component = Qt.createComponent(widgetUrl)
    if (component.status !== Component.Ready) {
      console.error("LOAD_ERROR:" + component.errorString())
      Qt.exit(1)
      return
    }
    const widget = component.createObject(harness, { bar: harness.fakeBar })
    if (!widget) {
      console.error("CREATE_ERROR")
      Qt.exit(1)
      return
    }
    const button = widget.children[0]
    button.pressed(Qt.LeftButton)
    button.pressed(Qt.RightButton)
    console.log("COMMANDS_JSON:" + JSON.stringify({
      setup: widget.setup,
      setupCommand: widget.setupCommand,
      left: harness.commands[0],
      right: harness.commands[1]
    }))
    Qt.callLater(Qt.quit)
  }
}
"""


def find_qml_runner():
    for candidate in ("qml6", "qml"):
        found = shutil.which(candidate)
        if found:
            return found
    raise RuntimeError("Qt 6 qml runner (qml6/qml) not found on PATH")


def load_widget_commands(qml_runner: str, imports_dir: Path, widget_path: Path) -> dict:
    harness = imports_dir / "Harness.qml"
    harness.write_text(
        HARNESS_QML.replace("widgetUrl", json.dumps(widget_path.as_uri())),
        encoding="utf-8",
    )
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["QT_FORCE_STDERR_LOGGING"] = "1"
    env["QT_LOGGING_RULES"] = "qt.qml.connections=false"
    env["XDG_CACHE_HOME"] = str(imports_dir / "cache")
    proc = subprocess.run(
        [qml_runner, "-I", str(imports_dir), str(harness)],
        env=env,
        capture_output=True,
        text=True,
        timeout=15,
    )
    if proc.returncode != 0:
        raise AssertionError(
            f"qml runner failed (rc={proc.returncode}):\nstdout={proc.stdout}\nstderr={proc.stderr}"
        )
    for stream in (proc.stdout, proc.stderr):
        for line in stream.splitlines():
            if "COMMANDS_JSON:" in line:
                return json.loads(line.split("COMMANDS_JSON:", 1)[1])
    raise AssertionError(
        f"COMMANDS_JSON not found in qml output:\nstdout={proc.stdout}\nstderr={proc.stderr}"
    )


def populate_hermetic_bin(target: Path, launcher_src: Path, include_qr_handler: bool) -> None:
    target.mkdir(exist_ok=True)
    for tool in ("bash", "env", "touch"):
        resolved = shutil.which(tool)
        assert resolved, f"{tool} not found on PATH"
        link = target / tool
        if not link.exists():
            link.symlink_to(resolved)
    launcher = target / "omarchy-launch-floating-terminal-with-presentation"
    launcher.write_text(launcher_src.read_text(encoding="utf-8"), encoding="utf-8")
    launcher.chmod(0o755)
    if include_qr_handler:
        fake_app = target / "qr-handler"
        fake_app.write_text(FAKE_APP, encoding="utf-8")
        fake_app.chmod(0o755)


def run_bar_command(command: str, path_dir: Path, extra_env: dict) -> subprocess.CompletedProcess:
    # Mirrors Omarchy's Util.execDetached outer shell without sourcing host profiles
    # or exposing a host-installed /usr/bin/qr-handler.
    env = {
        "PATH": str(path_dir),
        "HOME": str(path_dir),
        **extra_env,
    }
    return subprocess.run(
        ["bash", "--noprofile", "--norc", "-c", command],
        env=env,
        capture_output=True,
        text=True,
        timeout=15,
    )


def main():
    qml_runner = find_qml_runner()
    with tempfile.TemporaryDirectory(prefix="qr-barwidget-test-") as tmp:
        root = Path(tmp)
        imports = root / "imports"
        (imports / "qs" / "Commons").mkdir(parents=True)
        (imports / "qs" / "Ui").mkdir(parents=True)
        (imports / "qs" / "Commons" / "qmldir").write_text(QS_COMMONS_QMDIR, encoding="utf-8")
        (imports / "qs" / "Commons" / "Stub.qml").write_text(STUB_COMMONS, encoding="utf-8")
        (imports / "qs" / "Ui" / "qmldir").write_text(QS_UI_QMDIR, encoding="utf-8")
        (imports / "qs" / "Ui" / "BarWidget.qml").write_text(STUB_BAR_WIDGET, encoding="utf-8")
        (imports / "qs" / "Ui" / "BarIconButton.qml").write_text(STUB_BAR_ICON_BUTTON, encoding="utf-8")

        launcher_template = root / "launcher.sh"
        launcher_template.write_text(FAKE_PRESENTATION_LAUNCHER, encoding="utf-8")
        stub_bin = root / "bin-uninstalled"
        populate_hermetic_bin(stub_bin, launcher_template, include_qr_handler=False)
        installed_bin = root / "bin-installed"
        populate_hermetic_bin(installed_bin, launcher_template, include_qr_handler=True)

        pwn_marker = root / "INJECTED"
        adversarial_dirs = [
            "simple-plugin",
            "dir with spaces",
            f"inject-$(touch {pwn_marker})-end",
            f"backtick-`touch {pwn_marker}`-end",
            f"semi;touch {pwn_marker}",
            f"a'b \"c\" $(touch {pwn_marker}) $HOME",
            "100% #hash ?glob *star &amp |pipe café",
            "line1\nline2",
        ]

        for label in adversarial_dirs:
            checkout = root / "checkouts" / label
            (checkout / "plugin").mkdir(parents=True)
            (checkout / "bin").mkdir(parents=True)
            widget_copy = checkout / "plugin" / "BarWidget.qml"
            shutil.copy2(BAR_WIDGET, widget_copy)
            setup_script = checkout / "bin" / "plugin-setup"
            setup_script.write_text(FAKE_SETUP, encoding="utf-8")
            setup_script.chmod(0o755)

            cmds = load_widget_commands(qml_runner, imports, widget_copy)
            assert cmds["setup"] == str(setup_script), (cmds["setup"], str(setup_script))

            setup_log = root / "setup.log"
            app_log = root / "app.log"
            setup_log.unlink(missing_ok=True)
            app_log.unlink(missing_ok=True)

            # Right-click always invokes plugin-setup through both shell layers.
            res = run_bar_command(
                cmds["right"],
                stub_bin,
                {"SETUP_LOG": str(setup_log), "APP_LOG": str(app_log)},
            )
            assert res.returncode == 0, f"{label!r} right-click failed: {res.stderr}"
            assert not pwn_marker.exists(), f"Shell injection executed for {label!r}!"
            assert setup_log.read_text(encoding="utf-8") == f"{setup_script}\n", (
                label,
                setup_log.read_text(encoding="utf-8"),
            )

            # Left-click when qr-handler is absent invokes plugin-setup safely.
            setup_log.unlink(missing_ok=True)
            res = run_bar_command(
                cmds["left"],
                stub_bin,
                {"SETUP_LOG": str(setup_log), "APP_LOG": str(app_log)},
            )
            assert res.returncode == 0, f"{label!r} left-click (uninstalled) failed: {res.stderr}"
            assert not pwn_marker.exists(), f"Shell injection executed on left-click for {label!r}!"
            assert setup_log.read_text(encoding="utf-8") == f"{setup_script}\n"

            # Left-click when qr-handler is installed runs `qr-handler open` instead.
            setup_log.unlink(missing_ok=True)
            res = run_bar_command(
                cmds["left"],
                installed_bin,
                {"SETUP_LOG": str(setup_log), "APP_LOG": str(app_log)},
            )
            assert res.returncode == 0, f"{label} left-click (installed) failed: {res.stderr}"
            assert not pwn_marker.exists()
            assert not setup_log.exists()
            assert app_log.read_text(encoding="utf-8").splitlines() == ["open"]

    print("PASS: BarWidget.qml quotes plugin-setup safely across both shell layers")


if __name__ == "__main__":
    main()
