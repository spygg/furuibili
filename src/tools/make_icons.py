# -*- coding: utf-8 -*-
"""生成 Android 启动图标（各 mipmap 密度）与桌面用 512 图标。

纯 PIL 绘制，不依赖 SVG 渲染库：
  - 粉色圆角底（#FB7299 → #FC8BAB 轻微渐变）
  - 白色「屏幕」圆角矩形 + 顶部两根天线（哔哩哔哩小电视意象）
  - 屏幕内粉色播放三角
先在 4 倍画布上画再 LANCZOS 缩小，保证 48px 下边缘依然干净。
"""

import os
import sys
from PIL import Image, ImageDraw

SS = 4  # supersampling

PINK = (251, 114, 153, 255)
PINK_LIGHT = (252, 139, 171, 255)
WHITE = (255, 255, 255, 255)

# mipmap 密度 -> 边长(px)
DENSITIES = {
    "mdpi": 48,
    "hdpi": 72,
    "xhdpi": 96,
    "xxhdpi": 144,
    "xxxhdpi": 192,
}

OUT_ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "platform", "android-qt6", "res")
ICON_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "platform", "icons")
PREVIEW = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "icon_preview.png")


def rounded_mask(size, radius):
    m = Image.new("L", (size, size), 0)
    d = ImageDraw.Draw(m)
    d.rounded_rectangle([0, 0, size - 1, size - 1], radius=radius, fill=255)
    return m


def vertical_gradient(size, top, bottom):
    g = Image.new("RGB", (1, size))
    px = g.load()
    for y in range(size):
        t = y / max(1, size - 1)
        px[0, y] = (
            round(top[0] + (bottom[0] - top[0]) * t),
            round(top[1] + (bottom[1] - top[1]) * t),
            round(top[2] + (bottom[2] - top[2]) * t),
        )
    return g.resize((size, size), Image.NEAREST).convert("RGBA")


def draw_icon(size):
    S = size * SS
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    # --- 底：圆角渐变方块 ---
    bg = vertical_gradient(S, PINK, PINK_LIGHT)
    # 安卓自适应图标的安全区约 66%，普通图标留 8% 边距即可
    pad = round(S * 0.045)
    body = Image.new("RGBA", (S - 2 * pad, S - 2 * pad), (0, 0, 0, 0))
    body.paste(bg.crop((pad, pad, S - pad, S - pad)), (0, 0))
    mask = rounded_mask(S - 2 * pad, round(S * 0.225))
    img.paste(body, (pad, pad), mask)

    d = ImageDraw.Draw(img)

    # --- 天线：从屏幕顶边两角向外上斜出 ---
    sw = round(S * 0.036)          # 线宽
    tip = round(S * 0.155)         # 天线长度
    y0 = round(S * 0.375)          # 起点 y（屏幕顶边附近）
    lx0, lx1 = round(S * 0.335), round(S * 0.245)
    rx0, rx1 = round(S * 0.665), round(S * 0.755)
    d.line([(lx0, y0), (lx1, y0 - tip)], fill=WHITE, width=sw)
    d.line([(rx0, y0), (rx1, y0 - tip)], fill=WHITE, width=sw)
    for cx, cy in ((lx1, y0 - tip), (rx1, y0 - tip)):
        r = sw / 2
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=WHITE)

    # --- 屏幕：白色圆角矩形 ---
    sx0, sx1 = round(S * 0.235), round(S * 0.765)
    sy0, sy1 = round(S * 0.375), round(S * 0.755)
    d.rounded_rectangle([sx0, sy0, sx1, sy1], radius=round(S * 0.10), fill=WHITE)

    # --- 播放三角 ---
    cx = (sx0 + sx1) / 2 + S * 0.012
    cy = (sy0 + sy1) / 2
    th = S * 0.125                 # 半高
    tw = S * 0.115                 # 半宽
    d.polygon([(cx - tw * 0.72, cy - th), (cx - tw * 0.72, cy + th), (cx + tw, cy)], fill=PINK)

    return img.resize((size, size), Image.LANCZOS)


def main():
    written = []
    for dens, px in DENSITIES.items():
        folder = os.path.normpath(os.path.join(OUT_ROOT, "mipmap-" + dens))
        os.makedirs(folder, exist_ok=True)
        path = os.path.join(folder, "ic_launcher.png")
        draw_icon(px).save(path, "PNG", optimize=True)
        written.append(path)

    os.makedirs(os.path.dirname(PREVIEW), exist_ok=True)
    draw_icon(512).save(PREVIEW, "PNG", optimize=True)
    written.append(PREVIEW)

    # Linux AppImage / macOS bundle 用的应用图标（256 与 512 两档）
    os.makedirs(ICON_DIR, exist_ok=True)
    for px in (256, 512):
        path = os.path.join(ICON_DIR, "app-%d.png" % px)
        draw_icon(px).save(path, "PNG", optimize=True)
        written.append(path)

    with open(os.path.join(os.path.dirname(PREVIEW), "_icons.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(written) + "\n")
    print("icon ok")


if __name__ == "__main__":
    sys.exit(main())
