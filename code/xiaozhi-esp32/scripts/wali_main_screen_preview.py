"""Render layout previews (not device screenshots) and check status glyph coverage."""

from pathlib import Path
import json
import re

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "main/boards/wali-main-v1"
FONT = "C:/Windows/Fonts/msyh.ttc"


def main():
    source = (BOARD / "wali_status_font.h").read_text(encoding="utf-8")
    start = int(re.search(r"\.range_start = (\d+)", source)[1])
    offsets = re.search(r"kWaliStatusUnicode\[\].*?\{(.*?)\}", source, re.S)[1]
    chars = [chr(start + int(x)) for x in re.findall(r"\d+", offsets)]
    bitmap_section = re.search(r"kWaliStatusBitmap\[\].*?\{(.*?)\}", source, re.S)[1]
    bitmap = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]+)", bitmap_section))
    assert len(bitmap) == len(chars) * 112
    glyphs = {}
    for i, char in enumerate(chars):
        pixels = []
        for byte in bitmap[i * 112:(i + 1) * 112]:
            pixels.extend([(byte >> 4) * 17, (byte & 15) * 17])
        glyph = Image.new("L", (14, 16))
        glyph.putdata(pixels)
        assert glyph.getbbox(), f"Empty generated glyph {char}"
        glyphs[char] = glyph
    f14, f16 = ImageFont.truetype(FONT, 14), ImageFont.truetype(FONT, 16)
    fallback_chars = set(json.loads((ROOT / "managed_components/78__xiaozhi-fonts/charsets/basic.json").read_text())["codepoints"])

    def text(image, xy, value, color, small=True):
        x, y = xy
        draw = ImageDraw.Draw(image)
        if not small:
            draw.text((x, y - 3), value, font=f16, fill=color)
            return
        for char in value:
            if ord(char) >= 0x4e00:
                if char in glyphs:
                    image.paste(color, (round(x), y), glyphs[char])
                else:
                    assert ord(char) in fallback_chars, f"Missing status glyph {char}"
                    draw.text((x, y - 3), char, font=f14, fill=color)
                x += 14
            else:
                draw.text((x, y - 3), char, font=f14, fill=color)
                x += f14.getlength(char)

    for brief in ["连接中", "未连接", "故障", "停用", "定位中", "自检6", "动作中", "停止", "就位", "保持", "未启用"]:
        label = "舵机 " + brief
        width = sum(14 if ord(c) >= 0x4e00 else f14.getlength(c) for c in label)
        assert width <= 80, (label, width)

    pages = []
    for dark in [False, True]:
        bg = "#121b24" if dark else "#f4f7f8"
        fg = "#e8eff2" if dark else "#263841"
        muted = "#94a7b6" if dark else "#647983"
        card = "#202c38" if dark else "#ffffff"
        for info in [False, True]:
            image = Image.new("RGB", (240, 240), bg)
            draw = ImageDraw.Draw(image)
            text(image, (105, 7), "待机", fg)
            # Placeholder for existing XiaoZhi emoji; preview does not replace that asset.
            if not info:
                for x, value in [(12, "舵机 就位"), (124, "副板 在线")]:
                    draw.rounded_rectangle((x, 36, x + 103, 59), radius=12,
                                           fill="#202c34" if dark else "#eef3f5")
                    draw.ellipse((x + 8, 45, x + 13, 50), fill="#228b70")
                    text(image, (x + 20, 39), value, fg)
                draw.rounded_rectangle((87, 105, 153, 151), radius=14, outline=muted, width=3)
                draw.ellipse((101, 121, 108, 128), fill=muted)
                draw.ellipse((132, 121, 139, 128), fill=muted)
                draw.rounded_rectangle((97, 158, 143, 170), radius=4, outline=muted, width=3)
                draw.line((120, 104, 120, 96), fill=muted, width=2)
                draw.ellipse((117, 91, 123, 97), fill=muted)
                text(image, (64, 215), "你好，我是瓦力", fg, small=False)
            else:
                text(image, (14, 39), "设备信息", fg)
                text(image, (143, 39), "WALI / MAIN", muted)
                for i, (heading, value) in enumerate([
                    ("主板IP", "192.168.31.32"),
                    ("副板IP", "192.168.31.216"),
                    ("网页", "192.168.31.32:8080"),
                    ("版本", "v2.5.0  a1b2c3d4"),
                ]):
                    y = 62 + 38 * i
                    draw.rounded_rectangle((12, y, 227, y + 33), radius=9, fill=card)
                    text(image, (22, y + 8), heading, muted)
                    text(image, (82, y + 8), value, fg)
                text(image, (37, 215), "长按返回 / 20秒自动返回", muted)
            pages.append(image.resize((480, 480), Image.Resampling.NEAREST))
        for title, percent, detail, hint in [
            ("固件升级", "46%", "正在下载并写入", "保持供电，请勿断电"),
            ("固件升级", "100%", "正在校验固件", "保持供电，请勿断电"),
            ("升级成功", "100%", "v2.5.0\na1b2c3d4", "15秒后自动返回"),
            ("升级失败", "!", "传输中断，请重新升级", "保留原固件，可重新升级"),
        ]:
            image = Image.new("RGB", (240, 240), bg)
            draw = ImageDraw.Draw(image)
            text(image, (91, 7), "固件升级", fg)
            draw.rounded_rectangle((12, 44, 227, 220), radius=14, fill=card)
            text(image, (28, 58), title, fg)
            text(image, (28, 87), percent, fg, small=False)
            draw.rounded_rectangle((28, 122, 211, 129), radius=4, fill=muted)
            if percent != "!":
                width = round(184 * int(percent[:-1]) / 100)
                draw.rounded_rectangle((28, 122, 28 + width - 1, 129), radius=4, fill="#228b70")
            for i, line in enumerate(detail.splitlines()):
                text(image, (28, 145 + 18 * i), line, fg)
            text(image, (28, 191), hint, muted)
            for line in [title, hint] + detail.splitlines():
                width = sum(14 if ord(c) >= 0x4e00 else f14.getlength(c) for c in line)
                assert width <= 184, (line, width)
            pages.append(image.resize((480, 480), Image.Resampling.NEAREST))
    gallery = Image.new("RGB", (1000, ((len(pages) + 1) // 2) * 500), "#dde3e7")
    for i, page in enumerate(pages):
        gallery.paste(page, (10 + (i % 2) * 500, 10 + (i // 2) * 500))
    out = ROOT.parents[1] / "build/wali-main-screen-layout.png"
    gallery.save(out)
    print(f"Coverage/width checks passed: {len(chars)} glyphs. Layout preview: {out}")


if __name__ == "__main__":
    main()
