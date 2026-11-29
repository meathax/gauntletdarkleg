"""Copy the production TOML with absolute input paths and an isolated output.

Only the three known path assignments are replaced; every other setting remains
verbatim. No production config, symbol file, ROM input, or generated file changes.
"""
from pathlib import Path
import argparse
import json
import re
import tomllib


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--config', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--generated-dir', required=True, type=Path)
    args = parser.parse_args()
    source = args.config.resolve()
    destination = args.output.resolve()
    if source == destination:
        raise ValueError('isolated config must not replace the production config')
    text = source.read_text(encoding='utf-8-sig')
    data = tomllib.loads(text)['input']
    for name in ('symbols_file_path', 'rom_file_path', 'output_func_path'):
        if not isinstance(data.get(name), str):
            raise ValueError(f'production input.{name} must be a string')
        path = args.generated_dir.resolve() if name == 'output_func_path' else (source.parent/data[name]).resolve()
        if name != 'output_func_path' and not path.is_file():
            raise FileNotFoundError(path)
        pattern = re.compile(r'(?m)^(\s*' + re.escape(name) + r'\s*=\s*)("(?:\\.|[^"\\])*"|\x27[^\x27]*\x27)(\s*(?:#.*)?)$')
        replacement = json.dumps(path.as_posix(), ensure_ascii=False)
        text, count = pattern.subn(lambda m: m[1]+replacement+m[3], text)
        if count != 1:
            raise ValueError(f'expected exactly one simple {name} assignment; found {count}')
    tomllib.loads(text)
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text(text, encoding='utf-8')
    print(f'Isolated translator configuration: {destination}')


if __name__ == '__main__':
    main()
