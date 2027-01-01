#!/usr/bin/env python3
"""Verify native QR decoder against washed-out, blurred, glare, tilted, and inverted QR codes."""

from pathlib import Path
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "build" / "qr-handler"
PAYLOAD = "WIFI:T:WPA;S:CoffeeShop-5G;P:correct-horse-battery-staple;;"


def decode(image: Path) -> str:
    proc = subprocess.run([APP, "_decode-image", str(image)], capture_output=True, text=True, timeout=10)
    assert proc.returncode == 0, f"failed to decode {image.name}: rc={proc.returncode} err={proc.stderr!r}"
    return proc.stdout.rstrip("\n")


def main():
    assert APP.exists(), f"Build {APP} first with ./bin/build"
    im = shutil.which("magick") or shutil.which("convert")
    assert im, "ImageMagick is required for decoder tests"

    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        clean = tmp / "clean.png"
        subprocess.run(["qrencode", "-o", str(clean), "-s", "8", "-m", "4", PAYLOAD], check=True)

        cases = [("clean", clean)]

        # 1. Severely washed out / overexposed (luma squashed to 195..245)
        washed = tmp / "washed_out.png"
        subprocess.run([im, str(clean), "+level", "78%,96%", str(washed)], check=True)
        cases.append(("washed_out", washed))

        # 2. Washed out + median blur (simulates v4l2-relayd 720p + videomedian)
        blurred = tmp / "blurred_washed.png"
        subprocess.run([im, str(clean), "-resize", "65%", "-statistic", "Median", "3x3",
                        "+level", "68%,94%", str(blurred)], check=True)
        cases.append(("blurred_washed", blurred))

        # 3. Inverted dark-mode QR code (white modules on black background)
        inverted = tmp / "inverted.png"
        subprocess.run([im, str(clean), "-negate", str(inverted)], check=True)
        cases.append(("inverted", inverted))

        # 4. Uneven glare gradient across a QR code embedded in a dark 1280x720 room frame
        glare = tmp / "room_glare.png"
        subprocess.run([
            im, "-size", "1280x720", "xc:#181818",
            "(", str(clean), "-resize", "260x260", "+level", "65%,98%", ")",
            "-gravity", "center", "-composite",
            "(", "-size", "1280x720", "radial-gradient:rgba(255,255,255,0.45)-rgba(255,255,255,0)", ")",
            "-compose", "screen", "-composite",
            str(glare),
        ], check=True)
        cases.append(("room_glare", glare))

        # 5. Perspective-tilted phone screen QR code
        tilted = tmp / "tilted.png"
        subprocess.run([
            im, str(clean), "-bordercolor", "white", "-border", "30",
            "-virtual-pixel", "white",
            "-distort", "Perspective", "0,0 20,10  300,0 280,28  0,300 5,285  300,300 295,270",
            "+level", "55%,95%",
            str(tilted),
        ], check=True)
        cases.append(("tilted", tilted))

        for label, path in cases:
            got = decode(path)
            assert got == PAYLOAD, f"{label}: expected {PAYLOAD!r}, got {got!r}"
            # Compare against zbarimg for diagnostics (informational only)
            zb = subprocess.run(["zbarimg", "-q", "--raw", str(path)], capture_output=True, text=True)
            zb_ok = zb.returncode == 0 and zb.stdout.strip() == PAYLOAD
            print(f"  {label:16s}: native=PASS  (zbarimg={'PASS' if zb_ok else 'FAIL'})")

    print("PASS: native multi-pass QR decoder handled all degraded cases")


if __name__ == "__main__":
    main()
