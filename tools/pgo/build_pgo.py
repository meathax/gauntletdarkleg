"""Profile-guided build of gdl_port (Clang IR PGO + ThinLTO).

  python -I tools/pgo/build_pgo.py --out build/pgo [--generated-dir recomp/generated_agent_cpu6]
                                   [--jobs 12] [--reuse-profile] [--no-gate]

Steps, all inside --out (nothing else in the tree is written):
  1. instrumented/   the normal Release + ThinLTO configuration with -fprofile-generate
  2. train/          the 160 s regression replay on the instrumented binary; its
                     output must already pass the gate (instrumentation does not
                     change behaviour), which also proves the profile is complete
  3. gdl.profdata    llvm-profdata merge of the raw profiles
  4. optimized/      the same configuration with -fprofile-use
  5. gate/           the regression replay on the optimized binary

The profile flags are passed on the cmake command line (CMAKE_C_FLAGS,
CMAKE_CXX_FLAGS, CMAKE_EXE_LINKER_FLAGS); CMakeLists.txt needs no option.
No source or semantic option differs between the two builds and a plain build.
Exit status 0 only if every step and both gates pass.
"""
import argparse, hashlib, os, pathlib, shutil, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
TOOLCHAIN = pathlib.Path("C:/Users/meath/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin")
PYTHON = pathlib.Path(os.environ.get("GDL_PYTHON", sys.executable)).resolve()
# Gate = the output of a PLAIN (non-PGO) build of HEAD 75127ee6 (re-verified 2026-12-01: three runs, identical);
# re-derive from a plain build whenever the game source changes the replay output.
GATE = {
    "final.snap": "fde7049b2f1cee788a8320c574ee1a6d95e4c2c3505cc0dc6ce3d1423d170f5c",
    "audio.gdlpcm": "b09423b6fa07fc95e3238d921c353fe3d40708a940481fbda35d10d4b142c81f",
    "frame.ppm": "d9eb87f24f46f21d45b7787637389ca7bc403bcd2930b0bfa83db2616989d274",
}
GATE_LINES = ("instructions=38603206869 cycles=40000000001",
              "GPU actual frames=9353 draws=4035898 swaps=4564 packets=16329469")


def run(cmd, log, env=None):
    with open(log, "w", encoding="utf-8", errors="replace") as f:
        r = subprocess.run([str(c) for c in cmd], cwd=ROOT, stdout=f, stderr=subprocess.STDOUT, env=env)
    if r.returncode:
        sys.exit(f"FAILED ({r.returncode}): {' '.join(str(c) for c in cmd[:4])} ... see {log}")


def configure_and_build(build, generated, recompiler, flags, link_flags, jobs, toolchain, source=None):
    cmake = toolchain / "cmake.exe"
    args = [cmake, "-S", source or ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
            f"-DCMAKE_C_COMPILER={(toolchain / 'clang.exe').as_posix()}",
            f"-DCMAKE_CXX_COMPILER={(toolchain / 'clang++.exe').as_posix()}",
            f"-DCMAKE_MAKE_PROGRAM={(toolchain / 'ninja.exe').as_posix()}",
            "-DGDL_ENABLE_THINLTO=ON", "-DGDL_ENABLE_RASTER_THINLTO=ON",
            f"-DPython3_EXECUTABLE={PYTHON}",
            "-DGDL_ENABLE_SDL=ON", "-DGDL_BUILD_GAME=ON", "-DGDL_BUILD_TESTS=OFF",
            f"-DGDL_GENERATED_DIR={generated.as_posix()}",
            f"-DGDL_RECOMPILER_BUILD_DIR={recompiler.as_posix()}",
            f"-DCMAKE_C_FLAGS={flags}", f"-DCMAKE_CXX_FLAGS={flags}",
            f"-DCMAKE_EXE_LINKER_FLAGS={link_flags}"]
    env = dict(os.environ)
    env["PATH"] = str(toolchain) + os.pathsep + env.get("PATH", "")
    build.mkdir(parents=True, exist_ok=True)
    run(args, build / "pgo_configure.log", env)
    run([cmake, "--build", build, "--parallel", str(jobs)], build / "pgo_build.log", env)
    exe = build / "gdl_port.exe"
    if not exe.is_file():
        sys.exit(f"no executable in {build}")
    return exe


# Second training run (2026-11-18, perf_pacing): the play presets draw with the GPU renderer and the scene source,
# which the default (software) replay never executes. Not gated (fast GPU mode changes frame.ppm by design).
PLAY_TRAINING_ENV = {"GDL_RENDERER": "gpu", "GDL_RENDER_EXACT": "0", "GDL_RENDER_SCALE": "match", "GDL_SCENE_SOURCE": "1",
                     "GDL_SCENE_OFFSCREEN": "1920x1080", "GDL_SCENE_OFFSCREEN_HZ": "120", "GDL_SCENE_INTERPOLATE": "1",
                     "GDL_SCENE_MSAA": "4", "GDL_SCENE_ASPECT": "16:9", "GDL_SCENE_CULL_MARGIN": "1.15"}


