#!/usr/bin/env python3
"""Inspect and cut recorded scene streams (.gdlscene, runtime/scene/scene_stream.h).

  python -I tools/scene/stream_tool.py scan STREAM [--every SECONDS]
  python -I tools/scene/stream_tool.py trim STREAM OUT --from SECONDS --to SECONDS

Times are seconds since the first capture of STREAM on the guest field clock, the clock gdl_scene_play --render uses
(vblank count 0x8021CC94, 250,000,000 / 4,140,000 fields per second).

scan lists the header (version, struct sizes), every RAM key frame with the level id (0x8021CBE8) and every change of
game state (0x8021CC00), then the frame count and duration.

trim writes OUT with the header of STREAM unchanged, the newest RAM key frame before the first kept capture (the one
the full stream renders that capture with), every capture and RAM key frame of [from, to], and an END record with the
new counts. The records are copied byte for byte, so the cut stream plays in any gdl_scene_play that plays STREAM.
"""
import argparse, struct, sys

FIELD_HZ = 250_000_000 / 4_140_000
TAG_FRAME, TAG_RAM, TAG_END = 0x4D415246, 0x204D4152, 0x20444E45
RAM_BASE = 0x80000000
LEVEL_ID, GAME_STATE = 0x8021CBE8, 0x8021CC00


class Reader:
    def __init__(self, path):
        self.f = open(path, "rb")
        head = self.f.read(24)
        if head[:8] != b"GDLSCENE":
            raise SystemExit(f"{path}: not a scene stream")
        self.version, self.header_bytes, self.ram_bytes, count = struct.unpack_from("<4I", head, 8)
        self.sizes = list(struct.unpack(f"<{count}I", self.f.read(4 * count)))
        self.header = head + struct.pack(f"<{count}I", *self.sizes)
        self.meta_bytes = self.sizes[0]

    def records(self):
        """Yields (tag, header bytes, payload offset, payload length)."""
        while True:
            h = self.f.read(16)
            if len(h) < 16:
                return
            tag, _, n = struct.unpack("<IIQ", h)
            pos = self.f.tell()
            yield tag, h, pos, n
            self.f.seek(pos + n)

    def read(self, pos, n):
        self.f.seek(pos)
        data = self.f.read(n)
        if len(data) != n:
            raise SystemExit("truncated record")
        return data


def frame_meta(data):
    seq, serial, _t, vbl, _gaps, _cost, _movie, dropped = struct.unpack_from("<QQqIIIiI", data, 0)
    return seq, vbl, dropped


def scan(a):
    r = Reader(a.stream)
    print(f"version {r.version}, guest RAM {r.ram_bytes} bytes, struct sizes {r.sizes}")
    vbl0 = None; frames = 0; last_state = None; last_vbl = 0; next_tick = 0.0
    for tag, _, pos, n in r.records():
        if tag == TAG_FRAME:
            data = r.read(pos, r.meta_bytes + 8)
            seq, vbl, _ = frame_meta(data)
            state, game_time = struct.unpack_from("<If", data, r.meta_bytes)
            if vbl0 is None: vbl0 = vbl
            t = (vbl - vbl0) / FIELD_HZ
            frames += 1; last_vbl = vbl
            if state != last_state:
                print(f"{t:8.2f} s  frame {frames:6d}  seq {seq:6d}  game state {last_state if last_state is None else hex(last_state)} -> {state:#x}")
                last_state = state
            elif a.every and t >= next_tick:
                print(f"{t:8.2f} s  frame {frames:6d}  seq {seq:6d}")
            if a.every:
                while next_tick <= t: next_tick += a.every
        elif tag == TAG_RAM:
            data = r.read(pos, 8 + r.ram_bytes)
            seq = struct.unpack_from("<Q", data, 0)[0]
            level = struct.unpack_from("<I", data, 8 + LEVEL_ID - RAM_BASE)[0]
            state = struct.unpack_from("<I", data, 8 + GAME_STATE - RAM_BASE)[0]
            t = 0.0 if vbl0 is None else (last_vbl - vbl0) / FIELD_HZ
            print(f"{t:8.2f} s  RAM key frame at seq {seq}  level {level:#x} (realm {level >> 8})  game state {state:#x}")
        elif tag == TAG_END:
            print("END", struct.unpack("<4Q", r.read(pos, 32)))
    if vbl0 is None:
        print("no frames"); return
    print(f"{frames} frames, {(last_vbl - vbl0) / FIELD_HZ:.2f} s")


def level_entries(path):
    """Seconds (since the first capture) of every change of game state 0x400B -> 0x400F (a level starts)."""
    r = Reader(path)
    vbl0 = None; last = None; out = []
    for tag, _, pos, n in r.records():
        if tag != TAG_FRAME: continue
        data = r.read(pos, r.meta_bytes + 4)
        _, vbl, _ = frame_meta(data)
        state = struct.unpack_from("<I", data, r.meta_bytes)[0]
        if vbl0 is None: vbl0 = vbl
        if last == 0x400B and state == 0x400F: out.append((vbl - vbl0) / FIELD_HZ)
        last = state
    return out


def trim(a):
    r = Reader(a.stream)
    vbl0 = None; last_ram = None; out = None
    frames = dropped = keys = 0
    for tag, h, pos, n in r.records():
        if tag == TAG_RAM:
            if out is None:
                last_ram = (h, pos, n)
            else:
                out.write(h); out.write(r.read(pos, n)); keys += 1
        elif tag == TAG_FRAME:
            seq, vbl, drop = frame_meta(r.read(pos, r.meta_bytes))
            if vbl0 is None: vbl0 = vbl
            t = (vbl - vbl0) / FIELD_HZ
            if t < a.start: continue
            if t > a.end: break
            if out is None:
                if last_ram is None:
                    raise SystemExit(f"no RAM key frame before {t:.2f} s")
                out = open(a.out, "wb")
                out.write(r.header)
                rh, rpos, rn = last_ram
                out.write(rh); out.write(r.read(rpos, rn)); keys += 1
                first_t = t
            out.write(h); out.write(r.read(pos, n))
            frames += 1; dropped += drop; last_t = t
    if out is None:
        raise SystemExit("no frames in the window")
    out.write(struct.pack("<IIQ", TAG_END, 0, 32)); out.write(struct.pack("<4Q", frames, dropped, keys, 0))
    out.close()
    print(f"{a.out}: {frames} frames, {keys} RAM key frames, source {first_t:.2f}..{last_t:.2f} s ({last_t - first_t:.2f} s)")
    return frames


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("scan"); s.add_argument("stream"); s.add_argument("--every", type=float, default=0.0)
    t = sub.add_parser("trim"); t.add_argument("stream"); t.add_argument("out")
    t.add_argument("--from", dest="start", type=float, required=True); t.add_argument("--to", dest="end", type=float, required=True)
    a = p.parse_args()
    scan(a) if a.cmd == "scan" else trim(a)


if __name__ == "__main__":
    main()
