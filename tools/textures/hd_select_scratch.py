"""Paint the character-select roster using Qwen, then restore arcade framing.

The pose-matched workflow uses Qwen-Image-Edit-2511 with one reference: the
active 112 x 320 pixels of that player's original column and base joined
vertically. Each column gets a class pose, a costume description and its own
colour. Separate processes encode the instructions and denoise on the 24 GB GPU.

  python -I tools/textures/hd_select_scratch.py reference [--only 0,1]
  python -I tools/textures/hd_select_scratch.py repaint --seeds 4 [--only 0,1]
  python -I tools/textures/hd_select_scratch.py audit --pick <picks.json>
  python -I tools/textures/hd_select_art.py compose --out build/selart/scratch
      --src "build/selart/scratch/m/{i}_s{seed}.png" --pick <picks.json>

The earlier text-only master and master-conditioned recolour experiments
remain available as encode/master and eencode/recolour. Their outputs share
the same location, so use distinct seeds across workflows.
"""
import argparse, json, os, sys
from pathlib import Path
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
os.environ.setdefault('HF_HOME', 'D:/Arcade/AI/hf_cache')
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hd_select_art as A

OUT = ROOT / 'build/selart/scratch'
T2I_REPO, T2I_REV = 'Qwen/Qwen-Image-2512', '25468b98e3276ca6700de15c6628e51b7de54a26'
T2I_GGUF = ('unsloth/Qwen-Image-2512-GGUF', 'qwen-image-2512-Q6_K.gguf', '899597deea5b6e8593a021684b4571e06b59ebea')
W, H = 672, 1920                      # the column's 112:320 aspect, multiples of 32, 1.29 MP
COLOUR = {'blu': 'royal blue', 'gre': 'emerald green', 'red': 'blood red', 'yel': 'golden yellow'}

