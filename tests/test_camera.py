#!/usr/bin/env python3
"""Check camera settings and restoration with a fake V4L2 driver and preview."""

import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time


HELPER = Path(__file__).resolve().parents[1] / "qr-handler"
DRIVER = """#!/usr/bin/env bash
case "$3" in
  --list-ctrls)
    if [[ ${NO_EXPOSURE:-} != 1 ]]; then
      printf '%s\n' ' auto_exposure 0x00000001 (menu): min=0 max=3 default=3 value=3'
      printf '%s\n' ' exposure_time_absolute 0x00000002 (int): min=2 max=1250 step=1 default=156 value=156'
    fi
    ;;
  --set-ctrl=*) printf '%s\n' "$3" >>"$DRIVER_LOG" ;;
esac
"""
PREVIEW = """#!/usr/bin/env bash
printf '%s\n' "$@" >>"$PREVIEW_LOG"
if [[ ${WAIT_FOR_CANCEL:-} == 1 ]]; then
  exec sleep 60
fi
if [[ ${WAIT_FOR_ADAPTIVE:-} == 1 ]]; then
  for ((attempt = 0; attempt < 120; attempt++)); do
    if grep -q -- '--set-ctrl=exposure_time_absolute=200' "$DRIVER_LOG" 2>/dev/null; then
      printf 'synthetic QR\n'
      exit 0
    fi
    sleep 0.05
  done
  exit 1
fi
printf 'synthetic QR\n'
"""


def main():
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        for name, script in (("v4l2-ctl", DRIVER), ("zbarcam", PREVIEW)):
            path = root / name
            path.write_text(script)
            path.chmod(0o755)
        driver_log = root / "driver.log"
        preview_log = root / "preview.log"
        env = dict(os.environ, PATH=f"{root}:{os.environ['PATH']}",
                   DRIVER_LOG=str(driver_log), PREVIEW_LOG=str(preview_log))
        command = [HELPER, "_camera", "/dev/null"]
        restored = ["--set-ctrl=exposure_time_absolute=156", "--set-ctrl=auto_exposure=3"]

        auto = subprocess.run(command + ["auto", "1280x720"], env=env, capture_output=True,
                              timeout=5, check=True)
        assert auto.stdout == b"synthetic QR\n"
        assert "--prescale=1280x720" in preview_log.read_text().splitlines()
        assert not driver_log.exists()

        glare = subprocess.run(command + ["glare"], env=env, capture_output=True,
                               timeout=5, check=True)
        assert glare.stdout == b"synthetic QR\n"
        assert driver_log.read_text().splitlines() == [
            "--set-ctrl=auto_exposure=1", "--set-ctrl=exposure_time_absolute=30", *restored,
        ]

        driver_log.unlink()
        preview_log.unlink()
        preview = subprocess.Popen(command + ["low-light"], env=dict(env, WAIT_FOR_CANCEL="1"),
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   start_new_session=True)
        try:
            deadline = time.monotonic() + 5
            while not preview_log.exists() and time.monotonic() < deadline:
                time.sleep(0.02)
            assert preview_log.exists()
            os.killpg(preview.pid, signal.SIGTERM)
            preview.communicate(timeout=5)
        finally:
            if preview.poll() is None:
                os.killpg(preview.pid, signal.SIGKILL)
                preview.wait(timeout=5)
        assert driver_log.read_text().splitlines() == [
            "--set-ctrl=auto_exposure=1", "--set-ctrl=exposure_time_absolute=200", *restored,
        ]

        driver_log.unlink()
        preview_log.unlink()
        unsupported = subprocess.run(command + ["glare"], env=dict(env, NO_EXPOSURE="1"),
                                     capture_output=True, timeout=5)
        assert unsupported.returncode != 0
        assert b"Manual exposure is unavailable" in unsupported.stderr
        assert not driver_log.exists() and not preview_log.exists()

        immediate = subprocess.run(command, env=env, capture_output=True, timeout=5, check=True)
        assert immediate.stdout == b"synthetic QR\n"
        assert not driver_log.exists()
        preview_log.unlink()

        adaptive = subprocess.run(command, env=dict(env, WAIT_FOR_ADAPTIVE="1"),
                                  capture_output=True, timeout=9, check=True)
        assert adaptive.stdout == b"synthetic QR\n"
        assert preview_log.read_text().splitlines().count("/dev/null") == 1
        assert driver_log.read_text().splitlines() == [
            "--set-ctrl=auto_exposure=1", "--set-ctrl=exposure_time_absolute=30",
            "--set-ctrl=exposure_time_absolute=200", *restored,
        ]
    print("PASS: adaptive exposure, single preview, fixed presets, resolution, and restoration")


if __name__ == "__main__":
    main()
