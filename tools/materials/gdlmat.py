"""GDLMAT01 material-map pack: hashing, BC5 encoding, mip chains, writer and reader.

Format description: runtime/scene_render/material_pack.h and docs/scene_render.md "Material maps".
Pure numpy; deterministic (same inputs -> same bytes).
"""
import struct
import numpy as np

MAGIC = b"GDLMAT01"
ENTRY_MAGIC = 0x544E454D
HEADER = struct.Struct("<8sIIQII")                # magic, version, entry_count, index_offset, flags, pad
INDEX = struct.Struct("<QQII")                    # hash, offset, size, mesh_type_mask
ENTRY_SIZE = 144                                  # see MaterialEntryHeader in material_pack.h
assert HEADER.size == 32 and INDEX.size == 24

MAP_NORMAL, MAP_RM, MAP_HE, MAP_ALBEDO = 0, 1, 2, 3
FMT_NONE, FMT_BC5, FMT_RGBA8 = 0, 1, 2
CLASS_IDS = {"none": 0, "lightmapped": 1, "lit": 2, "metal": 7, "water": 8, "glass": 9}

_M = np.uint64(0x9E3779B97F4A7C15)


def _splitmix(x):
    x = (x + np.uint64(0x9E3779B97F4A7C15)) & np.uint64(0xFFFFFFFFFFFFFFFF)
    x = ((x ^ (x >> np.uint64(30))) * np.uint64(0xBF58476D1CE4E5B9))
    x = ((x ^ (x >> np.uint64(27))) * np.uint64(0x94D049BB133111EB))
    return x ^ (x >> np.uint64(31))


def content_hash(rgba, w, h):
    """Same value as material_content_hash() in runtime/scene_render/material_pack.h (rgba: bytes or uint8 array, w*h*4)."""
    b = np.frombuffer(bytes(rgba), dtype=np.uint8).astype(np.uint64) + np.uint64(1)
    with np.errstate(over="ignore"):
        powers = np.empty(b.size, dtype=np.uint64)
        powers[0] = 1
        powers[1:] = _M
        powers = np.cumprod(powers, dtype=np.uint64)
        s = np.sum(b * powers, dtype=np.uint64)
        x = s ^ (np.uint64(w) << np.uint64(40)) ^ (np.uint64(h) << np.uint64(20)) ^ np.uint64(b.size)
        return int(_splitmix(np.uint64(x)))


# ---------------------------------------------------------------- BC5