# class -> description of the hero in the blue costume; '{c}' is the player colour
HERO = {
    0: ('An adult female elf archer with a lean athletic build, expressive oval face, prominent pointed ears and short brown hair. '
        'A fitted pointed {c} cap has a bright gold V band above the eyebrows. A short boxy cropped {c} poncho with extremely short open sleeves '
        'has a sharp stepped golden-yellow hem, ends above the waist and reveals the midriff. Broad wrapped '
        'golden-yellow sash, short pleated {c} skirt panels, smooth bare human thighs and knees, long fitted {c} forearm guards and '
        'brown leather boots with gold edging. Carry a dark curved wooden bow horizontally low across the thighs, '
        'one hand curled around its central grip. Small blue-fletched arrows at the hip. Her pointed cap sits a little below the upper sixth of the painting. '
        'The light, agile silhouette and vivid gold borders are essential.'),
    2: ('A very short, broad, muscular dwarf with a huge thick reddish brown beard hiding much of his chest, '
        'iron open-face helmet with broad vertical metal bands over {c} panels. A huge rectangular silver block '
        'warhammer with engraved bands and a short dark handle raised overhead in one fist. Silver scale pauldrons, '
        'exposed brown muscular upper arms, stacked brown leather bracers, dark {c} short tunic and divided skirt '
        'with white side panels, wide belt and rich yellow lower trim, heavy boots.'),
    3: ('The Falconess has a complete opaque black feathered falcon head with narrow red eyes and a hooked golden beak at mouth level; the entire head from crown to chin looks exactly like a black bird of prey, '
        'black feather mantle and huge grey feathered wings behind bare arms. A small {c} cropped bodice, bare '
        'midriff and thighs, a short black feather skirt, {c} wrist guards and tall fitted {c} boots. One hand '
        'grips a great broad cleaver-like falchion with a rectangular silver blade, one handspan wide from edge to spine, and a gold hilt, holding the blade sideways above her head, the other hand opens in front.'),
    4: ('Gargoyle, a squat feral shaggy dark-brown furry beast, broad chest and long clawed limbs, grey-brown '
        'snarling face with a red stare and prominent white fangs. An oversized two-tailed floppy {c} and white '
        'jester cap with gold bells, a narrow black belt with a round gold buckle, ragged {c} loincloth and '
        '{c} wrist wraps. One claw holds a round black bomb with a bright sparking fuse beside the face.'),
    5: ('Jackal, black-furred Anubis with an elongated black jackal muzzle, pointed ears, and dark lean limbs. '
        'Tall tapered white-and-{c} striped Egyptian crown, stiff striped side flaps with gold edging. A pale '
        'silver chest piece, narrow {c} sleeves, broad belt with a large silver ring, long white front apron '
        'and two wide opaque floor-length side skirts fully covering both legs from hips to boots. Each side skirt has four broad HORIZONTAL alternating {c} and white bands, like the striped cloth on a pharaoh. Grasp a tall dark staff capped in gold in one hand, '
        'raise the opposite open claw in pale violet magic.'),
    6: ('Jester, slender acrobat in a tall curved two-point {c} and white fool cap with small gold bells. '
        'Black domino mask, pale face, red grin, stiff pointed white ruff. {c} and white checked bodice, '
        'short solid {c} shoulder cape with gold sleeve ends, black belt, metallic check-pattern hip panels, '
        '{c} tights and brown curled shoes. One knee lifted, one hand presents a sparking black spherical bomb.'),
    7: ('Knight, human male with a stern visible face, open silver helmet with a central nose guard and {c} '
        'helmet panels. {c} scarf, interlocking silver scale sleeves, white surcoat and gold clasp. His dominant '
        'arm raises a short-handled steel spiked mace, his other arm bears a very large pointed kite shield '
        'quartered white and {c}, with three gold heraldic lions across the centre. Brown gloves and steel boots.'),
    9: ('Medusa, lean muscular gorgon woman with vivid jade green skin, pale turquoise chest and belly scales, '
        'upright writhing emerald snakes for hair and a fierce reptilian face. Dark segmented scale armour on '
        'shoulders and forearms, narrow {c} fitted side panels down hips and legs. Long serpents coil around her '
        'arms and body, one hand channels bright green magic. Her arms, face and snake hair are green in every palette.'),
    10: ('Minotaur, shaggy dark brown bull head, wide ivory horns, red eyes, broad muzzle, heavy muscular '
         'brown-furred bare torso and digitigrade hooved legs. Purple leather waist belt with large round gold '
         'buckle, short hanging {c} loincloth edged in gold, {c} cloth tied around wrist and lower leg. Raise '
         'a broad double-headed steel battle axe overhead on a short wooden haft.'),
    11: ('Ogre, huge hunched bare-chested monster with olive-green skin, glowing red eyes and two large curved '
         'ivory lower tusks. Low shaggy fur cap with a {c} tuft between two long ivory horns. Shaggy fur belt '
         'and short front flap of pleated {c} cloth, thick barefoot green legs. Lift a giant rough wooden club '
         'with prominent dark spikes overhead in one hand, reach out with the other.'),
    14: ('Sorceress, poised woman with auburn hair piled high with a white forelock. {c} choker and off-shoulder '
         'fitted {c} gown with angular gold neckline and a broad white centre panel tapering at the hips. High '
         'slit, bare arms, tall {c} boots. Hold a thin dark wand diagonally low across the thighs, its tip glowing '
         'bright emerald, with the other hand near the waist.'),
    17: ('Tigress, feline woman with orange and black striped fur, cream muzzle, amber eyes, pointed ears, and '
         'long striped tail. Small {c} cap with an upright feather, rounded {c} shoulder guards, close-fitting '
         '{c} bodice open at the sides, short {c} split hip panels with thigh straps, bare striped arms and legs. '
         'A compact loaded wooden and steel crossbow held beside the shoulder.'),
    18: ('Unicorn Knight, a powerful silver-armoured equine knight with a white horse head, long muzzle in silver '
         'chamfron, red eye and one long spiralling gold forehead horn. White mane and tall {c} crest. Layered '
         'silver plate and gauntlets, {c} trim. Raise a heavy spiked steel mace in one hand and carry a pointed '
         'kite shield quartered white and {c} emblazoned with gold heraldic lions.'),
    19: ('Valkyrie, athletic woman with dark auburn hair drawn back, ornate gold helmet with swept-up wings '
         'and a gold forehead band. Silver overlapping scale pauldrons, cropped {c} battle bodice with a gold '
         'winged bird design, exposed midriff, {c} bracers with gold rims, {c} and gold hip guards and greaves. '
         'Hold a broad luminous silver sword with a big gold hilt low across the body.'),
    20: ('Barbarian warrior with long dark brown hair and full brown beard, gold circlet with V point above '
         'the brow. Muscular bare chest crossed by a narrow brown leather strap. Silver scale armour on one arm, '
         '{c} bracer on the other, {c} fitted trousers with gold borders on the knee guards and short {c} waist '
         'flap bearing a gold device. He grips an upright massive steel double-headed battle axe on a wooden haft.'),
    21: ('Wizard, broad old mage with a long dark grizzled beard, gold skullcap, stern face and patterned silver '
         'collar. Floor-length flowing {c} robes, wide sleeves with pale blue lining, bright gold piping down '
         'the robe front and a wide yellow wrapped sash. One hand holds a dark gnarled wooden staff obliquely '
         'across his waist, the other is raised high with a small blue-white magical spark.'),
}
STYLE = ('Character select art for a dark gothic fantasy arcade game, Gauntlet Dark Legacy style: a single full-body '
         'hero shown from the top of the head to the feet, posed dynamically, centred in a '
         'tall narrow vertical frame, the head in the upper fifth of the image and the feet near the bottom edge. '
         'Realistic detailed digital painting, cinematic dramatic lighting with a cold moonlit rim light, dark misty '
         'gothic castle ruins and a stormy purple night sky behind. Correct human anatomy and proportions, natural '
         'hands with five fingers gripping the weapon, a detailed expressive face, sharp focus, highly detailed '
         'skin, fur, cloth, leather and metal. Hero: ')
NEG = ('floating weapon, weapon not held, prop floating, wand not touched, cartoon, anime, chibi, cute, low quality, blurry, jpeg artifacts, deformed, disfigured, bad anatomy, wrong '
       'proportions, extra limbs, missing limbs, extra arms, extra fingers, missing fingers, fused fingers, bad hands, '
       'malformed hands, long neck, cross-eyed, cropped head, cropped feet, two people, text, watermark, frame, border')
