# One-off without the 4x model images: the skull art is taken from the previous 8x piece (inside its ellipse it is
# exactly enlarge() of the model image), the plate fill from the band's kept 4x model image.
import sys; sys.path.insert(0, 'tools/textures')
import numpy as np; from PIL import Image; import hd_hud_metal as M
prev = np.asarray(Image.open(sys.argv[1]).convert('RGBA')).astype(np.float32)
band4 = np.asarray(Image.open(sys.argv[2]).convert('RGBA'))
real = M.enlarge
def fake(a):
    if a.shape[:2] == (64, 256):
        return np.dstack([prev[..., :3] * prev[..., 3:] / 255.0, prev[..., 3]]), None
    return real(a)
M.enlarge = fake
out = M.piece('a7f2f3a0693961ac', np.zeros((64, 256, 4), np.uint8), band4)
Image.fromarray(out, 'RGBA').save(sys.argv[3], optimize=True)