def _bc4_blocks(plane):
    """plane: uint8 (H, W), H and W multiples of 4 -> (nblocks, 8) uint8 BC4 blocks, row-major block order."""
    h, w = plane.shape
    blk = plane.reshape(h // 4, 4, w // 4, 4).transpose(0, 2, 1, 3).reshape(-1, 16).astype(np.int32)
    hi = blk.max(axis=1)
    lo = blk.min(axis=1)
    e0, e1 = hi, lo                                   # e0 >= e1: the 8-level mode (e0 == e1 is a flat block, all indices 0)
    k = np.arange(8)
    w0 = np.array([7, 0, 6, 5, 4, 3, 2, 1])
    w1 = np.array([0, 7, 1, 2, 3, 4, 5, 6])
    # palette in 1/7 units to keep the arithmetic exact like the decoder (integer division by 7 truncates in hardware;
    # the nearest-level search below uses the exact fractions, which is within half a level of any decoder)
    pal = (e0[:, None] * w0[None, :] + e1[:, None] * w1[None, :]) / 7.0
    idx = np.abs(blk[:, :, None] - pal[:, None, :]).argmin(axis=2).astype(np.uint64)      # (n, 16)
    shifts = (np.arange(16, dtype=np.uint64) * np.uint64(3))
    bits = (idx << shifts[None, :]).sum(axis=1, dtype=np.uint64)
    out = np.empty((blk.shape[0], 8), dtype=np.uint8)
    out[:, 0] = e0
    out[:, 1] = e1
    for j in range(6):
        out[:, 2 + j] = ((bits >> np.uint64(8 * j)) & np.uint64(0xFF)).astype(np.uint8)
    return out


def encode_bc5(r, g):
    """r, g: uint8 (H, W) -> bytes of BC5 blocks (red block then green block per 4x4)."""
    br, bg = _bc4_blocks(r), _bc4_blocks(g)
    return np.concatenate([br, bg], axis=1).tobytes()


def decode_bc5(data, w, h):
    """Inverse of encode_bc5 for tests: -> (r, g) uint8 arrays (H, W)."""
    blocks = np.frombuffer(data, dtype=np.uint8).reshape(-1, 16)
    out = []
    for c in range(2):
        b = blocks[:, c * 8:(c + 1) * 8].astype(np.int32)
        e0, e1 = b[:, 0], b[:, 1]
        bits = np.zeros(b.shape[0], dtype=np.uint64)
        for j in range(6):
            bits |= b[:, 2 + j].astype(np.uint64) << np.uint64(8 * j)
        w0 = np.array([7, 0, 6, 5, 4, 3, 2, 1])
        w1 = np.array([0, 7, 1, 2, 3, 4, 5, 6])
        pal = (e0[:, None] * w0[None, :] + e1[:, None] * w1[None, :]) // 7
        idx = np.stack([(bits >> np.uint64(3 * i)) & np.uint64(7) for i in range(16)], axis=1).astype(np.int64)
        vals = np.take_along_axis(pal, idx, axis=1)
        out.append(vals.reshape(h // 4, w // 4, 4, 4).transpose(0, 2, 1, 3).reshape(h, w).astype(np.uint8))
    return out[0], out[1]


# ---------------------------------------------------------------- mips

def box_down(a):
    """Halve (H, W, C) float array by a 2x2 box (edge-clamped for odd sizes)."""
    h, w = a.shape[:2]
    nh, nw = max(1, h // 2), max(1, w // 2)
    y0 = np.minimum(np.arange(nh) * 2, h - 1); y1 = np.minimum(np.arange(nh) * 2 + 1, h - 1)
    x0 = np.minimum(np.arange(nw) * 2, w - 1); x1 = np.minimum(np.arange(nw) * 2 + 1, w - 1)
    return (a[y0][:, x0] + a[y0][:, x1] + a[y1][:, x0] + a[y1][:, x1]) * 0.25


def mip_count(w, h, min_dim=1):
    n = 1
    while max(w, h) > 1 and min(w, h) > min_dim:
        w, h = max(1, w // 2), max(1, h // 2)
        n += 1
    return n


def pack_bc5_chain(chan_a, chan_b, levels):
    """chan_a/b: float (H, W) in 0..1 -> concatenated BC5 mip levels (level 0 first). levels: how many levels to store."""
    a = np.stack([chan_a, chan_b], axis=2)
    out = []
    for _ in range(levels):
        h, w = a.shape[:2]
        q = np.clip(np.rint(a * 255.0), 0, 255).astype(np.uint8)
        hh, ww = max(4, (h + 3) // 4 * 4), max(4, (w + 3) // 4 * 4)
        if (hh, ww) != (h, w):                        # lowest mips smaller than one block: pad by replication
            q = np.pad(q, ((0, hh - h), (0, ww - w), (0, 0)), mode="edge")
        out.append(encode_bc5(q[:, :, 0], q[:, :, 1]))
        a = box_down(a)
    return b"".join(out)


# ---------------------------------------------------------------- pack

class Entry:
    def __init__(self, hash_, w, h, mip_count, maps, cls=0, profile=0, normal_strength=1.0, height_scale=0.0, emissive_gain=0.0,
                 rough_bias=0.0, tint=(1.0, 1.0, 1.0), rt_emission=0.0, metallic_force=-1.0, roughness_force=-1.0,
                 flags=0, mesh_type_mask=0):
        self.hash, self.w, self.h, self.mip_count = hash_, w, h, mip_count
        self.maps = maps                              # {kind: (format, bytes)}
        self.cls, self.profile = cls, profile
        self.normal_strength, self.height_scale, self.emissive_gain, self.rough_bias = normal_strength, height_scale, emissive_gain, rough_bias
        self.tint, self.rt_emission = tuple(tint), rt_emission
        self.metallic_force, self.roughness_force = metallic_force, roughness_force
        self.flags, self.mesh_type_mask = flags, mesh_type_mask

    def blob(self):
        mask = 0
        offs, sizes, fmts = [0] * 4, [0] * 4, [0] * 4
        body = b""
        base = ENTRY_SIZE
        for k in range(4):
            if k in self.maps:
                fmt, data = self.maps[k]
                mask |= 1 << k
                offs[k], sizes[k], fmts[k] = base + len(body), len(data), fmt
                body += data
        # struct layout: floats between profile and flags are 4 + 3 + 1 + 2; build explicitly
        head = struct.pack("<IHHBBBB", ENTRY_MAGIC, self.w, self.h, self.mip_count, mask, self.cls, self.profile)
        head += struct.pack("<4f", self.normal_strength, self.height_scale, self.emissive_gain, self.rough_bias)
        head += struct.pack("<3f", *self.tint) + struct.pack("<f", self.rt_emission)
        head += struct.pack("<2f", self.metallic_force, self.roughness_force)
        head += struct.pack("<I", self.flags)
        head += struct.pack("<4I", *offs) + struct.pack("<4I", *sizes) + struct.pack("<4I", *fmts) + bytes(40)
        assert len(head) == 144, len(head)
        return head + body


def write_pack(path, entries):
    entries = sorted(entries, key=lambda e: (e.hash, e.mesh_type_mask))
    blobs = [e.blob() for e in entries]
    out = bytearray(HEADER.size)
    index = []
    for e, b in zip(entries, blobs):
        index.append((e.hash, len(out), len(b), e.mesh_type_mask))
        out += b
    index_offset = len(out)
    for rec in index:
        out += INDEX.pack(*rec)
    out[:HEADER.size] = HEADER.pack(MAGIC, 1, len(entries), index_offset, 0, 0)
    with open(path, "wb") as f:
        f.write(out)
    return len(out)


def read_pack(path):
    """-> list of dicts (hash, mesh_type_mask, header fields, per-map (format, bytes)). Validates like the C++ loader."""
    data = open(path, "rb").read()
    magic, version, count, index_offset, flags, _ = HEADER.unpack_from(data, 0)
    assert magic == MAGIC and version == 1, "bad header"
    assert index_offset + count * INDEX.size <= len(data), "index outside the file"
    out = []
    for i in range(count):
        h, off, size, mask = INDEX.unpack_from(data, index_offset + i * INDEX.size)
        assert off >= HEADER.size and off + size <= index_offset and size >= ENTRY_SIZE
        blob = data[off:off + size]
        (m, w, hh, mips, mapmask, cls, profile) = struct.unpack_from("<IHHBBBB", blob, 0)
        assert m == ENTRY_MAGIC and w and hh and 0 < mips <= 16
        ns, hs, eg, rb = struct.unpack_from("<4f", blob, 12)
        tint = struct.unpack_from("<3f", blob, 28)
        rt_em, mf, rf = struct.unpack_from("<3f", blob, 40)
        eflags, = struct.unpack_from("<I", blob, 52)
        offs = struct.unpack_from("<4I", blob, 56); sizes = struct.unpack_from("<4I", blob, 72); fmts = struct.unpack_from("<4I", blob, 88)
        maps = {}
        for k in range(4):
            if mapmask & (1 << k):
                assert offs[k] + sizes[k] <= size and fmts[k] in (FMT_BC5, FMT_RGBA8)
                maps[k] = (fmts[k], blob[offs[k]:offs[k] + sizes[k]])
        out.append(dict(hash=h, mesh_type_mask=mask, w=w, h=hh, mips=mips, cls=cls, profile=profile, normal_strength=ns,
                        height_scale=hs, emissive_gain=eg, rough_bias=rb, tint=tint, rt_emission=rt_em,
                        metallic_force=mf, roughness_force=rf, flags=eflags, maps=maps))
    return out