RECOLOUR = ('Change the colour of the hero\'s {c0} clothing, cloth, plume, hat and costume parts to {c}. Keep '
            'everything else exactly the same: the same character, face, pose, body, weapon, lighting, background and '
            'composition. Only the {c0} costume colour changes to {c}.')


# Distinct outfits in the arcade portraits, indexed by select column. Species,
# pose and the hero's natural colouring stay consistent with the painted master.
OUTFIT = {
    1: 'Fitted green head wrap, large gold hoop earrings, short pointed green shoulder mantle, cropped green tunic, broad dark brown waist belt with brass buckle, short green pleated panels and green bracers. Bare thighs and brown boots. Keep the low-held wooden bow.',
    2: 'Show the complete blonde hair and entire head below the player header. Place the very top of her hair no higher than 17 percent of the image height, with the rest of the body scaled to fit and both boots visible. Fitted bodice with thick pale grey-brown fur covering both breasts and upper chest over brown leather, red neck scarf and shoulder drape, red bracers and short red skirt tabs with brown fur and leather at the hips. Keep the low wooden bow. Both feet, including the lifted foot, wear closed-toe brown boots with thick pale fur cuffs and leather soles. Bare thighs above the boots.',
    3: 'Golden yellow shoulder scarf and cropped wrap, exposed waist, yellow forearm wraps and short white pleated skirt panels under a bright golden sash. Keep the wooden bow.',
    8: 'A plain green cloth headband with two small flat green triangular fabric points at the temples, and a huge vertical bright orange mohawk plume above the brow reaching nearly to the hammer head. Red beard and bare muscular torso. His back and shoulders have no wings, feathers or wing-shaped armour. The shoulders are bare. Bright saturated emerald green trousers and knotted green waist sash with a dark waist belt. Keep the rectangular engraved silver hammer, brown handle and bracers.',
    9: 'Horned silver helmet with red crown, pale fur at shoulders and red cloth at waist and wrists. Keep the rectangular silver hammer.',
    10: 'A dark brown-skinned dwarf. His distinctive short black mohawk rises from his crown and his long black beard tapers into a single braid reaching below his bright yellow collar. Bare muscular chest, thick golden-yellow cloth front apron and very broad bright yellow and white stripes on the leg panels. Yellow band on hammer handle. Keep the same heavy rectangular hammer.',
    17: 'Two-tailed fool cap in bright emerald green and orange with gold bells, saturated emerald green hip cloth and wrist and ankle bands. Brown shaggy fur, dark grey-brown snarling wolf-like face. A clearly visible short burning fuse with brilliant white-gold sparks emerges from the round black bomb held beside the face.',
    21: 'Black-furred Anubis jackal with a tall green-and-white striped crown and broad hanging headcloth. Silver chest piece, bright vivid emerald-green sleeves, large circular silver belt ring, long white apron and wide emerald-green and white horizontally striped floor-length side skirts. Make the green fabric a saturated leaf green with no cyan or teal. Hold the tall dark staff raised in the left hand.',
    23: 'Black-furred Anubis jackal looking directly forward with a tall golden-yellow-and-white striped crown and hanging striped headcloth. Silver breastpiece, golden-yellow sleeves, large circular silver belt ring, long white central apron and two broad golden-yellow-and-white horizontally striped skirt panels hanging straight from the hips to the feet, concealing the legs. Hold the tall dark staff raised in the left hand.',
    25: 'Black leather domino eye mask covering both eyes and nose bridge, ivory face and wide grinning mouth. A green and burnt-orange two-tailed jester cap and jagged pointed split motley tunic, dark belt, green and orange leggings. Keep the lit black bomb and curled shoes.',
    26: 'A lean acrobatic figure wearing a tall simple red cap over a rough stained beige burlap sack mask that covers the upper half of the face from forehead to nose. The bag has irregular dark eyeholes and a rough frayed lower edge. His lower face, jaw and sinister human grin remain exposed below it. The covering is worn cloth, not bone or painted makeup. Short torn red shoulder cape, cropped red motley top and briefs, bare midriff and thighs, tall red boots with pale fur cuffs. Keep the lit bomb. Keep the entire body and BOTH arms and all fingers inside the frame. Bend the free arm inward beside his waist, with the whole hand visible and surrounded by background, leaving a clear gap before the right edge.',
    27: 'A muscular athletic dark brown-skinned jester, bare torso and arms. A long tall curving pointed gold cap, a black domino eye mask, angular golden shoulder cowl, yellow wrist wraps and yellow waist sash over a short white loincloth. Bare thighs above high white and yellow horizontally striped shin wraps and pointed curled shoes. His skin remains dark brown. Preserve the lit black bomb.',
    29: 'Replace the kite shield with a round wooden plank shield, riveted steel rim, horizontal hand grip behind the shield and green painted panels at its sides. Green hood and shoulder cape over chainmail, dark helmet. Keep the raised spiked mace.',
    30: 'Replace the kite shield with a tall rectangular red shield, bright silver border and a single round silver boss. Fur shoulder mantle and red helmet crest and waist cloth. Keep the raised spiked mace.',
    31: 'Large rectangular golden yellow shield bearing a circular sunburst in the centre, border of dark rivets. Golden hood, pale cloth tunic with yellow waist and shoulder panels. Keep the raised spiked mace.',
    50: 'Wide deep green winged collar behind her head, cropped green bodice, green wrist-length gloves, wide brown waist belt, asymmetrical green slit skirt and tall dark boots. Keep the slender wand and emerald light. She holds the wand like a walking cane: the arm on the side of the glowing tip hangs straight down, her closed fist wrapped around the wand shaft at hip height, and the shaft runs continuously above and below that fist, resting in her palm. The wand is never floating beside her body.',
    49: 'Blue off-shoulder gown with gold-edged neckline and a broad white centre panel, tall blue boots, auburn hair piled high with a white forelock. Keep the slender wand and its emerald light. She holds the wand like a walking cane: the arm on the side of the glowing tip hangs straight down, her closed fist wrapped around the wand shaft at hip height, and the shaft runs continuously above and below that fist, resting in her palm. The wand is never floating beside her body.',
    51: 'Red cropped halter top with a gold neckline, thin red upper-arm bands, pale animal-hide diagonal hip drape and red lower garment. Keep the slender wand and green glow. She holds the wand like a walking cane: the arm on the side of the glowing tip hangs straight down, her closed fist wrapped around the wand shaft at hip height, and the shaft runs continuously above and below that fist, resting in her palm. The wand is never floating beside her body.',
    52: 'Sculpted open gold shoulder collar, minimal golden bodice and hip panels, dark belt with a circular gold clasp. Bare arms, legs and midriff, keep the slender green-glowing wand. She holds the wand like a walking cane: the arm on the side of the glowing tip hangs straight down, her closed fist wrapped around the wand shaft at hip height, and the shaft runs continuously above and below that fist, resting in her palm. The wand is never floating beside her body.',
    64: 'Green fitted cropped bodice, green bracers and dark tights; narrow gold forehead ornament. Keep gold-hilted luminous silver sword low in front.',
    65: 'Silver breast cups and red hip guards with gold trim, tall red greaves, red and silver domed helmet. Keep the broad glowing sword and gold hilt.',
    66: 'Gold forehead band, broad gold shoulder mantle, white and gold fitted torso, long white split hip panels with gold edging, gold bracers. Keep the glowing sword with gilded hilt.',
    68: 'Bare muscular chest, green forearm wraps and simple green loincloth, bare muscular thighs and fur-edged boots. Retain the heavy battle axe: ONE broad steel blade on one side only and a plain blunt hammer poll on the other, never a double-headed axe.',
    69: 'Bare chest, red forearm bands and tied red loincloth over shaggy brown fur. Keep the large battle axe: ONE broad steel blade on one side only and a plain blunt hammer poll on the other, never double-headed. Keep the bare thighs.',
    70: 'Broad yellow neck wrap, yellow bracers and short knotted golden hip cloth, bare chest, dark leggings. Keep the large battle axe: ONE broad steel blade on one side only and a plain blunt hammer poll on the other, never double-headed.',
    31: 'Large rectangular golden yellow shield bearing a circular sunburst in the centre with a border of dark rivets. Golden hood and pale cloth tunic with yellow waist and shoulder panels. The raised mace is held clear of the tall hood: the haft passes in front of the sky beside the head and never through the hood or hat, which stays whole.',
    32: 'Green scaled medusa with pale chest scales and dark segmented armour. Level the head at the viewer: both eyes open and clearly looking at the viewer, not gazing up or away.',
    33: 'Green scaled medusa with pale chest scales and dark segmented armour. Level the head at the viewer: both eyes open and clearly looking at the viewer, not gazing up or away.',
    34: 'Green scaled medusa with pale chest scales and dark segmented armour. Level the head at the viewer: both eyes open and clearly looking at the viewer, not gazing up or away.',
    35: 'Green scaled medusa with pale chest scales and dark segmented armour. Level the head at the viewer: both eyes open and clearly looking at the viewer, not gazing up or away.',
    44: 'Olive-green ogre with a shaggy fur cap, two long ivory horns and a coloured tuft. Two thick ivory tusks rise from the lower jaw, one at each corner of the mouth, curving upward in front of the upper lip and OUTSIDE the muzzle. They never pierce the cheeks, emerge from the nose, or point sideways.',
    45: 'Olive-green ogre with a shaggy fur cap, two long ivory horns and a coloured tuft. Two thick ivory tusks rise from the lower jaw, one at each corner of the mouth, curving upward in front of the upper lip and OUTSIDE the muzzle. They never pierce the cheeks, emerge from the nose, or point sideways.',
    46: 'Olive-green ogre with a shaggy fur cap, two long ivory horns and a coloured tuft. Two thick ivory tusks rise from the lower jaw, one at each corner of the mouth, curving upward in front of the upper lip and OUTSIDE the muzzle. They never pierce the cheeks, emerge from the nose, or point sideways.',
    47: 'Olive-green ogre with a shaggy fur cap, two long ivory horns and a coloured tuft. Two thick ivory tusks rise from the lower jaw, one at each corner of the mouth, curving upward in front of the upper lip and OUTSIDE the muzzle. They never pierce the cheeks, emerge from the nose, or point sideways.',
    67: 'Long dark hair and full beard with a gold V circlet, bare muscular chest crossed by a narrow leather strap, silver scale on one arm, blue bracer, blue trousers with gold borders and blue waist flap. The battle axe is SINGLE-BLADED: one broad steel blade on the screen-left side of the haft only, and a plain blunt hammer poll on the other side. Never draw a second matching blade.',
    72: 'Green sleeveless long robe, high green collar and brown straps crossed over the chest, wide brown belt and green forearm guards. Keep the gnarled staff and green spell in the raised hand. The hood opening frames a clearly visible human face: both eyes, nose, mouth and dark beard lit inside the hood, never an empty cowl.',
    73: 'Red open-sided upper robe with bare muscular arms, red waist wrap over a dark fur skirt, long red lower robe. Keep the wooden staff and a red spark over the raised hand.',
    74: 'Gold and white hood and broad angular shoulder mantle, white robe with gold side panels, dark belt with silver ring, wrapped dark-and-gold leggings. Keep the wooden staff and a gold spark over the raised hand. The hood frames a clearly visible dark-skinned bearded human face: both eyes, nose, mouth and beard lit inside the hood opening, never an empty cowl.',
    18: 'Red and white two-tailed fool cap with gold bells, a narrow black belt with a round gold buckle, ragged red loincloth, red wrist wraps and shaggy dark brown fur. The face is a natural dark grey-brown wolf-like gargoyle head with a wet muzzle, black lips and gums, a few large white teeth and a red-eyed snarl; not a pale skull, no exposed bone and no rows of extra fangs.',
    61: 'Silver plate armour with a red helmet crest, red waist cloth and a magenta-red heraldic kite shield quartered white and red with gold lions. The armoured horse head is in profile facing the viewer\'s RIGHT: its muzzle, teeth and gold horn all point to the right of the picture, away from the shield side, exactly as in the arcade portrait. Never turn the horse head back toward the viewer or to the left.',
}

