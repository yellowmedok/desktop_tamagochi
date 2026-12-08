#!/usr/bin/env python3
"""Конвертує PNG-спрайти в C-масиви RGB565 для прошивки (Adafruit GFX / GC9A01A).

Використання:
    python3 tools/png_to_header.py assets/sprites firmware/frog_sprites.h frog

Потрібен Pillow:  pip install pillow
"""
import os
import sys
from PIL import Image

ORDER = ["happy_open", "happy_blink", "sad", "hungry", "sleep", "rain", "snow", "eat", "play"]


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def main(src, out, prefix):
    guard = os.path.basename(out).upper().replace(".", "_").replace("-", "_")
    lines = [
        f"#pragma once",
        f"// Автоматично згенеровано tools/png_to_header.py. Не редагувати вручну.",
        f"// Спрайти {prefix}: RGB565, {len(ORDER)} станів, чорний фон = 0x0000.",
        "#include <Arduino.h>",
        "",
    ]
    w = h = None
    for name in ORDER:
        im = Image.open(os.path.join(src, name + ".png")).convert("RGB")
        if w is None:
            w, h = im.size
            lines.append(f"#define {prefix.upper()}_SPRITE_W {w}")
            lines.append(f"#define {prefix.upper()}_SPRITE_H {h}")
            lines.append("")
        assert im.size == (w, h), f"{name}: розмір {im.size}, очікувався {(w, h)}"
        vals = [rgb565(*im.getpixel((x, y))) for y in range(h) for x in range(w)]
        lines.append(f"static const uint16_t spr_{prefix}_{name}[{w * h}] PROGMEM = {{")
        for i in range(0, len(vals), 12):
            lines.append("  " + ", ".join(f"0x{v:04X}" for v in vals[i:i + 12]) + ",")
        lines.append("};")
        lines.append("")

    lines.append(f"enum {prefix.capitalize()}Sprite {{")
    for name in ORDER:
        lines.append(f"  SPR_{prefix.upper()}_{name.upper()},")
    lines.append(f"  SPR_{prefix.upper()}_COUNT")
    lines.append("};")
    lines.append("")
    lines.append(f"static const uint16_t* const {prefix}_sprites[SPR_{prefix.upper()}_COUNT] = {{")
    for name in ORDER:
        lines.append(f"  spr_{prefix}_{name},")
    lines.append("};")
    lines.append("")
    lines.append("/* Приклад використання (Adafruit_GC9A01A tft):")
    lines.append(f"   tft.drawRGBBitmap(72, 72, {prefix}_sprites[SPR_{prefix.upper()}_HAPPY_OPEN],")
    lines.append(f"                     {prefix.upper()}_SPRITE_W, {prefix.upper()}_SPRITE_H);")
    lines.append("   (72, 72) = по центру екрана 240x240; зсувайте за потреби. */")
    open(out, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    print("OK:", out, f"({os.path.getsize(out) // 1024} КБ)")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
