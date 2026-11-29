#!/usr/bin/env python3
"""Runs exported scene sets through the module harness (gdl_upscale_test --ext) and through the presenter
stage (gdl_upscale_stage_test), then compares both against the sequence's reference with analyse_game.py.
docs/upscalers.md section 16.4.

usage: python -I tools/upscale/run_stage_check.py BUILD_DIR SCENE_BIN OUT_DIR CASE [CASE ...]
CASE   name=SET_PREFIX|REF_PREFIX|TECH|QUALITY|OW|OH[|mask]
       REF_PREFIX: reference sequence at the output size; "_ref3d" sets (agent_scene2) or plain sets
       whose _3d.png is the reference (prefix it with "plain@").
Writes OUT_DIR/<name>/{h,s}_NNNN.png and prints one line per case.
"""
import os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
MODE = {"dlss": "dlss", "fsr": "fsr", "xess": "xess", "none": "copy"}


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:
        sys.stdout.write(r.stdout[-3000:] + r.stderr[-3000:])
        raise SystemExit("failed: " + " ".join(cmd))
    return r.stdout + r.stderr


def analyse(ref, outd, names, first):
    # analyse_game.py needs numpy and Pillow: ANALYSE_PYTHON (default "py -3.14") runs it.
    args = os.environ.get("ANALYSE_PYTHON", "py -3.14").split() + ["-I", os.path.join(HERE, "analyse_game.py")]
    if ref.startswith("plain@"):
        args += ["--plain-ref"]
        ref = ref[6:]
    out = run(args + [ref, outd] + names + ["--from", str(first)])
    rows = {}
    for line in out.splitlines():
        p = line.split()
        if p and p[0] in names:
            rows[p[0]] = [float(x) for x in p[1:5]]
    return rows, out


def main():
    build, scene, outroot, cases = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4:]
    first = 16
    print("%-22s %8s %8s %8s   %7s %7s   %7s" % ("case", "harness", "stage", "delta", "worst h", "worst s", "edge s"))
    for c in cases:
        name, spec = c.split("=", 1)
        parts = spec.split("|")
        setp, ref, tech, q, ow, oh = parts[:6]
        mask = len(parts) > 6 and parts[6] == "mask"
        outd = os.path.join(outroot, name)
        os.makedirs(outd, exist_ok=True)
        n = 0
        while os.path.exists("%s_f%03d.json" % (setp, n)):
            n += 1
        mode = "%s-%s" % (MODE[tech], q) if tech != "none" else "copy"
        log = run([os.path.join(build, "gdl_upscale_test.exe"), "--scene", scene, "--ext", setp, "--mode", mode, "--ow", ow, "--oh", oh,
                   "--dump-hudless", "--dump-range", "0", str(n - 1), "--out", outd, "--prefix", "h", "--mask", "1" if mask else "0"])
        log2 = run([os.path.join(build, "gdl_upscale_stage_test.exe"), "--ext", setp, "--tech", tech, "--quality", q, "--ow", ow, "--oh", oh,
                    "--out", outd, "--name", "s", "--mask", "1" if mask else "0"])
        open(os.path.join(outd, "harness.log"), "w").write(log)
        open(os.path.join(outd, "stage.log"), "w").write(log2)
        rows, text = analyse(ref, outd, ["h", "s"], first)
        open(os.path.join(outd, "analyse.txt"), "w").write(text)
        h, s = rows["h"], rows["s"]
        print("%-22s %8.2f %8.2f %+8.3f   %7.2f %7.2f   %7.3f" % (name, h[0], s[0], s[0] - h[0], h[1], s[1], s[2]))
        sys.stdout.flush()


if __name__ == "__main__":
    main()
