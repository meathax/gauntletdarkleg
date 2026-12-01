"""Replaces one model in an installed 3D-pickup pack without touching the others, and proves it.

    python tools/props3d/splice_prop.py splice OLD_PREFIX PART_PREFIX OUT_PREFIX
    python tools/props3d/splice_prop.py compare A_PREFIX B_PREFIX
    python tools/props3d/splice_prop.py drop OLD_PREFIX OUT_PREFIX NAME [NAME ...]

PART_PREFIX is a pack holding only the new record(s) (pack_props.py --only NAME). Each of its records replaces the
record of OLD whose item-name list is the same (same place in the record order), or, when OLD has no such record, is
appended after OLD's records (round 2: new item types; several records may share item names, e.g. a boot and its two
wings, so a record replaces at most one old record and the old records are matched in order); the material entry of a
replaced record's albedo is dropped (unless another record still uses that albedo) and the part's entries are added. Every other record
and every other material entry is copied byte for byte. `compare` lists, per record and per material entry, whether the
two packs hold identical bytes.
"""
import pathlib, struct, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent / 'materials'))
import gdlmat  # noqa: E402


def records(path):
    """GDLPROP1 -> (version, [dict(names, raw, albedo_hash)])."""
    d = pathlib.Path(path).read_bytes()
    assert d[:8] == b'GDLPROP1', path
    ver, n = struct.unpack_from('<II', d, 8)
    p, out = 16, []
    for _ in range(n):
        s = p
        nn, = struct.unpack_from('<I', d, p); p += 4
        names = tuple(d[p + 16 * i:p + 16 * i + 16].rstrip(b'\0').decode() for i in range(nn)); p += 16 * nn
        fit, spin, lift, flags, nv, ni = struct.unpack_from('<fffIII', d, p); p += 24 + nv * 32 + ni * 4
        w, h = struct.unpack_from('<II', d, p); p += 8
        rgba = d[p:p + w * h * 4]; p += w * h * 4
        out.append(dict(names=names, raw=d[s:p], hash=gdlmat.content_hash(rgba, w, h), fit=fit, flags=flags, nv=nv, tris=ni // 3))
    assert p == len(d), 'trailing bytes'
    return ver, out


def entries(path):
    """GDLMAT01 -> [(hash, mesh_type_mask, raw entry blob)] in file order."""
    d = pathlib.Path(path).read_bytes()
    magic, ver, count, index_offset, flags, _ = gdlmat.HEADER.unpack_from(d, 0)
    assert magic == gdlmat.MAGIC and ver == 1
    out = []
    for i in range(count):
        h, off, size, mask = gdlmat.INDEX.unpack_from(d, index_offset + i * gdlmat.INDEX.size)
        out.append((h, mask, d[off:off + size]))
    return out


def write_entries(path, ents):
    ents = sorted(ents, key=lambda e: (e[0], e[1]))           # the order gdlmat.write_pack uses
    out = bytearray(gdlmat.HEADER.size); index = []
    for h, mask, blob in ents:
        index.append((h, len(out), len(blob), mask)); out += blob
    io = len(out)
    for r in index: out += gdlmat.INDEX.pack(*r)
    out[:gdlmat.HEADER.size] = gdlmat.HEADER.pack(gdlmat.MAGIC, 1, len(ents), io, 0, 0)
    pathlib.Path(path).write_bytes(bytes(out))


def splice(old, part, out):
    ver, recs = records(old + '.gdlprop')
    _, new = records(part + '.gdlprop')
    ents = entries(old + '.gdlmat')
    taken = set()
    for r in new:
        i = next((k for k, o in enumerate(recs) if o['names'] == r['names'] and k not in taken), None)
        if i is None:
            recs.append(r); taken.add(len(recs) - 1); continue
        taken.add(i)
        gone = recs[i]['hash']
        recs[i] = r
        if all(o['hash'] != gone for o in recs):
            ents = [e for e in ents if e[0] != gone]
    have = {(e[0], e[1]) for e in ents}
    for e in entries(part + '.gdlmat'):
        if (e[0], e[1]) not in have: ents.append(e)
    blob = b'GDLPROP1' + struct.pack('<II', ver, len(recs)) + b''.join(r['raw'] for r in recs)
    pathlib.Path(out).parent.mkdir(parents=True, exist_ok=True)
    pathlib.Path(out + '.gdlprop').write_bytes(blob)
    write_entries(out + '.gdlmat', ents)


def drop(old, out, names):
    """Removes every record naming one of `names` (the arcade draw comes back) and the material entries only they used."""
    ver, recs = records(old + '.gdlprop')
    ents = entries(old + '.gdlmat')
    keep = [r for r in recs if not set(r['names']) & set(names)]
    for r in recs:
        if r not in keep: print('dropped', '+'.join(r['names']), 'tris', r['tris'])
    used = {r['hash'] for r in keep}
    gone = {r['hash'] for r in recs} - used
    ents = [e for e in ents if e[0] not in gone]
    blob = b'GDLPROP1' + struct.pack('<II', ver, len(keep)) + b''.join(r['raw'] for r in keep)
    pathlib.Path(out).parent.mkdir(parents=True, exist_ok=True)
    pathlib.Path(out + '.gdlprop').write_bytes(blob)
    write_entries(out + '.gdlmat', ents)


def compare(a, b):
    va, ra = records(a + '.gdlprop'); vb, rb = records(b + '.gdlprop')
    print(f'records: {len(ra)} / {len(rb)}, version {va} / {vb}')
    for y in rb[len(ra):]:
        print(f"  ADDED     {'+'.join(y['names']):<36} tris {y['tris']}, fit {y['fit']:.3f}, flags {y['flags']:#x}")
    for x, y in zip(ra, rb):
        same = x['raw'] == y['raw']
        print(f"  {'IDENTICAL' if same else 'CHANGED  '} {'+'.join(x['names']):<36} {'' if same else '+'.join(y['names'])}"
              + ('' if same else f"  tris {x['tris']} -> {y['tris']}, fit {x['fit']:.3f} -> {y['fit']:.3f}"))
    ea = {(h, m): blob for h, m, blob in entries(a + '.gdlmat')}; eb = {(h, m): blob for h, m, blob in entries(b + '.gdlmat')}
    print(f'material entries: {len(ea)} / {len(eb)}')
    for k in sorted(set(ea) | set(eb)):
        st = 'IDENTICAL' if ea.get(k) == eb.get(k) else ('ONLY IN A' if k not in eb else 'ONLY IN B' if k not in ea else 'CHANGED  ')
        print(f'  {st} {k[0]:016x} mask {k[1]}')


if __name__ == '__main__':
    if sys.argv[1] == 'splice': splice(*sys.argv[2:5])
    elif sys.argv[1] == 'drop': drop(sys.argv[2], sys.argv[3], sys.argv[4:])
    else: compare(*sys.argv[2:4])