def _c(t):
    return None if t is None else t.cpu()


def hero_of(i):
    return next((c, k) for j, c, k, _ in A.heroes() if j == i)


def masters():
    """The blue (P2) column of each class: 0, 7, 11, ..."""
    return [first for k, (first, _) in A.CLASSES.items()]


def text_pipe(edit=False):
    import torch
    from huggingface_hub import snapshot_download
    from diffusers import QwenImagePipeline, QwenImageEditPlusPipeline
    if edit:
        base = snapshot_download(A.BASE_REPO, revision=A.BASE_REV, ignore_patterns=['transformer/*.safetensors'])
        p = QwenImageEditPlusPipeline.from_pretrained(base, transformer=None, vae=None, torch_dtype=torch.bfloat16)
        p.enable_model_cpu_offload()
        return p
    edit_base = snapshot_download(A.BASE_REPO, revision=A.BASE_REV, ignore_patterns=['transformer/*.safetensors'])
    from transformers import Qwen2_5_VLForConditionalGeneration, Qwen2Tokenizer
    te = Qwen2_5_VLForConditionalGeneration.from_pretrained(edit_base, subfolder='text_encoder', torch_dtype=torch.bfloat16)
    tok = Qwen2Tokenizer.from_pretrained(edit_base, subfolder='tokenizer')
    base = snapshot_download(T2I_REPO, revision=T2I_REV, allow_patterns=['*.json', '*.txt'])
    p = QwenImagePipeline.from_pretrained(base, transformer=None, vae=None, text_encoder=te, tokenizer=tok, torch_dtype=torch.bfloat16)
    return p.to('cuda')


