"""Makes the app icons from the drawings in art/.

python tools/make_icons.py   (needs Pillow, and Chrome or Edge to draw the SVG files;
                              set CHROME to its path if it is not found)

art/icon.svg         the icon: a key with ⌘ behind a key with the M
art/icon-small.svg   the key with the M alone, for 16 and 20 pixels
art/icon-mono.svg    one colour, for the themed icons of Android 13

Writes:
  windows/tsf/more_keyboard.ico                     the input method's icon (in the DLL)
  windows/install/wizard.png                        the picture on the last page of the setup
  docs/images/icon.png                              for README.md
  android/app/src/main/res/drawable-nodpi/ic_launcher_fg.png     adaptive icon: the keys
  android/app/src/main/res/drawable-nodpi/ic_launcher_mono.png   the same in one colour
  android/app/src/main/res/drawable/ic_launcher_bg.xml           adaptive icon: the gradient
"""
import math
import os
import pathlib
import re
import shutil
import subprocess
import tempfile

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parent.parent
ART = ROOT / "art"
RES = ROOT / "android" / "app" / "src" / "main" / "res"
SIDE = 1024  # of the drawings
RADIUS = 230
SMALL = (16, 20)
BACKGROUND = re.compile(r"<rect id='bg'[^>]*/>")


def browser():
    places = [os.environ.get("CHROME"), shutil.which("chrome"), shutil.which("google-chrome"), shutil.which("chromium")]
    for base in ("ProgramFiles", "ProgramFiles(x86)", "LocalAppData"):
        if os.environ.get(base):
            places.append(os.environ[base] + r"\Google\Chrome\Application\chrome.exe")
            places.append(os.environ[base] + r"\Microsoft\Edge\Application\msedge.exe")
    return next(p for p in places if p and pathlib.Path(p).exists())


def render(svg):
    """The drawing with a transparent background, SIDE x SIDE."""
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        folder = pathlib.Path(folder)
        page = folder / "icon.html"
        page.write_text("<!DOCTYPE html><meta charset='utf-8'><style>*{margin:0}svg{display:block}</style>" + svg,
                        encoding="utf-8")
        out = folder / "icon.png"
        subprocess.run([browser(), "--headless", "--disable-gpu", "--hide-scrollbars", "--force-device-scale-factor=1",
                        f"--user-data-dir={folder / 'profile'}", "--default-background-color=00000000",
                        f"--window-size={SIDE},{SIDE}", f"--screenshot={out}", page.as_uri()],
                       check=True, stderr=subprocess.DEVNULL, stdout=subprocess.DEVNULL, timeout=120)
        return Image.open(out).convert("RGBA")


def rounded(im, scale=4):
    big = Image.new("L", (SIDE * scale, SIDE * scale), 0)
    ImageDraw.Draw(big).rounded_rectangle((0, 0, big.width - 1, big.height - 1), radius=RADIUS * scale, fill=255)
    out = im.copy()
    out.putalpha(big.resize(im.size, Image.LANCZOS))
    return out


def layer(im, solid=None, size=432):
    """A 108 dp layer; what is drawn stays inside the 66 dp circle that every launcher shows."""
    alpha = (solid or im).getchannel("A").point(lambda a: 255 if a > 200 else 0)  # without the shadows
    left, top, right, bottom = alpha.getbbox()
    cx, cy = (left + right) / 2, (top + bottom) / 2
    px = alpha.load()
    reach = max(math.hypot(x - cx, y - cy) for y in range(top, bottom, 2) for x in range(left, right, 2) if px[x, y])
    scale = size * 33 / 108 / reach
    half = size / 2 / scale
    return im.transform((size * 2, size * 2), Image.AFFINE,
                        (half / size, 0, cx - half, 0, half / size, cy - half), Image.BICUBIC).resize((size, size), Image.LANCZOS)


def main():
    svg = (ART / "icon.svg").read_text(encoding="utf-8")
    assert BACKGROUND.search(svg)
    full = rounded(render(svg))
    small = rounded(render((ART / "icon-small.svg").read_text(encoding="utf-8")))

    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    frames = [(small if s in SMALL else full).resize((s, s), Image.LANCZOS) for s in sizes]
    frames[-1].save(ROOT / "windows" / "tsf" / "more_keyboard.ico", sizes=[(s, s) for s in sizes],
                    append_images=frames[:-1])
    full.resize((192, 192), Image.LANCZOS).save(ROOT / "docs" / "images" / "icon.png", optimize=True)

    picture = Image.new("RGB", (492, 942), "#EEF1FB")
    big = full.resize((300, 300), Image.LANCZOS)
    picture.paste(big, ((492 - 300) // 2, (942 - 300) // 2), big)
    picture.save(ROOT / "windows" / "install" / "wizard.png", optimize=True)

    layer(render(BACKGROUND.sub("", svg))).save(RES / "drawable-nodpi" / "ic_launcher_fg.png", optimize=True)
    layer(render((ART / "icon-mono.svg").read_text(encoding="utf-8"))).save(
        RES / "drawable-nodpi" / "ic_launcher_mono.png", optimize=True)

    start, end = re.findall(r"stop-color='(#\w+)'", re.search(r"<linearGradient id='g'.*?</linearGradient>", svg)[0])
    (RES / "drawable" / "ic_launcher_bg.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        "<!-- Made by tools/make_icons.py. -->\n"
        '<shape xmlns:android="http://schemas.android.com/apk/res/android">\n'
        f'    <gradient android:angle="315" android:startColor="{start}" android:endColor="{end}" />\n'
        "</shape>\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
