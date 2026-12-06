"""
由 assets/icon.svg 的设计生成 assets/icon.ico。

Windows 托盘图标需要 HICON，无法直接加载 SVG，因此这里按 SVG 的同一套
几何与配色用 Pillow 重绘，并打包成包含多尺寸的 ICO。

绘制内容与 icon.svg 一一对应：
  圆角底板 #12141A、表盘外圈 #F0F5FA、四个刻度、
  时针指向 10 点、分针指向 2 点、中心轴 #5AAAFF

用法：
    python tools/make_icon.py
输出：
    assets/icon.ico
"""

from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "assets" / "icon.ico"

# 与 icon.svg 一致的配色
COLOR_BG = (18, 20, 26, 255)        # #12141A
COLOR_FACE = (240, 245, 250, 255)   # #F0F5FA
COLOR_HAND = (90, 170, 255, 255)    # #5AAAFF

# ICO 内包含的尺寸，覆盖托盘、任务栏与文件资源管理器各种显示需求
SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]

# 以 256 为基准画布，所有坐标与 icon.svg 的 viewBox 一致
BASE = 256
# 超采样倍数，画大图后缩小以获得平滑边缘
SUPERSAMPLE = 8


def draw_icon(size: int) -> Image.Image:
    """按指定尺寸绘制图标，返回 RGBA 图像。"""
    # 在大画布上绘制再缩小，避免锯齿
    s = BASE * SUPERSAMPLE
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    def sc(v: float) -> float:
        """把 0-256 的 SVG 坐标换算到超采样画布。"""
        return v * SUPERSAMPLE

    # 圆角底板，rx=60
    d.rounded_rectangle([sc(0), sc(0), sc(256), sc(256)],
                        radius=sc(60), fill=COLOR_BG)

    # 表盘外圈，圆心 (128,128) 半径 82，线宽 14
    r, cx, cy, w = sc(82), sc(128), sc(128), sc(14)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=COLOR_FACE, width=int(w))

    # 四个刻度，线宽 10，端点圆角
    tick_w = int(sc(10))
    ticks = [
        ((128, 62), (128, 80)),    # 12 点
        ((194, 128), (176, 128)),  # 3 点
        ((128, 194), (128, 176)),  # 6 点
        ((62, 128), (80, 128)),    # 9 点
    ]
    for (x1, y1), (x2, y2) in ticks:
        d.line([sc(x1), sc(y1), sc(x2), sc(y2)],
               fill=COLOR_FACE, width=tick_w)
        # 手动补圆头，Pillow 的 line 不支持 linecap
        for px, py in ((x1, y1), (x2, y2)):
            rr = tick_w / 2
            d.ellipse([sc(px) - rr, sc(py) - rr, sc(px) + rr, sc(py) + rr],
                      fill=COLOR_FACE)

    # 时针，指向 10 点方向，线宽 16
    hw = int(sc(16))
    d.line([sc(128), sc(128), sc(94), sc(104)], fill=COLOR_HAND, width=hw)
    for px, py in ((128, 128), (94, 104)):
        rr = hw / 2
        d.ellipse([sc(px) - rr, sc(py) - rr, sc(px) + rr, sc(py) + rr],
                  fill=COLOR_HAND)

    # 分针，指向 2 点方向，线宽 12
    mw = int(sc(12))
    d.line([sc(128), sc(128), sc(166), sc(96)], fill=COLOR_HAND, width=mw)
    for px, py in ((128, 128), (166, 96)):
        rr = mw / 2
        d.ellipse([sc(px) - rr, sc(py) - rr, sc(px) + rr, sc(py) + rr],
                  fill=COLOR_HAND)

    # 中心轴，半径 11
    cr = sc(11)
    d.ellipse([cx - cr, cy - cr, cx + cr, cy + cr], fill=COLOR_HAND)

    # 缩小到目标尺寸
    return img.resize((size, size), Image.LANCZOS)


def main() -> None:
    OUT.parent.mkdir(parents=True, exist_ok=True)

    # 生成各尺寸图像，最大的作为 ICO 的主图
    images = [draw_icon(sz) for sz in SIZES]
    largest = images[-1]

    largest.save(
        OUT,
        format="ICO",
        sizes=[(sz, sz) for sz in SIZES],
        append_images=images[:-1],
    )

    print(f"已生成 {OUT}  尺寸: {SIZES}  文件大小: {OUT.stat().st_size} 字节")


if __name__ == "__main__":
    main()
