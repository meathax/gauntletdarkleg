"""Pack the painted stage headings, difficulty labels and status art."""

from pathlib import Path

from PIL import Image, ImageDraw


ART = Path(__file__).resolve().parents[2] / "assets/scene_custom/stage_titles.webp"
WIDTH, HEIGHT = 1024, 256
TITLE_COUNT = 12
STAMP_KEYS = ("92f0b0bd95b110e7", "270d7e7b23c22ff3")


def key(index):
    return f"a31e5e1ec70000{index:02x}"


def status_plaque():
    image = Image.new("RGBA", (WIDTH, 144))
    draw = ImageDraw.Draw(image)
    outline = ((4, 72), (51, 12), (973, 12), (1020, 72), (973, 132), (51, 132))
    draw.polygon(outline, fill=(5, 9, 15, 205))
    draw.line((*outline, outline[0]), fill=(9, 11, 19, 229), width=11, joint="curve")
    draw.line((*outline, outline[0]), fill=(134, 145, 159, 210), width=4, joint="curve")
    inset = ((17, 72), (58, 20), (966, 20), (1007, 72), (966, 124), (58, 124))
    draw.line((*inset, inset[0]), fill=(71, 81, 105, 192), width=3, joint="curve")
    for x in (42, 982):
        draw.polygon(((x - 11, 72), (x, 58), (x + 11, 72), (x, 86)), fill=(168, 144, 96, 206))
        draw.line(((x - 7, 72), (x, 63), (x + 7, 72)), fill=(227, 209, 152, 226), width=2)
    return image


def difficulties():
    with Image.open(ART.with_name("stage_difficulties.webp")) as atlas:
        for i in range(4):
            x, y = i % 2 * WIDTH, i // 2 * HEIGHT
            yield key(TITLE_COUNT + 1 + i), atlas.crop((x, y, x + WIDTH, y + HEIGHT)).convert("RGBA")


def textures():
    with Image.open(ART) as atlas:
        assert atlas.size == (WIDTH * 3, HEIGHT * 4)
        for i in range(TITLE_COUNT):
            x, y = i % 3 * WIDTH, i // 3 * HEIGHT
            yield key(i), atlas.crop((x, y, x + WIDTH, y + HEIGHT)).convert("RGBA")
    yield key(TITLE_COUNT), status_plaque()
    yield from difficulties()
    messages = ART.parents[1] / "hud_custom" / "stage_messages"
    for image in sorted(messages.glob("*.webp")):
        with Image.open(image) as banner:
            yield image.stem, banner.convert("RGBA")
    yield from stamps()


def stamps():
    with Image.open(ART.with_name("stage_stamps.webp")) as atlas:
        assert atlas.size == (1024, 512)
        for i, key in enumerate(STAMP_KEYS):
            yield key, atlas.crop((i * 512, 0, (i + 1) * 512, 512)).convert("RGBA")
