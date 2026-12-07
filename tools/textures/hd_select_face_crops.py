"""Crop the current select paintings into the 32x32 character-select face slots."""

from PIL import Image, ImageDraw, ImageOps

from hd_select_art import ROOT, catalog, heroes


# Face anchor and square width measured on the audit thumbnails (120 pixels
# wide, top 64% of the column displayed over 284 pixels). The actual crop is
# square in source pixels. Keep the eyes just above the middle of the icon.
FACE = {
    0:(44,130,46), 1:(41,138,45), 2:(53,120,46), 3:(41,131,49),
    7:(64,236,53), 8:(62,225,52), 9:(43,249,58), 10:(68,234,44),
    11:(49,178,47), 12:(48,178,47), 13:(48,178,47), 14:(48,178,47),
    16:(67,177,51), 17:(65,159,56), 18:(72,176,53), 19:(65,176,53),
    20:(62,162,55), 21:(62,152,54), 22:(61,152,56), 23:(62,162,53),
    24:(66,153,52), 25:(70,143,52), 26:(75,165,52), 27:(70,163,56),
    28:(59,169,52), 29:(63,165,50), 30:(61,170,54), 31:(67,180,52),
    32:(53,119,55), 33:(61,130,54), 34:(59,115,54), 35:(57,122,54),
    40:(70,186,69), 41:(70,187,69), 42:(70,189,69), 43:(70,180,69),
    44:(80,230,66), 45:(80,226,66), 46:(80,226,66), 47:(80,227,66),
    49:(60,121,49), 50:(56,136,52), 51:(58,153,52), 52:(55,130,53),
    55:(56,143,54), 56:(56,145,54), 57:(62,146,54), 58:(64,145,57),
    59:(70,144,66), 60:(70,169,65), 61:(64,143,58), 62:(65,154,64),
    63:(63,152,55), 64:(60,162,62), 65:(65,140,55), 66:(60,153,52),
    67:(40,177,50), 68:(43,170,52), 69:(46,169,52), 70:(46,167,52),
    71:(60,126,50), 72:(62,133,49), 73:(62,125,49), 74:(63,116,50),
}

# Optical centre offsets measured on the 140px audit cards. For turned
# heads, centre on the face between the visible cheek and muzzle/face edge.
# The last value is the new width as a fraction of the audited crop.
FRAMING = {
    0:(-3,15, .84), 1:(-3,0,.87), 2:(-7,4,.82), 3:(-3,-4,.85),
    7:(1,12,.85), 8:(-8,12,.84), 9:(25,8,.82), 10:(-6,1,.83),
    11:(-1,-10,.76), 12:(1,-10,.76), 13:(2,-10,.76), 14:(3,-8,.76),
    16:(5,-10,.91), 17:(14,-8,.89), 18:(-2,-9,.91), 19:(-3,-10,.90),
    20:(-13,0,.86), 21:(10,5,.89), 22:(-4,-2,.87), 23:(5,4,.88),
    24:(-15,16,.86), 25:(-7,10,.87), 26:(-9,6,.88), 27:(-8,0,.85),
    28:(6,-1,.84), 29:(-12,-4,.87), 30:(6,2,.84), 31:(-6,-2,.83),
    32:(22,-3,.62), 33:(9,-9,.80), 34:(0,-9,.77), 35:(-6,-9,.78),
    40:(-2,3,.88), 41:(-3,2,.86), 42:(-4,0,.88), 43:(0,4,.89),
    44:(-8,2,.83), 45:(-3,5,.84), 46:(-10,5,.83), 47:(-9,3,.83),
    49:(2,1,.72), 50:(12,-12,.73), 51:(17,-10,.60), 52:(8,-4,.77),
    55:(19,-4,.80), 56:(18,-7,.79), 57:(20,-1,.81), 58:(15,-1,.80),
    59:(12,15,.90), 60:(1,4,.85), 61:(18,-10,.86), 62:(16,28,.70),
    63:(9,6,.65), 64:(13,-5,.77), 65:(1,15,.81), 66:(16,6,.78),
    67:(15,11,.80), 68:(9,3,.80), 69:(4,2,.81), 70:(13,0,.82),
    71:(0,7,.82), 72:(-22,-7,.81), 73:(-7,-8,.81), 74:(-10,-4,.79),
}


def crop(column, anchor, framing):
    x, y, width = anchor
    dx, dy, zoom = framing
    used_width = column.width * 7 / 8
    size = width * .82 * used_width / 120
    cx = x * used_width / 120
    cy = y * column.height * .64 / 284
    left = max(0, min(used_width - size, cx - size / 2))
    top = max(0, min(column.height - size, cy - size * .44))
    # Convert the audited card offsets back into source pixels. Clamp only
    # the final window, keeping the original audited framing as the reference.
    inner_fraction = 242 / 256
    centre_x = left + size * (.5 + dx / (140 * inner_fraction))
    centre_y = top + size * (.5 + dy / (140 * inner_fraction))
    size *= zoom
    left = max(0, min(used_width - size, centre_x - size / 2))
    top = max(0, min(column.height - size, centre_y - size / 2))
    face = column.resize((242, 242), Image.Resampling.LANCZOS,
                         box=(left, top, left + size, top + size))
    # The full portraits use night lighting. Open the shadows slightly so eyes
    # and helmet silhouettes survive reduction to the HUD's 32-pixel footprint.
    face = face.convert('RGB').point([round(255 * (i / 255) ** .86) for i in range(256)] * 3)
    return ImageOps.expand(face, (7, 7, 7, 7), fill='#171318')


def main():
    pack = ROOT / 'ready/hd_hud'
    index = dict(line.split() for line in (pack / 'index.txt').read_text().splitlines() if line.strip())
    sel, icons = catalog()
    reports = ROOT / 'build/portrait-review/face-match'
    reports.mkdir(parents=True, exist_ok=True)
    output = ROOT / 'assets/hud_custom/select_portrait_overrides'
    output.mkdir(exist_ok=True)
    synthetic = ROOT / 'assets/hud_custom/stage_messages'
    local_pack = ROOT / 'hd_hud'

    def read(key):
        ext, _, alias = index[key].partition('@')
        with Image.open(pack / f'{alias or key}.{ext}') as image:
            return image.convert('RGB')

    old_index = {line.split()[0] for line in (local_pack / 'index.txt').read_text().splitlines() if line.strip()}
    shared = {12: 37, 13: 38, 14: 39, 41: 40, 42: 41, 43: 42}
    sheet = Image.new('RGB', (1216, 816), '#201c23')
    draw = ImageDraw.Draw(sheet)
    for order, (column, colour, character, description) in enumerate(heroes()):
        old_key = icons.get((colour, character), icons[('blu', character)])
        face = crop(read(sel[column]), FACE[column], FRAMING[column])
        key = f'a31e5e1ec70000{shared[column]:02x}' if column in shared else old_key
        folder = synthetic if column in shared else output
        face.save(folder / f'{key}.webp', lossless=True)
        face.save(local_pack / f'{key}.png')
        if key not in old_index:
            with (local_pack / 'index.txt').open('a', encoding='ascii') as file:
                file.write(f'{key} png\n')
        x, y = order % 8 * 152, order // 8 * 102
        draw.text((x + 3, y + 2), f'{column:02}  {colour}  {description.split()[0]}', fill='#ede0cd')
        for offset, im in ((0, read(old_key)), (73, face)):
            sheet.paste(im.resize((71, 71), Image.Resampling.LANCZOS), (x + offset, y + 18))
    sheet.save(reports / 'portrait-comparison.jpg', quality=95)


if __name__ == '__main__':
    main()
