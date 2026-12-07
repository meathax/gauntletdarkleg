r"""Build the committed source (git HEAD) into the folder Play-Gauntlet.cmd starts.

    python -I tools/package/make_play_build.py [--name play] [--generated DIR] [--jobs 12]
                                               [--no-build] [--keep-export]

Steps (the same options as tools/build_clean_head.sh):
  1. refuse to start while another build of this folder runs (lock file build/NAME.lock with
     the owner's PID) or while build/NAME/gdl_port.exe is running;
  2. export HEAD with "git archive" into build/NAME_src (fresh each time; the byte-exact vendor
     folders and the SDL3 / N64Recomp / vendor SDK junctions as in build_clean_head.sh);
  3. configure and build into build/NAME (Release, ThinLTO, SDL, game, no tests; generated
     tree recomp/generated_agent_cpu6 unless --generated or GDL_GENERATED_DIR names another);
  4. stage beside the executable: runtime_dlls/ (tools/upscale/stage_dlls.py, the committed production bundle), librashader.dll / dxcompiler.dll / dxil.dll, and the CRT shader
     package (presets/, shaders/ from tools/post/make_shader_package.py);
  5. write build/NAME/SOURCE_COMMIT (full hash, date, generated tree) and remove the export.

--no-build skips steps 2-3 and only stages into an existing build/NAME (for testing the script).
Step 3 is profile-guided by default (2026-11-18). The committed profile tools/pgo/gdl.profdata (merged and sparse,
trained on the 160 s regression replay plus the play-renderer replay) is used when present:
no instrumented build and no training, just the optimized build and the gate replay (about the time of a plain build
plus the replay). If it is missing the script prints a warning and builds plain (non-PGO) rather than failing.
--pgo-train retrains instead (instrumented build, two training replays, optimized build and gate replay, about 3x the
time of a plain build) and keeps the new merged profile as build/NAME/gdl.profdata; copy it over tools/pgo/ (after
llvm-profdata merge -sparse) to commit it. --no-pgo builds plain. --pgo-profile FILE (alias --profile) builds with
another prebuilt merged .profdata instead (e.g. the out/gdl.profdata of an earlier PGO build, or tools/pgo/build_pgo.py's
gdl.profdata): no instrumented build and no training, just the optimized build and the gate replay. The file must
exist and be a readable LLVM profile (llvm-profdata show); its SHA-256 is recorded in build/NAME/SOURCE_COMMIT
(profile_sha256=) and so in the package manifest. It cannot be combined with --no-pgo. A profile is only valid for the
source it was trained on: the build tolerates stale functions (-Wno-profile-instr-out-of-date) but loses their gains.
build/native is never read or written.
"""
import argparse, hashlib, os, pathlib, shutil, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
TOOLS = pathlib.Path("C:/Users/meath/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin")
PYTHON = pathlib.Path(os.environ.get("GDL_PYTHON", sys.executable)).resolve()
DEFAULT_PROFILE = ROOT / "tools" / "pgo" / "gdl.profdata"
VENDOR_EXACT = ["imgui", "recomp_common_ui", "gdl_video_settings_reference", "mame_hotspots", "mame_uart", "mame_voodoo"]


def pid_alive(pid):
    r = subprocess.run(["tasklist", "/FI", f"PID eq {pid}", "/NH"], capture_output=True, text=True)
    return str(pid) in r.stdout


def exe_running(exe):
    """True when a process runs this exact executable (PowerShell, read-only)."""
    command = f"(Get-Process gdl_port -ErrorAction SilentlyContinue | Where-Object {{ $_.Path -eq '{exe}' }}).Count"
    r = subprocess.run(["powershell", "-NoProfile", "-Command", command], capture_output=True, text=True)
    return r.stdout.strip() not in ("", "0")

def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 22), b""):
            h.update(block)
    return h.hexdigest()


def check_profile(path):
    """The prebuilt PGO profile: must exist, be non-empty and be accepted by llvm-profdata. Returns its SHA-256."""
    path = pathlib.Path(path)
    if not path.is_file() or path.stat().st_size == 0:
        raise SystemExit(f"--pgo-profile {path} does not exist or is empty")
    tool = TOOLS / "llvm-profdata.exe"
    if not tool.is_file():
        raise SystemExit(f"cannot validate the profile: {tool} not found")
    r = subprocess.run([str(tool), "show", str(path)], capture_output=True, text=True, errors="replace")
    if r.returncode:
        raise SystemExit(f"--pgo-profile {path} is not a valid LLVM profile: {(r.stderr or r.stdout).strip()[-300:]}")
    return sha256_file(path)