def gen_pipe(edit=False):
    import torch
    from huggingface_hub import snapshot_download, hf_hub_download
    from diffusers import (QwenImagePipeline, QwenImageEditPlusPipeline, QwenImageTransformer2DModel, AutoencoderKLQwenImage,
                           GGUFQuantizationConfig)
    edit_base = snapshot_download(A.BASE_REPO, revision=A.BASE_REV, ignore_patterns=['transformer/*.safetensors'])
    if edit:
        g, cfg_base, cls = hf_hub_download(A.GGUF_REPO, A.GGUF_FILE, revision=A.GGUF_REV), edit_base, QwenImageEditPlusPipeline
    else:
        g = hf_hub_download(T2I_GGUF[0], T2I_GGUF[1], revision=T2I_GGUF[2])
        cfg_base, cls = snapshot_download(T2I_REPO, revision=T2I_REV, allow_patterns=['*.json', '*.txt']), QwenImagePipeline
    tr = QwenImageTransformer2DModel.from_single_file(g, quantization_config=GGUFQuantizationConfig(compute_dtype=torch.bfloat16),
                                                      config=cfg_base, subfolder='transformer', torch_dtype=torch.bfloat16)
    vae = AutoencoderKLQwenImage.from_pretrained(edit_base, subfolder='vae', torch_dtype=torch.bfloat16)
    p = cls.from_pretrained(cfg_base, transformer=tr, vae=vae, text_encoder=None, tokenizer=None, torch_dtype=torch.bfloat16)
    p.vae.enable_tiling()
    p.set_progress_bar_config(disable=True)
    return p.to('cuda')


