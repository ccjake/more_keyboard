"""Makes the app icons from art/icon-source.jpg (a rounded dark square with "M+").

python tools/make_icons.py   (needs Pillow)

Writes:
  windows/tsf/more_keyboard.ico                     the input method's icon (in the DLL)
  android/app/src/main/res/drawable-nodpi/ic_launcher_fg.png   adaptive icon foreground: M+ alone
  android/app/src/main/res/drawable/ic_launcher_bg.xml         adaptive icon background: the gradient
"""
import math
import pathlib

from PIL import Image, ImageDraw, ImageFilter

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ROOT / "art" / "icon-source.jpg"


def lum(p):
    return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]


def find_square(im):
    """Bounds and corner radius of the dark rounded square."""
    w, h = im.size
    px = im.load()
    dark = lambda x, y: lum(px[x, y]) < 128
    mid = h // 2
    left = next(x for x in range(w) if dark(x, mid))
    right = next(x for x in range(w - 1, -1, -1) if dark(x, mid))
    top = next(y for y in range(h) if dark(w // 2, y))
    bottom = next(y for y in range(h - 1, -1, -1) if dark(w // 2, y))
    # Along the diagonal a rounded corner starts r * (1 - 1/sqrt 2) inside the bounds.
    t = next(t for t in range(min(right - left, bottom - top)) if dark(left + t, top + t))
    radius = t / (1 - 1 / math.sqrt(2))
    return left, top, right + 1, bottom + 1, radius


def rounded_mask(size, radius, scale=4):
    big = Image.new("L", (size[0] * scale, size[1] * scale), 0)
    ImageDraw.Draw(big).rounded_rectangle(
        (0, 0, big.width - 1, big.height - 1), radius=radius * scale, fill=255)
    return big.resize(size, Image.LANCZOS)


def fit_plane(samples):
    """Least squares c = a*x + b*y + d for each channel."""
    n = len(samples)
    sx = sum(s[0] for s in samples); sy = sum(s[1] for s in samples)
    sxx = sum(s[0] * s[0] for s in samples); syy = sum(s[1] * s[1] for s in samples)
    sxy = sum(s[0] * s[1] for s in samples)
    m = [[sxx, sxy, sx], [sxy, syy, sy], [sx, sy, n]]
    planes = []
    for c in range(3):
        v = [sum(s[0] * s[2][c] for s in samples), sum(s[1] * s[2][c] for s in samples),
             sum(s[2][c] for s in samples)]
        planes.append(solve3(m, v))
    return planes


def solve3(m, v):
    a = [row[:] + [v[i]] for i, row in enumerate(m)]
    for i in range(3):
        p = max(range(i, 3), key=lambda r: abs(a[r][i]))
        a[i], a[p] = a[p], a[i]
        for r in range(3):
            if r != i:
                f = a[r][i] / a[i][i]
                a[r] = [a[r][k] - f * a[i][k] for k in range(4)]
    return [a[i][3] / a[i][i] for i in range(3)]


def main():
    src = Image.open(SOURCE).convert("RGB")
    left, top, right, bottom, radius = find_square(src)
    square = src.crop((left, top, right, bottom))
    side = square.width
    print(f"square {left},{top}-{right},{bottom}, radius {radius:.0f}")

    # Windows: the rounded square itself, transparent outside.
    icon = square.convert("RGBA")
    icon.putalpha(rounded_mask(square.size, radius))
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    frames = [icon.resize((s, s), Image.LANCZOS) for s in sizes]
    ico = ROOT / "windows" / "tsf" / "more_keyboard.ico"
    frames[-1].save(ico, sizes=[(s, s) for s in sizes], append_images=frames[:-1])

    # Android: background gradient fitted to the square without the glyph and its border.
    px = square.load()
    inner = int(radius * 0.5)
    samples = []
    for y in range(inner, side - inner, 8):
        for x in range(inner, side - inner, 8):
            p = px[x, y]
            if max(p) < 90 and lum(p) < 70:
                samples.append((x / side, y / side, p))
    planes = fit_plane(samples)
    bg = lambda x, y: [planes[c][0] * x + planes[c][1] * y + planes[c][2] for c in range(3)]
    # Glyph pixels: clearly brighter than the background there.
    glyph = Image.new("RGBA", square.size, (0, 0, 0, 0))
    gp = glyph.load()
    for y in range(inner, side - inner):
        for x in range(inner, side - inner):
            p = px[x, y]
            b = bg(x / side, y / side)
            alpha = max((p[c] - b[c]) / (255 - b[c]) for c in range(3))
            if alpha <= 0.04:
                continue
            alpha = min(alpha, 1.0)
            color = tuple(int(max(0, min(255, b[c] + (p[c] - b[c]) / alpha))) for c in range(3))
            gp[x, y] = color + (int(alpha * 255),)
    box = glyph.getbbox()
    print(f"glyph {box}")
    glyph = glyph.crop(box)
    # 108 dp layer, 432 px; the glyph's corners stay inside the 66 dp safe circle.
    layer = 432
    width = layer * 46 / 108
    scale = width / glyph.width
    glyph = glyph.resize((round(glyph.width * scale), round(glyph.height * scale)), Image.LANCZOS)
    half_diag = math.hypot(glyph.width, glyph.height) / 2
    assert half_diag <= layer * 33 / 108, half_diag
    fg = Image.new("RGBA", (layer, layer), (0, 0, 0, 0))
    fg.alpha_composite(glyph, ((layer - glyph.width) // 2, (layer - glyph.height) // 2))
    out = ROOT / "android" / "app" / "src" / "main" / "res" / "drawable-nodpi"
    out.mkdir(parents=True, exist_ok=True)
    fg.save(out / "ic_launcher_fg.png", optimize=True)

    hexc = lambda c: "#%02X%02X%02X" % tuple(int(max(0, min(255, round(v)))) for v in c)
    start, end = hexc(bg(0, 1)), hexc(bg(1, 0))  # bottom left dark, top right light
    (ROOT / "android" / "app" / "src" / "main" / "res" / "drawable" / "ic_launcher_bg.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n'
        "<!-- Made by tools/make_icons.py. -->\n"
        '<shape xmlns:android="http://schemas.android.com/apk/res/android">\n'
        f'    <gradient android:angle="45" android:startColor="{start}" android:endColor="{end}" />\n'
        "</shape>\n", encoding="utf-8", newline="\n")
    print(f"background {start} -> {end}")


if __name__ == "__main__":
    main()
