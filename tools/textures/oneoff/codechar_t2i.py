"""Paint a code character from text with Qwen-Image-2512 (hd_select_scratch's approved text-to-image setup), for
characters whose panel-edit painting traced the low-poly model too closely (2026-12-02: Sky General).
  python -I tools/textures/oneoff/codechar_t2i.py enc gep      # text encoder alone on the GPU
  python -I tools/textures/oneoff/codechar_t2i.py gen gep 1,2,3
Output build/selart_new/raw/<id>_x<seed>.png (672 x 1920); then hd_codechar_finish.py <id>=x<seed>.
"""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hd_select_scratch as S                 # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
OUT = ROOT / 'build/selart_new'
HERO = {
    'gep': ('The Sky General, a tall sinister reptilian cobra-man warlock. His head is a lime-green scaly cobra head with '
            'narrow glowing red eyes and a broad flared dark-green cobra hood framing it; a long thin green forked tongue-like '
            'tendril hangs from his jaw down over his chest. Powerful bare lime-green scaly arms. Heavy dark grey iron '
            'gauntlets cover his forearms and hands. He wears a sleeveless black quilted tunic with three short horizontal '
            'gold bars on one breast and a square gold glyph on the other, a black sash belt, and a long black robe skirt '
            'split at the front with a worn tan cloth panel hanging on one side; dark grey leggings and black leather boots. '
            'In his right hand he grips a tall staff with a green-wrapped upper shaft and a dark wooden lower shaft, topped '
            'with a large glowing golden-yellow faceted crystal. Standing tall facing the viewer, staff planted upright '
            'beside him, his left gauntleted fist low at his side, whole body visible from the top of the hood to the boots.'),
    'get': ('The Town General, Death: a gaunt, terrifying undead reaper with chalk-white skin and a blood-smeared white skull '
            'face with glowing red eye sockets, under a pointed bright cyan-turquoise hood. A long mane of straight '
            'cyan-turquoise hair-like strands falls from the hood down the front of his body to his knees, and a ragged layered '
            'cyan-turquoise feathered cape covers his shoulders. Bare chalk-white bony chest and arms smeared with fresh red '
            'blood, white bony hands. A short golden-yellow waist wrap and baggy puffed golden-yellow harem trousers gathered '
            'below the knees, torn and stained with blood; bony white shins with bloody knees and ankles; bare white bony feet. '
            'In his right hand he holds a tall plain dark wooden scythe upright, its long curved steel blade at the top '
            'splashed with blood. Standing tall and ominous facing the viewer, his left bony hand held before his chest, '
            'whole body visible from the top of the hood to the feet.'),
    'nud': ('The Valkyrie: an athletic, strong young woman warrior with long straight light-brown hair, a confident '
            'determined face, wearing a thick fluffy white towelling bath robe that reaches her knees, belted firmly at the '
            'waist with its white belt, the collar closed, sleeves to the wrists; bare lower legs and bare feet. In her raised '
            'right hand she holds a gleaming silver broadsword with a gold crossguard pointing upward; her left arm hangs at '
            'her side. Standing upright facing the viewer, whole body visible from the top of her head to her bare feet.'),
}


def main():
    import torch
    phase, d = sys.argv[1], sys.argv[2]
    emb = OUT / 'embeds' / f'{d}_t2i.pt'
    if phase == 'enc':
        p = S.text_pipe()
        with torch.no_grad():
            pe, pm = p.encode_prompt(prompt=S.STYLE + HERO[d], device='cuda')
            ne, nm = p.encode_prompt(prompt=S.NEG, device='cuda')
        torch.save({'pe': pe.cpu(), 'pm': S._c(pm), 'ne': ne.cpu(), 'nm': S._c(nm)}, emb)
        print('encoded', d, flush=True)
        return
    p = S.gen_pipe(); e = torch.load(emb)
    for seed in [int(s) for s in sys.argv[3].split(',')]:
        f = OUT / 'raw' / f'{d}_x{seed}.png'
        if f.exists():
            continue
        r = p(**S._embeds(e), true_cfg_scale=4.0, num_inference_steps=40, width=S.W, height=S.H,
              generator=torch.Generator('cuda').manual_seed(seed)).images[0]
        r.save(f); print('painted', d, seed, flush=True)


if __name__ == '__main__':
    main()