def cmd_encode(a):
    import torch
    p = text_pipe()
    d = OUT / 'emb'; d.mkdir(parents=True, exist_ok=True)
    ne, nm = p.encode_prompt(prompt=NEG, device='cuda')
    for i in a.only or masters():
        cl, k = hero_of(i)
        pr = STYLE + HERO[k].format(c=COLOUR[cl])
        with torch.no_grad():
            pe, pm = p.encode_prompt(prompt=pr, device='cuda')
        torch.save({'pe': pe.cpu(), 'pm': _c(pm), 'ne': ne.cpu(), 'nm': _c(nm), 'prompt': pr}, d / f'{i}.pt')
        print('encoded', i, flush=True)


def _embeds(d):
    return {k: (None if d[s] is None else d[s].to('cuda')) for k, s in (('prompt_embeds', 'pe'), ('prompt_embeds_mask', 'pm'),
                                            ('negative_prompt_embeds', 'ne'), ('negative_prompt_embeds_mask', 'nm'))}


def cmd_master(a):
    import torch
    p = gen_pipe()
    d = OUT / 'm'; d.mkdir(parents=True, exist_ok=True)
    for i in a.only or masters():
        e = torch.load(OUT / 'emb' / f'{i}.pt')
        for seed in a.seeds:
            f = d / f'{i}_s{seed}.png'
            if f.exists():
                continue
            r = p(**_embeds(e), true_cfg_scale=a.cfg, num_inference_steps=a.steps, width=W, height=H,
                  generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            r.save(f); print('master', i, seed, flush=True)


def recolour_jobs(picks):
    """(target column, master column, seed, colour) for the three other colours of each picked master."""
    out = []
    for key, seed in picks.items():
        i = int(key); cl0, k = hero_of(i)
        first = A.CLASSES[k][0]
        if i != first:
            continue
        for j in range(first, first + 4):
            if j != i:
                out.append((j, i, seed, hero_of(j)[0]))
    return out


def cmd_eencode(a):
    import torch
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    p = text_pipe(edit=True)
    d = OUT / 'eemb'; d.mkdir(parents=True, exist_ok=True)
    for j, i, seed, cl in recolour_jobs(json.loads(Path(a.pick).read_text())):
        if a.only and j not in a.only:
            continue
        im = Image.open(OUT / 'm' / f'{i}_s{seed}.png').convert('RGB')
        w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, im.width / im.height)
        cond = [p.image_processor.resize(im, h, w)]
        pr = RECOLOUR.format(c0=COLOUR[hero_of(i)[0]], c=COLOUR[cl])
        if j in OUTFIT:
            pr = (f'Paint the same character in the {COLOUR[cl]} arcade player outfit. '
                  f'{OUTFIT[j]} Preserve identity, natural skin, fur, scales, pose, '
                  'camera, full-body framing, castle background and realistic painting style.')
        with torch.no_grad():
            pe, pm = p.encode_prompt(image=cond, prompt=pr, device='cuda')
            ne, nm = p.encode_prompt(image=cond, prompt=' ', device='cuda')
        torch.save({'pe': pe.cpu(), 'pm': _c(pm), 'ne': ne.cpu(), 'nm': _c(nm), 'src': f'{i}_s{seed}'}, d / f'{j}.pt')
        print('eencoded', j, flush=True)


def cmd_recolour(a):
    import torch
    p = gen_pipe(edit=True)
    for j, i, seed, cl in recolour_jobs(json.loads(Path(a.pick).read_text())):
        if a.only and j not in a.only:
            continue
        f = OUT / 'm' / f'{j}_s{seed}.png'
        if f.exists():
            continue
        e = torch.load(OUT / 'eemb' / f'{j}.pt')
        if e['src'] != f'{i}_s{seed}':
            raise ValueError(f'Column {j} was encoded from a different master. Run eencode again.')
        im = Image.open(OUT / 'm' / f'{i}_s{seed}.png').convert('RGB')
        r = p(image=[im], **_embeds(e), true_cfg_scale=4.0, num_inference_steps=a.steps, width=W, height=H,
              generator=torch.Generator('cuda').manual_seed(seed)).images[0]
        r.save(f); print('recolour', j, flush=True)


