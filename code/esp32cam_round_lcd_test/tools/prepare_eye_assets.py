from pathlib import Path

from PIL import Image


ROOT = Path(__file__).resolve().parents[1]
SOURCE_DIR = ROOT / "assets" / "original_pairs"
PREVIEW_DIR = ROOT / "assets" / "eyes_240_exact"
FIRMWARE_DIR = ROOT / "main" / "assets"
SINGLE_PAIR_COUNT = 6
TOTAL_PAIR_COUNT = 10


def source_number(path: Path) -> int:
    return int(path.stem.strip())


def write_rgb565_be(image: Image.Image, destination: Path) -> None:
    source = image.convert("RGB").tobytes()
    data = bytearray(len(source) // 3 * 2)
    output = 0
    for index in range(0, len(source), 3):
        red, green, blue = source[index:index + 3]
        pixel = ((red & 0xF8) << 8) | ((green & 0xFC) << 3) | (blue >> 3)
        data[output] = pixel >> 8
        data[output + 1] = pixel & 0xFF
        output += 2
    destination.write_bytes(data)


def main() -> None:
    sources = sorted(
        (path for path in SOURCE_DIR.iterdir()
         if path.suffix.lower() in {".png", ".jpg", ".jpeg", ".webp", ".bmp"}),
        key=source_number,
    )
    if len(sources) != SINGLE_PAIR_COUNT + 1:
        raise ValueError(
            f"Expected {SINGLE_PAIR_COUNT + 1} source images, found {len(sources)}"
        )

    PREVIEW_DIR.mkdir(parents=True, exist_ok=True)
    FIRMWARE_DIR.mkdir(parents=True, exist_ok=True)
    preview = Image.new("RGB", (480, 240 * TOTAL_PAIR_COUNT), "black")

    pairs: list[tuple[int, dict[str, Image.Image]]] = []
    for pair_index, source_path in enumerate(sources[:SINGLE_PAIR_COUNT], start=1):
        source = Image.open(source_path).convert("RGB")
        if source.width != source.height * 2:
            raise ValueError(
                f"{source_path.name}: expected a 2:1 image, got {source.size}"
            )

        eye_size = source.height
        pairs.append((pair_index, {
            "left": source.crop((0, 0, eye_size, eye_size)),
            "right": source.crop((eye_size, 0, eye_size * 2, eye_size)),
        }))

    sheet_path = sources[SINGLE_PAIR_COUNT]
    sheet = Image.open(sheet_path).convert("RGB")
    if sheet.width * 2 != sheet.height * 4:
        raise ValueError(
            f"{sheet_path.name}: expected a 4x2 square-cell sheet, got {sheet.size}"
        )
    for grid_row in range(2):
        for expression_column in range(2):
            pair_index = 7 + grid_row * 2 + expression_column
            eye_crops: dict[str, Image.Image] = {}
            for side_column, side in enumerate(("left", "right")):
                column = expression_column * 2 + side_column
                x0 = round(column * sheet.width / 4)
                x1 = round((column + 1) * sheet.width / 4)
                y0 = round(grid_row * sheet.height / 2)
                y1 = round((grid_row + 1) * sheet.height / 2)
                eye_crops[side] = sheet.crop((x0, y0, x1, y1))
            pairs.append((pair_index, eye_crops))

    for pair_index, crops in pairs:
        for column, (side, eye) in enumerate(crops.items()):
            # This is the only visual transformation: deterministic downscaling.
            eye = eye.resize((240, 240), Image.Resampling.LANCZOS)
            stem = f"pair_{pair_index:02d}_{side}"
            eye.save(PREVIEW_DIR / f"{stem}.png", optimize=True)
            write_rgb565_be(eye, FIRMWARE_DIR / f"{stem}.rgb565")
            preview.paste(eye, (column * 240, (pair_index - 1) * 240))

    preview.save(ROOT / "assets" / "eye_expression_preview_exact.png", optimize=True)


if __name__ == "__main__":
    main()