def portable_path(path):
    path = pathlib.Path(path).resolve()
    try: return path.relative_to(ROOT.resolve()).as_posix()
    except ValueError: return "/".join(path.parts[-4:])


def run(cmd, log=None, **kw):
    print("> " + " ".join(str(c) for c in cmd), flush=True)
    if log:
        with open(log, "w", encoding="utf-8", errors="replace") as f:
            r = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, **kw)
    else:
        r = subprocess.run(cmd, **kw)
    if r.returncode:
        raise SystemExit(f"failed (exit {r.returncode}): {' '.join(str(c) for c in cmd)}" + (f"; see {log}" if log else ""))


def remove_export(src):
    """Delete an export; the SDL3 / N64Recomp / vendor SDK junctions are removed as links, never followed."""
    for d in ("SDL3", "N64Recomp", "streamline", "fidelityfx", "xess", "librashader"):
        link = src / "third_party" / d
        if link.is_junction() or link.is_symlink():
            os.rmdir(link)
    shutil.rmtree(src)


def export_head(src, revision="HEAD"):
    if src.exists():
        remove_export(src)
    src.mkdir(parents=True)
    archive = subprocess.run(["git", "archive", revision], cwd=ROOT, capture_output=True, check=True).stdout
    with tempfile.TemporaryDirectory() as tmp:
        tar = pathlib.Path(tmp) / "head.tar"
        tar.write_bytes(archive)
        shutil.unpack_archive(str(tar), str(src), "tar")
    for d in VENDOR_EXACT:
        if (ROOT / "third_party" / d).is_dir():
            shutil.copytree(ROOT / "third_party" / d, src / "third_party" / d, dirs_exist_ok=True)
    for f in (ROOT / "third_party").glob("*.json"):
        shutil.copy2(f, src / "third_party" / f.name)
    for d in ("SDL3", "N64Recomp", "streamline", "fidelityfx", "xess", "librashader"):
        link = src / "third_party" / d
        if not link.exists():
            run(["cmd", "/c", "mklink", "/J", str(link).replace("/", "\\"), str(ROOT / "third_party" / d).replace("/", "\\")],
                stdout=subprocess.DEVNULL)


def build_pgo(src, out, generated, jobs, name, profile=None):
    """Profile-guided build (perf_pacing, 2026-11-18): instrumented build of the export, training on the 160 s
    replay (gated) and on the same replay with the play renderer (GPU, scene source, offscreen presenter), merge,
    then the optimized build into `out` and a gate replay of it. The instrumented tree and raw profiles are deleted
    afterwards; the merged profile is kept as out/gdl.profdata so that --profile can reuse it."""
    sys.path.insert(0, str(ROOT / "tools" / "pgo"))
    import build_pgo as pgo
    work = ROOT / "build" / f"{name}_pgo"
    recompiler = ROOT / "build/n64recomp"
    profdata = pathlib.Path(profile) if profile else work / "gdl.profdata"
    if not profile:
        if work.exists():
            shutil.rmtree(work)
        raw = work / "raw"
        raw.mkdir(parents=True)
        print("PGO 1/4: instrumented build", flush=True)
        exe = pgo.configure_and_build(work / "instrumented", generated, recompiler, "-fprofile-generate", "-fprofile-generate", jobs, TOOLS, source=src)
        print("PGO 2/4: training replays (default settings, gated; play renderer)", flush=True)
        problems, seconds, _ = pgo.replay(exe, work / "train", {"LLVM_PROFILE_FILE": (raw / "gdl-%p-%m.profraw").as_posix()})
        if problems:
            raise SystemExit("PGO training run failed the gate: " + "; ".join(problems))
        env = dict(pgo.PLAY_TRAINING_ENV, LLVM_PROFILE_FILE=(raw / "gdl-play-%p-%m.profraw").as_posix())
        problems, seconds2, _ = pgo.replay(exe, work / "train_play", env, gate=False)
        if problems:
            raise SystemExit("PGO play training run failed: " + "; ".join(problems))
        print(f"   training host seconds {seconds:.0f} + {seconds2:.0f}", flush=True)
        run([TOOLS / "llvm-profdata.exe", "merge", "-o", profdata, *sorted(raw.glob("*.profraw"))], log=work / "merge.log")
    use = f'-fprofile-use="{profdata.as_posix()}" -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin'
    print("PGO 3/4: optimized build", flush=True)
    pgo.configure_and_build(out, generated, recompiler, use, "", jobs, TOOLS, source=src)
    if not profile:
        shutil.copy2(profdata, out / "gdl.profdata")
    print("PGO 4/4: gate replay on the optimized binary", flush=True)
    problems, seconds, _ = pgo.replay(out / "gdl_port.exe", work / "gate")
    if problems:
        raise SystemExit("PGO play build FAILED the gate: " + "; ".join(problems))
    shutil.rmtree(work, ignore_errors=True)


