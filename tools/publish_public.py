"""Make the public source commit: only what GitHub should hold.

The local `main` branch is the full development tree (READY package, tests, notes). GitHub's `main` holds only:
the source code, the README and the pictures it shows, and the release manifest. This script filters HEAD's tree
through is_source() below and commits the result on the local
branch `public` (parent: the previous public commit, so pushes stay fast-forward). Push it with
    git push origin public:main
Nothing in the working tree or the local `main` branch is changed.

Usage: python -I tools/publish_public.py [--message TEXT] [--dry-run]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BRANCH = 'refs/heads/public'
MAX_BYTES = 95 * 1024 * 1024  # GitHub refuses files over 100 MB

# GitHub holds SOURCE CODE only (user, 2026-12-01), plus the README with the pictures it shows and the release manifest
# (recomplauncher.json). Art, models, fonts, shader presets, binaries and notes stay local. Licence texts of vendored
# third-party source stay with that source (its licences require it).
FILES = ['.gitignore', '.gitattributes', 'README.md', 'recomplauncher.json', 'CMakeLists.txt', 'THIRD_PARTY_NOTICES.md']
SOURCE_DIRS = ['src/', 'runtime/', 'tools/', 'third_party/', 'patches/', 'recomp/config/']
# what counts as source inside SOURCE_DIRS: code, build scripts and build configuration
SOURCE_EXT = {'.c', '.h', '.cpp', '.cc', '.hpp', '.inl', '.inc', '.s', '.asm', '.hlsl', '.glsl', '.py', '.ps1', '.sh', '.bat',
              '.cmake', '.am', '.ac', '.m4', '.in', '.mk', '.toml', '.json', '.patch', '.rc', '.manifest', '.def', '.lua'}
LICENCE = re.compile(r'(^|/)(LICEN[CS]E[^/]*|COPYING[^/]*|PATENTS|NOTICE[^/]*|BSD-3-Clause)$', re.I)
DENY = [
    re.compile(r'^tools/boot/'),                 # start-up measurement scripts
    re.compile(r'^tools/replay_[^/]*\.py$'),     # test fixture replays (tests/ is not published)
]


def is_source(path):
    if path in FILES or LICENCE.search(path):
        return path in FILES or any(path.startswith(d) for d in SOURCE_DIRS)
    if not any(path.startswith(d) for d in SOURCE_DIRS) or any(d.search(path) for d in DENY):
        return False
    name = path.rsplit('/', 1)[-1]
    if name in ('CMakeLists.txt', 'package_version') or name.endswith('.Dockerfile'):   # build scripts / inputs read by them
        return True
    return os.path.splitext(name)[1].lower() in SOURCE_EXT


def git(*args, env=None, data=None):
    return subprocess.run(['git', *args], cwd=ROOT, env=env, input=data, check=True,
                          stdout=subprocess.PIPE).stdout.decode('utf-8', 'replace')


def readme_pictures(paths):
    text = git('show', 'HEAD:README.md')
    found = set(re.findall(r'(docs/[A-Za-z0-9_./-]+\.(?:webp|png|jpg|jpeg|gif|svg))', text))
    return {p for p in found if p in paths}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--message', default=None)
    parser.add_argument('--dry-run', action='store_true')
    args = parser.parse_args()

    listing = git('ls-tree', '-r', '-l', '-z', 'HEAD').split('\0')
    entries = {}
    for line in listing:
        if not line:
            continue
        meta, path = line.split('\t', 1)
        mode, kind, sha, size = meta.split()
        entries[path] = (mode, kind, sha, size)
    keep = readme_pictures(entries)
    for path in entries:
        if is_source(path):
            keep.add(path)
    big = [p for p in keep if entries[p][3] != '-' and int(entries[p][3]) > MAX_BYTES]
    if big:
        raise SystemExit('Files too large for GitHub: ' + ', '.join(big))
    dropped = sorted(set(entries) - keep)
    print(f'public tree: {len(keep)} files kept, {len(dropped)} left out')
    tops = {}
    for p in dropped:
        tops[p.split('/')[0]] = tops.get(p.split('/')[0], 0) + 1
    print('left out: ' + ', '.join(f'{k} ({v})' for k, v in sorted(tops.items())))
    if args.dry_run:
        return

    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(tmp) / 'index'))
        info = ''.join(f'{entries[p][0]} {entries[p][2]}\t{p}\n' for p in sorted(keep))
        git('update-index', '--index-info', env=env, data=info.encode('utf-8'))
        tree = git('write-tree', env=env).strip()
    parent = subprocess.run(['git', 'rev-parse', '--verify', '-q', BRANCH], cwd=ROOT, stdout=subprocess.PIPE, text=True).stdout.strip()
    if parent and git('rev-parse', parent + '^{tree}').strip() == tree:
        print(f'public is already up to date ({parent[:12]})')
        return
    source = git('rev-parse', 'HEAD').strip()
    message = args.message or git('log', '-1', '--format=%B', 'HEAD').strip()
    message += f'\n\nPublic source tree of {source[:12]} (tools/publish_public.py).'
    cmd = ['commit-tree', tree, '-m', message] + (['-p', parent] if parent else [])
    commit = git(*cmd).strip()
    git('update-ref', BRANCH, commit, *( [parent] if parent else [] ))
    print(f'public -> {commit[:12]} (tree {tree[:12]}); push with: git push origin public:main')


if __name__ == '__main__':
    sys.exit(main())