def replay(exe, out, extra_env=None, gate=True):
    if out.exists():
        shutil.rmtree(out)
    env = dict(os.environ)
    env.update(extra_env or {})
    start = time.perf_counter()
    r = subprocess.run([sys.executable, "-I", str(ROOT / "tools/run_replay.py"), "--out", str(out), "--exe", str(exe)],
                       cwd=ROOT, env=env, capture_output=True, text=True)
    if not gate:
        return ([] if r.returncode in (0, 1) and (out / "stdout.log").is_file() else [f"runner exit {r.returncode}"]), time.perf_counter() - start, ""
    seconds = time.perf_counter() - start
    text = (out / "stdout.log").read_text(encoding="utf-8", errors="replace") if (out / "stdout.log").is_file() else ""
    problems = [f"missing line: {line}" for line in GATE_LINES if line not in text]
    for name, expected in GATE.items():
        path = out / name
        actual = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else "missing"
        if actual != expected:
            problems.append(f"{name}: {actual}")
    if r.returncode:
        problems.append(f"runner exit {r.returncode}")
    coverage = [line for line in text.splitlines() if line.startswith("Fast block")]
    return problems, seconds, coverage[0] if coverage else ""


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", required=True)
    p.add_argument("--generated-dir", default=str(ROOT / "recomp/generated_agent_cpu6"))
    p.add_argument("--recompiler-build-dir", default=str(ROOT / "build/n64recomp"))
    p.add_argument("--toolchain", default=str(TOOLCHAIN))
    p.add_argument("--jobs", type=int, default=12)
    p.add_argument("--reuse-profile", action="store_true", help="skip steps 1-3 when gdl.profdata exists")
    p.add_argument("--no-gate", action="store_true", help="skip step 5")
    p.add_argument("--play-training", action="store_true", help="also train on a GPU renderer + scene source replay")
    a = p.parse_args()
    out = pathlib.Path(a.out)
    out = (out if out.is_absolute() else ROOT / out).resolve()
    generated = pathlib.Path(a.generated_dir)
    generated = (generated if generated.is_absolute() else ROOT / generated).resolve()
    recompiler = pathlib.Path(a.recompiler_build_dir)
    recompiler = (recompiler if recompiler.is_absolute() else ROOT / recompiler).resolve()
    toolchain = pathlib.Path(a.toolchain)
    out.mkdir(parents=True, exist_ok=True)
    profdata = out / "gdl.profdata"

    if not (a.reuse_profile and profdata.is_file()):
        raw = out / "raw"
        if raw.exists():
            shutil.rmtree(raw)
        raw.mkdir()
        generate = "-fprofile-generate"  # the raw file location comes from LLVM_PROFILE_FILE
        print("[1/5] instrumented build", flush=True)
        exe = configure_and_build(out / "instrumented", generated, recompiler, generate, generate, a.jobs, toolchain)
        print("[2/5] training replay (160 s of game time)", flush=True)
        problems, seconds, coverage = replay(exe, out / "train",
                                             {"LLVM_PROFILE_FILE": (raw / "gdl-%p-%m.profraw").as_posix()})
        print(f"      host {seconds:.1f} s; {coverage}")
        if problems:
            sys.exit("training run failed the gate: " + "; ".join(problems))
        if a.play_training:
            print("[2b/5] training replay with the play renderer (GPU, scene source, offscreen presenter)", flush=True)
            env = dict(PLAY_TRAINING_ENV, LLVM_PROFILE_FILE=(raw / "gdl-play-%p-%m.profraw").as_posix())
            problems, seconds, _ = replay(exe, out / "train_play", env, gate=False)
            print(f"      host {seconds:.1f} s")
            if problems:
                sys.exit("play training run failed: " + "; ".join(problems))
        raws = sorted(raw.glob("*.profraw"))
        if not raws:
            sys.exit(f"no raw profile was written to {raw}")
        # A run killed by a shutdown watchdog exits without writing its profile: never merge a partial set.
        if a.play_training and not any(p.name.startswith("gdl-play-") for p in raws):
            sys.exit(f"play training wrote no raw profile to {raw} (process killed before exit?)")
        if not any(not p.name.startswith("gdl-play-") for p in raws):
            sys.exit(f"default training wrote no raw profile to {raw}")
        print(f"[3/5] merging {len(raws)} raw profile(s)", flush=True)
        run([toolchain / "llvm-profdata.exe", "merge", "-o", profdata, *raws], out / "profdata_merge.log")
    else:
        print("[1-3/5] reusing", profdata)

    use = f'-fprofile-use="{profdata.as_posix()}" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin'
    print("[4/5] optimized build", flush=True)
    exe = configure_and_build(out / "optimized", generated, recompiler, use, "", a.jobs, toolchain)
    print("      ", exe)
    if not a.no_gate:
        print("[5/5] gate replay on the optimized binary", flush=True)
        problems, seconds, coverage = replay(exe, out / "gate")
        print(f"      host {seconds:.1f} s (single run; not a timing); {coverage}")
        if problems:
            sys.exit("optimized binary FAILED the gate: " + "; ".join(problems))
        print("      gate passed: instruction/cycle/GPU lines and all three hashes")
    print("PGO binary:", exe)


if __name__ == "__main__":
    main()
