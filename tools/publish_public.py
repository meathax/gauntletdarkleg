"""Make the public source commit: only what GitHub should hold.

The local `main` branch is the full development tree (READY package, tests, notes). GitHub's `main` holds only:
the README and the pictures it shows, the source and tools needed to build the game and its release packages,
and the licence notices. This script filters HEAD's tree through ALLOW below and commits the result on the local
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

# Files and folders kept (prefixes end with '/'). README pictures are added from README.md itself.
ALLOW = [
    '.gitignore', '.gitattributes', 'README.md', 'THIRD_PARTY_NOTICES.md', 'CMakeLists.txt', 'recomplauncher.json',
    'docs/progress.svg',
    'src/', 'runtime/', 'third_party/', 'patches/', 'recomp/config/', 'presets/', 'assets/', 'tools/',
]
# Inside the kept folders: development-only material that is not needed to build the game or a release.
DENY = [
    re.compile(r'^tools/boot/'),                 # start-up measurement scripts
    re.compile(r'^tools/replay_[^/]*\.py$'),     # test fixture replays (tests/ is not published)
]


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
        if any(path == a or (a.endswith('/') and path.startswith(a)) for a in ALLOW) and not any(d.search(path) for d in DENY):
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
