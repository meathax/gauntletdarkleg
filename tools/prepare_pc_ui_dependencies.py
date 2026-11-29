#!/usr/bin/env python3
"""Verify the pinned PC menu dependencies, or explicitly fetch missing originals.

Normal CMake builds use --verify and never access the network. --fetch is a
separate setup operation: it downloads only missing, unmodified upstream files
from the manifest and refuses to replace existing files with different hashes.
Local adaptations are supplied with the project and are always verified.
"""
import argparse
import concurrent.futures
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import sys
import urllib.parse
import urllib.request


def file_path(root, relative):
    part = PurePosixPath(relative)
    if part.is_absolute() or '..' in part.parts or '\\' in relative or ':' in relative:
        raise ValueError(f'Invalid dependency path: {relative}')
    path = root.joinpath(*part.parts)
    if not path.resolve().is_relative_to(root.resolve()):
        raise ValueError(f'Dependency path leaves project: {relative}')
    return path


def verify(path, record):
    if not path.is_file():
        raise FileNotFoundError(f'Missing dependency: {record["target_path"]}')
    data = path.read_bytes()
    if len(data) != record['bytes'] or hashlib.sha256(data).hexdigest() != record['sha256']:
        raise ValueError(f'Dependency differs from reviewed source: {record["target_path"]}')


def prepare_one(root, record, fetch):
    path = file_path(root, record['target_path'])
    if path.exists():
        verify(path, record)
        return
    if not fetch:
        raise FileNotFoundError(f'Missing {record["target_path"]}; run tools/prepare_pc_ui_dependencies.py --fetch for missing upstream files')
    if not re.fullmatch(r'[0-9a-f]{40}', record['revision']):
        raise ValueError('Dependency source must use an immutable commit')
    expected = f'https://raw.githubusercontent.com/{record["repo"]}/{record["revision"]}/{record["source_path"]}'
    url = record['source_url']
    if url != expected or urllib.parse.urlparse(url).netloc != 'raw.githubusercontent.com':
        raise ValueError(f'Unexpected dependency source: {record["target_path"]}')
    request = urllib.request.Request(url, headers={'User-Agent': 'GDL-PC-menu-dependencies/1'})
    with urllib.request.urlopen(request, timeout=45) as response:
        data = response.read(record['bytes'] + 1)
    if len(data) != record['bytes'] or hashlib.sha256(data).hexdigest() != record['sha256']:
        raise ValueError(f'Download integrity mismatch: {record["target_path"]}')
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('xb') as output:
        output.write(data)
    verify(path, record)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--verify', action='store_true', help='Verify only (the default)')
    mode.add_argument('--fetch', action='store_true', help='Fetch missing upstream files, then verify all sources')
    args = parser.parse_args()
    root = args.root.resolve()
    manifest = json.loads((root / 'third_party/dependency_downloads.json').read_text(encoding='utf-8'))
    originals = manifest['unmodified_files']
    adapted = manifest['adapted_files']
    paths = [r['target_path'] for r in originals + adapted]
    if len(set(paths)) != len(paths):
        raise ValueError('Duplicate dependency destination')
    with concurrent.futures.ThreadPoolExecutor(max_workers=6 if args.fetch else 1) as pool:
        list(pool.map(lambda record: prepare_one(root, record, args.fetch), originals))
    for record in adapted:
        verify(file_path(root, record['target_path']), record)
    print(f'PC menu dependencies verified: {len(originals)} upstream files, {len(adapted)} local adaptations')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError) as error:
        print(f'PC menu dependencies: {error}', file=sys.stderr)
        sys.exit(1)