# Screen directions here are the viewer's. These describe the arcade paintings
# independently of the character's costume, so they also apply to palette variants.
POSE = {
    0: 'Weight over the leg at screen left; opposite knee lifted high and bent sideways at screen right. Twist shoulders toward us. One bent fist lifts beside the shoulder on the right, the opposite hand holds the bow low, nearly horizontal across the lifted leg.',
    2: 'Lunge toward the viewer with beard thrust forward and body low under the hammer. Arm at screen left lifts its handle almost horizontally overhead, rectangular hammer head near upper right. Other arm extends to the right, one bent knee comes toward us.',
    3: 'Lean back on one long supporting leg; opposite knee bends and the boot kicks behind. The arm on screen left holds the broad sword horizontally above the head, blade crossing the top to the right. Open opposite palm reaches forward at screen right, wings trailing behind.',
    4: 'Crouch in a sideways bound with one clawed knee lifted toward screen left. Twist the furry chest, turn the snarling face toward the lit bomb raised on screen left, opposite claw lower, cap tails swing overhead.',
    5: 'Twist the narrow torso in three-quarter view. Lower the long black jackal snout toward the viewer with both eyes facing forward beneath the tall striped crown. The screen-left elbow is raised high and the claw grips the upper half of a tall wooden staff near shoulder height. The STAFF TOP is above this raised hand near the upper LEFT edge, and the staff shaft runs DOWN to the centre of the waist. The opposite arm extends outward to the right with an open claw amid violet magic.',
    6: 'Balance mid-hop, one bent knee and curled shoe lifted at screen left, weight on the opposite long leg. Tilt the head to one side and hold the sparking bomb at eye height on the left. Let the curved cap follow the arc of the leap.',
    7: 'Drive the shield forward so it hides most of the lower torso and one thigh. Look over its top edge. Mace arm raised and sharply bent at screen left so the spiked head is above and to screen right. Stagger the knees.',
    9: 'Torso twists in an S curve, one hip to screen right, one knee crossing the other. Arms bent at the waist with a living serpent coiled around them. Lift the snake-crowned head, keep the eerie green aura.',
    10: 'Charge forward in a wide low stance, bull head lowered and tilted, horns spread, one knee advancing. Screen-left arm raised overhead, axe haft held across the top of the picture. Other arm hangs bent beside the torso.',
    11: 'Hunch forward toward the viewer in a heavy charge, tusked face thrust ahead, one green arm arches up at screen left gripping the heavy spiked club across the top. Opposite claw reaches down and forward.',
    14: 'Stand tall in a pronounced hip tilt, one knee bent and crossing in front. Shoulders turned back toward the viewer, one hand at hip, slim dark wand angled diagonally across the thighs with a green spark near its tip.',
    17: 'Extreme three-quarter rear view, turning to look back over one shoulder. Hold the loaded crossbow beside the cheek toward upper right. Long striped tail sweeps broad and low to screen left. Strong diagonal silhouette.',
    18: 'Rear up slightly, silver armoured horse head turned three-quarter toward screen right, long horn projecting diagonally upward. Lift the mace overhead, the quartered heraldic shield thrust forward across the chest at screen left.',
    19: 'Advance in a staggered stride. Shoulders face mostly forward while hips twist. Sword hand low at screen left, broad luminous blade crossing diagonally in front to the right, one knee bent and raised.',
    20: 'Broad chest twisted to screen right. Hold the large axe upright on that side of the face and body with both hands at different heights on its haft. Lean in with elbows bent and one knee leading.',
    21: 'Face turned slightly to screen left, robed body twisting, one hand thrust high at screen right with a small flame overhead. Opposite hand low and forward holds the crooked staff diagonally across the waist.',
}


def arcade_reference(sel, i):
    # Crop to the active 112 texels of both original textures as one image.
    # Retain the reference proportions and let the model repaint the limbs.
    im, _ = A.joined(ROOT / 'build/hdtex_full/originals', sel, i)
    return im.resize((W, H), Image.Resampling.LANCZOS)


def arcade_prompt(i):
    colour, k = hero_of(i)
    costume = OUTFIT.get(i, HERO[k].format(c=COLOUR[colour]))
    if k == 4:
        hat = 'green and orange' if colour == 'gre' else f'{COLOUR[colour]} and white'
        costume += (' The face and muzzle are natural dark grey-brown, matching the original werewolf. '
                    f'The hat is {hat}; the wrist wraps and loincloth are {COLOUR[colour]}. '
                    'Fur, face and claws remain natural dark brown and grey.')
    if k == 6:
        costume += (' His expression is sinister and menacing, with an intense piercing stare, narrowed eyes, '
                    'tensed brows and a restrained, threatening smile. The face is anatomically realistic with a normal human-sized mouth, jaw and teeth, not exaggerated or cartoonish. Preserve the original mask and face design. '
                    'The raised black bomb has a clearly burning fuse with brilliant white-gold sparks.')
    return (
        "Redraw this arcade character portrait as a highly detailed professional fantasy illustration, matching image 1 "
        "as closely as possible. Image 1 is the authority: keep exactly the same character, pose, body proportions, "
        "camera angle, framing, silhouette, costume cut, colours, headwear, hair, beard, weapon, shield, expression, "
        "lighting and the same dark purple background. Keep the head in exactly the same position and facing exactly the "
        "same way as image 1, and keep every weapon in exactly the hand and place image 1 holds it. Do not change the "
        "camera, do not add a moonlit castle or a new sky, do not add props, and do not invent different faces or new "
        "poses. Ignore the silver frame and lettering; paint only the illustration behind them. Only refine the "
        "brushwork with crisp realistic detail of skin, fur, metal and cloth, and a beautifully painted face. "
        f"Hero: {A.CLASSES[k][1]}. Costume and equipment: {costume} Pose: {POSE[k]}"
    )


