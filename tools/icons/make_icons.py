#!/usr/bin/env python3
"""elcpp Studio 应用图标生成：扁平化，取主题主色 #4A6682，主体是三层"层叠"横条。

同一份几何同时产出 SVG 与各尺寸 PNG / Windows ICO，避免两套源各自漂移。
用法： python make_icons.py
"""
import os
from PIL import Image, ImageDraw

SIZE = 1024                      # 设计基准尺寸，其余按比例缩放
PRIMARY = (74, 102, 130, 255)    # #4A6682，themes/base.json 的 color.primary
LAYER_TINTS = [(255, 255, 255, 255), (216, 226, 236, 255), (174, 191, 209, 255)]
BG_RADIUS = 224                  # 圆角半径：22%
LAYER_W, LAYER_H = 600, 210       # 单层菱形的宽高
LAYER_GAP = -70                  # 负间距让三层咬合，与应用内 layers 图标同构

OUT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "res", "icons")
PNG_SIZES = [16, 24, 32, 48, 64, 128, 256, 512, 1024]
ICO_SIZES = [16, 24, 32, 48, 64, 128, 256]


def layer_centers():
    """三层菱形整体垂直居中：返回每层的中心 y"""
    total = LAYER_H * 3 + LAYER_GAP * 2
    top = (SIZE - total) // 2
    return [top + i * (LAYER_H + LAYER_GAP) + LAYER_H // 2 for i in range(3)]


def rhombus(cx: float, cy: float):
    """菱形顶点：上、右、下、左"""
    return [(cx, cy - LAYER_H // 2), (cx + LAYER_W // 2, cy),
            (cx, cy + LAYER_H // 2), (cx - LAYER_W // 2, cy)]


def render() -> Image.Image:
    img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([0, 0, SIZE - 1, SIZE - 1], radius=BG_RADIUS, fill=PRIMARY)
    for cy, tint in zip(layer_centers(), LAYER_TINTS):
        d.polygon(rhombus(SIZE / 2, cy), fill=tint)
    return img


def write_svg(path: str) -> None:
    """与位图完全同几何的矢量版：方便设计工具二次编辑"""
    def hexa(c):
        return "#%02X%02X%02X" % c[:3]
    parts = [
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024" width="1024" height="1024">',
        '  <title>elcpp Studio</title>',
        '  <rect width="1024" height="1024" rx="%d" fill="%s"/>' % (BG_RADIUS, hexa(PRIMARY)),
    ]
    for cy, tint in zip(layer_centers(), LAYER_TINTS):
        pts = rhombus(SIZE / 2, cy)
        parts.append('  <polygon points="%s" fill="%s"/>'
                     % (" ".join("%d,%d" % p for p in pts), hexa(tint)))
    parts.append("</svg>")
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(parts) + "\n")


def main() -> None:
    os.makedirs(OUT_DIR, exist_ok=True)
    base = render()
    write_svg(os.path.join(OUT_DIR, "elcpp-studio.svg"))
    for size in PNG_SIZES:
        base.resize((size, size), Image.LANCZOS).save(
            os.path.join(OUT_DIR, "elcpp-studio-%d.png" % size), optimize=True)
    # ICO 里塞多尺寸，Windows 会按显示场景自动挑
    base.save(os.path.join(OUT_DIR, "elcpp-studio.ico"), sizes=[(s, s) for s in ICO_SIZES])
    print("已生成 PNG %d 个 + ICO + SVG -> %s" % (len(PNG_SIZES), os.path.normpath(OUT_DIR)))


if __name__ == "__main__":
    main()