def eos_game_client_config():
    """Public EOS Game Client config to embed; without it other players cannot go online."""
    explicit = os.environ.get("GDL_EOS_CONFIG_FILE")
    candidates = [pathlib.Path(explicit)] if explicit else []
    if os.environ.get("LOCALAPPDATA"):
        candidates.append(pathlib.Path(os.environ["LOCALAPPDATA"]) / "GauntletDL" / "eos.ini")
    for path in candidates:
        if path.is_file():
            return path.as_posix()
    print("WARNING: no EOS Game Client config found; this build cannot use Internet multiplayer "
          "unless each player supplies %LOCALAPPDATA%\\GauntletDL\\eos.ini", flush=True)
    return ""


def build(src, out, generated, jobs, name):
    t = TOOLS.as_posix()
    env = dict(os.environ, PATH=str(TOOLS) + os.pathsep + os.environ.get("PATH", ""))
    run([str(TOOLS / "cmake.exe"), "-S", str(src), "-B", str(out), "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         f"-DCMAKE_C_COMPILER={t}/clang.exe", f"-DCMAKE_CXX_COMPILER={t}/clang++.exe", f"-DCMAKE_MAKE_PROGRAM={t}/ninja.exe",
         "-DGDL_ENABLE_THINLTO=ON", "-DGDL_ENABLE_RASTER_THINLTO=ON", f"-DPython3_EXECUTABLE={PYTHON}",
         "-DGDL_ENABLE_SDL=ON", "-DGDL_BUILD_GAME=ON", "-DGDL_BUILD_TESTS=OFF",
         f"-DGDL_EOS_SDK={(ROOT / 'third_party/eos/SDK').as_posix()}", f"-DGDL_EOS_CONFIG_FILE={eos_game_client_config()}",
         f"-DGDL_GENERATED_DIR={generated.as_posix()}", f"-DGDL_RECOMPILER_BUILD_DIR={(ROOT / 'build/n64recomp').as_posix()}"],
        log=ROOT / "build" / f"{name}_configure.log", env=env, cwd=ROOT)
    run([str(TOOLS / "cmake.exe"), "--build", str(out), "--parallel", str(jobs)], log=ROOT / "build" / f"{name}_build.log", env=env, cwd=ROOT)


