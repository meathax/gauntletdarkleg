"""Refresh the sole testing package from committed source; preserve READY on failure."""
import argparse
import datetime
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from make_play_build import exe_running
from verify_package import verify


def run(*args):
    subprocess.run(list(map(str, args)), cwd=ROOT, check=True)


def head():
    return subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()


def source_dirty():
    tracked = subprocess.check_output(
        ['git', '-c', 'core.fsmonitor=false', 'status', '--porcelain', '--untracked-files=no',
         '--', '.', ':(exclude)ready', ':(exclude)gdl_settings.ini'], cwd=ROOT, text=True).strip()
    untracked = subprocess.check_output(
        ['git', 'ls-files', '--others', '--exclude-standard', '--',
         'src', 'runtime', 'tools', 'tests', 'CMakeLists.txt'], cwd=ROOT, text=True).strip()
    return '\n'.join(part for part in (tracked, untracked) if part)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='verify READY against HEAD without rebuilding')
    parser.add_argument('--committed-snapshot', action='store_true', help='explicitly exclude concurrent uncommitted work; build the pinned Git revision')
    args = parser.parse_args()
    revision = head()
    ready = ROOT / 'ready'
    if args.check:
        recorded = json.loads((ready / 'package_manifest.json').read_text(encoding='utf-8'))['source']['source_commit']
        # Committing generated READY files necessarily follows their source commit.
        # Accept that packaging-only commit without pretending the binary was rebuilt.
        comparison = subprocess.run(['git', 'diff', '--quiet', recorded, revision, '--',
                                     '.', ':(exclude)ready'], cwd=ROOT)
        if comparison.returncode:
            raise SystemExit('READY does not match current committed source. Run Update-Ready.cmd.')
        errors = verify(ready, recorded, runtime=True, local_settings=True, legacy_without_materials=True)
        if errors:
            raise SystemExit('\n'.join(errors))
        print(f'PASS: READY hashes/startup; source {recorded[:12]} matches committed source (excluding READY outputs)')
        return
    dirty = source_dirty()
    if dirty and not args.committed_snapshot:
        raise SystemExit('Commit source changes (or ignore intentional scratch) before refreshing READY. '
                         'Nothing was replaced.\n' + '\n'.join(dirty.splitlines()[:30]))
    if any(exe_running(str(ready / name)) for name in ('GauntletDL.exe', 'gdl_port.exe')):
        raise SystemExit('Close the READY game before updating. Nothing was replaced.')
    build = ROOT / 'build' / 'play-current'
    stage = ROOT / 'build' / 'ready-next'
    if stage.exists():
        raise SystemExit('build/ready-next exists; inspect/recover the previous attempt first.')
    run(sys.executable, '-I', ROOT / 'tools/package/make_play_build.py', '--name', 'play-current', '--no-pgo', *(['--committed-snapshot'] if args.committed_snapshot else []))
    run(sys.executable, '-I', ROOT / 'tools/package/make_package.py', '--build', build,
        '--out', stage, '--vendor-dlls', '--verify')
    errors = verify(stage, revision, runtime=True)
    if errors:
        raise SystemExit('New candidate failed; READY was preserved.\n' + '\n'.join(errors))
    backup = ROOT / 'backups' / ('ready-' + datetime.datetime.now().strftime('%Y%m%d-%H%M%S-%f'))
    backup.parent.mkdir(exist_ok=True)
    settings = ready / 'gdl_settings.ini'
    if settings.is_file():
        shutil.copy2(settings, stage / settings.name)
    disk = ROOT / 'roms' / 'gauntdl.img'
    rom = ROOT / 'roms' / 'gauntdl.zip'
    if disk.is_file() and rom.is_file():
        # Build the local player's restore point before their first launch. The
        # hidden preparer reads their normal saves and exits before any save write.
        subprocess.run([stage / 'GauntletDL.exe', '--play', '--disk', disk, '--rom-zip', rom],
                       cwd=stage, env={**os.environ, 'GDL_PREPARE_CASTLE_CACHE': '1',
                                      'GDL_NO_MESSAGE_BOX': '1'}, check=True, timeout=150)
    if head() != revision or (source_dirty() and not args.committed_snapshot):
        raise SystemExit('Source changed during the build; READY was preserved.')
    if any(exe_running(str(ready / name)) for name in ('GauntletDL.exe', 'gdl_port.exe')):
        raise SystemExit('READY started during the build; close it before promotion.')
    # Preserve all user-added settings/data as well as the complete previous package.
    if ready.exists():
        ready.rename(backup)
    try:
        stage.rename(ready)
    except BaseException:
        if backup.exists():
            backup.rename(ready)
        raise
    for old in (backup / 'GauntletDL.exe', backup / 'gdl_port.exe', build / 'gdl_port.exe'):
        if old.exists():
            os.replace(old, old.with_suffix('.exe.retired'))
    print(f'READY updated to {revision}. Previous package preserved at {backup}.')


if __name__ == '__main__':
    main()