def cmd_reference(a):
    import torch
    from diffusers.pipelines.qwenimage.pipeline_qwenimage_edit_plus import calculate_dimensions, CONDITION_IMAGE_SIZE
    from hashlib import sha256
    sel, _ = A.catalog()
    cols = a.only or [i for i, *_ in A.heroes()]
    d = OUT / 'reference_embeddings'
    d.mkdir(exist_ok=True)
    p = text_pipe(edit=True)
    for i in cols:
        im = arcade_reference(sel, i)
        w, h = calculate_dimensions(CONDITION_IMAGE_SIZE, im.width / im.height)
        cond = [p.image_processor.resize(im, h, w)]
        prompt = arcade_prompt(i)
        with torch.inference_mode():
            pe, pm = p.encode_prompt(image=cond, prompt=prompt, device='cuda')
            ne, nm = p.encode_prompt(image=cond, prompt=' ', device='cuda')
        torch.save(dict(pe=pe.cpu(), pm=_c(pm), ne=ne.cpu(), nm=_c(nm), prompt=prompt,
                        reference=sha256(im.tobytes()).hexdigest()), d / f'{i}.pt')
        print('reference encoded', i, flush=True)


def cmd_repaint(a):
    import torch
    from hashlib import sha256
    sel, _ = A.catalog()
    p = gen_pipe(edit=True)
    for i in a.only or [i for i, *_ in A.heroes()]:
        im = arcade_reference(sel, i)
        e = torch.load(OUT / 'reference_embeddings' / f'{i}.pt')
        if e['prompt'] != arcade_prompt(i) or e['reference'] != sha256(im.tobytes()).hexdigest():
            raise ValueError(f'Stale reference embedding for column {i}. Run reference again.')
        for seed in a.seeds:
            target = OUT / 'm' / f'{i}_s{seed}.png'
            if target.exists():
                continue
            result = p(image=[im], **_embeds(e), width=W, height=H, true_cfg_scale=a.cfg,
                       num_inference_steps=a.steps, generator=torch.Generator('cuda').manual_seed(seed)).images[0]
            result.save(target.with_suffix('.tmp'), format='PNG')
            target.with_suffix('.tmp').replace(target)
            print('repainted', i, seed, flush=True)

def audit_colour(sel, i, raw):
    """Measure player hue on garment regions selected independently from the arcade originals."""
    import numpy as np
    from PIL import ImageFilter
    colour, k = hero_of(i)
    first = A.CLASSES[k][0]
    bands = {'blu': (230, 34), 'gre': (127, 37), 'red': (358, 24), 'yel': (48, 23)}

    def distance(hue, centre):
        return np.abs((hue - centre + 180) % 360 - 180)

    masks = []
    for col in range(first, first + 4):
        original, _ = A.joined(ROOT / 'build/hdtex_full/originals', sel, col)
        h, s, v = np.asarray(original.convert('HSV')).transpose(2, 0, 1)
        centre, tolerance = bands[hero_of(col)[0]]
        masks.append((distance(h.astype(float) * 360 / 256, centre) <= tolerance)
                     & (s >= 100) & (v >= 45))
    # A green ogre's skin and the wizard's yellow trim can match one target by
    # coincidence. Require other palettes to change colour at the same location.
    reference_mask = masks[i - first] & (np.sum(masks, axis=0) >= 3)
    reference_mask[:53] = False
    reference_mask[293:] = False
    reference_mask[:, :8] = False
    reference_mask[:, -8:] = False
    mask = Image.fromarray(reference_mask.astype('uint8') * 255).filter(ImageFilter.MinFilter(3))
    h, s, v = np.asarray(raw.convert('HSV')).transpose(2, 0, 1)
    valid = (np.asarray(mask.resize(raw.size, Image.Resampling.NEAREST)) > 0) & (s >= 75) & (v >= 40)
    hues = h[valid].astype(float) * 360 / 256
    centre, tolerance = bands[colour]
    hits = distance(hues, centre) <= tolerance
    return dict(column=i, colour=colour, saturated_pixels=len(hues), hue_centre=centre,
                tolerance=tolerance, target_fraction=round(float(hits.mean()), 4) if len(hues) else 0,
                histogram_10deg=np.histogram(hues, bins=np.arange(0, 361, 10))[0].tolist())


def cmd_audit(a):
    sel, _ = A.catalog()
    picks = json.loads(Path(a.pick).read_text()) if a.pick else {}
    for i in a.only or [i for i, *_ in A.heroes()]:
        seed = picks.get(str(i), a.seeds[0])
        with Image.open(OUT / 'm' / f'{i}_s{seed}.png') as raw:
            result = audit_colour(sel, i, raw)
        result['seed'] = seed
        dest = OUT / 'review' / f'hue-{i}.json'
        dest.parent.mkdir(exist_ok=True)
        dest.write_text(json.dumps(result, indent=2))
        print(i, result['colour'], result['saturated_pixels'], result['target_fraction'])

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('phase', choices=['encode', 'master', 'eencode', 'recolour', 'reference', 'repaint', 'audit'])
    ap.add_argument('--only', type=lambda s: [int(x) for x in s.split(',')])
    ap.add_argument('--seeds', type=lambda s: [int(x) for x in s.split(',')], default=[1, 2, 3])
    ap.add_argument('--steps', type=int, default=40)
    ap.add_argument('--cfg', type=float, default=4.0)
    ap.add_argument('--pick')
    a = ap.parse_args()
    {'encode': cmd_encode, 'master': cmd_master, 'eencode': cmd_eencode, 'recolour': cmd_recolour, 'reference': cmd_reference, 'repaint': cmd_repaint, 'audit': cmd_audit}[a.phase](a)


if __name__ == '__main__':
    main()