def stage(out, source=None):
    third = (pathlib.Path(source) if source else ROOT) / "third_party"
    # This is generated staging, never a player's package. Drop obsolete vendor files.
    runtime_dir = out / "runtime_dlls"
    if runtime_dir.exists():
        if not runtime_dir.resolve().is_relative_to((ROOT / "build").resolve()):
            raise SystemExit("vendor staging directory escapes the build workspace")
        shutil.rmtree(runtime_dir)
    # Required committed production bundle, including both frame-generation providers.
    run([sys.executable, "-I", str(ROOT / "tools/upscale/stage_dlls.py"), str(third), str(runtime_dir)])
    # CRT runtime beside the executable (post_chain.cpp loads it from the exe folder).
    for rel in ("librashader/bin/librashader.dll", "librashader/dxc/dxcompiler.dll", "librashader/dxc/dxil.dll"):
        source = third / rel
        if source.is_file():
            shutil.copy2(source, out / source.name)
        else:
            print(f"missing, not staged: third_party/{rel}")
    # Shader package: presets/ and shaders/ beside the executable (docs/post_chain.md, release layout).
    # The shader packer reads this checkout's separate slang-shaders tree.
    # That tree is ignored by Git and never present in a git archive.
    if (ROOT / "third_party" / "slang-shaders").is_dir():
        with tempfile.TemporaryDirectory(dir=ROOT / "build") as tmp:
            package = pathlib.Path(tmp) / "shaders_package"
            run([sys.executable, "-I", str(ROOT / "tools/post/make_shader_package.py"), "--out", str(package)])
            for d in ("presets", "shaders"):
                if (out / d).exists():
                    shutil.rmtree(out / d)
                shutil.copytree(package / d, out / d)
    else:
        print("third_party/slang-shaders missing: CRT presets not staged")
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--name", default="play", help="folder under build/ (default play)")
    ap.add_argument("--generated", default=os.environ.get("GDL_GENERATED_DIR", str(ROOT / "recomp/generated_agent_cpu6")))
    ap.add_argument("--jobs", type=int, default=int(os.environ.get("JOBS", "12")))
    ap.add_argument("--no-build", action="store_true", help="only stage into an existing build/NAME")
    ap.add_argument("--keep-export", action="store_true", help="keep build/NAME_src")
    ap.add_argument("--no-pgo", action="store_true", help="plain build instead of the profile-guided one")
    ap.add_argument("--pgo-profile", "--profile", dest="profile",
                    help="build with this prebuilt merged .profdata (skips the instrumented build and training; recorded by SHA-256)")
    ap.add_argument("--pgo-train", action="store_true",
                    help="retrain the profile (instrumented build + training replays) instead of using tools/pgo/gdl.profdata")
    ap.add_argument("--allow-dirty", action="store_true", help="diagnostic builds may omit tracked working-tree changes")
    ap.add_argument("--committed-snapshot", action="store_true", help="build only the pinned committed snapshot while other work remains uncommitted")
    a = ap.parse_args()
    if a.profile and a.no_pgo:
        raise SystemExit("--pgo-profile cannot be combined with --no-pgo")
    if a.pgo_train and (a.profile or a.no_pgo):
        raise SystemExit("--pgo-train cannot be combined with --pgo-profile or --no-pgo")
    if not (a.no_pgo or a.pgo_train or a.profile):
        if DEFAULT_PROFILE.is_file():
            a.profile = str(DEFAULT_PROFILE)
        else:
            print(f"WARNING: {portable_path(DEFAULT_PROFILE)} is missing; building WITHOUT profile-guided optimization "
                  "(expect 8-15% lower simulation speed). Restore it from git, or regenerate it with --pgo-train.", flush=True)
            a.no_pgo = True
    profile_sha = check_profile(a.profile) if a.profile else None
    if a.name.strip("/\\") in ("native", "native_fast", "reference", "n64recomp") or "/" in a.name or "\\" in a.name:
        raise SystemExit(f"refusing build name {a.name!r}")
    out = ROOT / "build" / a.name
    src = ROOT / "build" / f"{a.name}_src"
    lock = ROOT / "build" / f"{a.name}.lock"
    if lock.exists():
        owner = lock.read_text().strip()
        if owner.isdigit() and pid_alive(int(owner)):
            raise SystemExit(f"a build of build/{a.name} is already running (PID {owner}); not starting another")
        lock.unlink()
    exe = out / "gdl_port.exe"
    if exe.exists() and exe_running(str(exe)):
        raise SystemExit(f"{exe} is running; close the game first")
    lock.write_text(str(os.getpid()))
    try:
        head = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
        dirty = subprocess.run(["git", "-c", "core.fsmonitor=false", "status", "--porcelain", "--untracked-files=no", "--", ".", ":(exclude)ready", ":(exclude)gdl_settings.ini"], cwd=ROOT,
                               capture_output=True, text=True, check=True).stdout.strip()
        if dirty and not a.allow_dirty and not a.committed_snapshot:
            raise SystemExit("refusing a release build from tracked uncommitted changes (use --allow-dirty only for diagnostics)")
        if not a.no_build:
            export_head(src, head)
            if a.no_pgo:
                build(src, out, pathlib.Path(a.generated), a.jobs, a.name)
            else:
                build_pgo(src, out, pathlib.Path(a.generated), a.jobs, a.name, a.profile)
        if not exe.is_file():
            raise SystemExit(f"no executable at {exe}")
        stage(out, src if not a.no_build else None)
        if dirty and a.committed_snapshot:
            print("Building the pinned clean Git snapshot; concurrent uncommitted work is excluded.")
        generated_name = portable_path(a.generated)
        profile_name = portable_path(a.profile) if a.profile else "trained on this build"
        (out / "SOURCE_COMMIT").write_text(
            f"source_commit={head}\n"
            f"source_kind=git archive of HEAD{' (staging only)' if a.no_build else ''}\n"
            f"generated_tree={generated_name}\n"
            f"working_tree={'dirty (diagnostic build; tracked changes omitted)' if dirty and not a.committed_snapshot else 'clean'}\n"
            f"profile_guided={'no' if a.no_pgo or a.no_build else ('profile ' + profile_name)}\n"
            + (f"profile_sha256={profile_sha}\n" if profile_sha and not a.no_build else ""),
            encoding="utf-8")
        if not a.keep_export and src.exists():
            remove_export(src)
        print(f"play build ready: {exe} (HEAD {head[:12]})")
    finally:
        lock.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
