"""Build the checked PC-range registry from the actual recompiler symbols."""
import argparse
import pathlib
import re
import tomllib

p=argparse.ArgumentParser()
p.add_argument('--symbols',type=pathlib.Path,required=True)
p.add_argument('--header',type=pathlib.Path,required=True)
p.add_argument('--output',type=pathlib.Path,required=True)
a=p.parse_args()
data=tomllib.loads(a.symbols.read_text(encoding='utf-8-sig'))
declared=set(re.findall(r'void\s+([A-Za-z_][A-Za-z0-9_]*)\s*\(',a.header.read_text()))
functions=[]
for section in data['section']:
    for f in section.get('functions',[]):
        if f['name'] not in declared:
            raise SystemExit(f"Function missing from generated header: {f['name']}")
        if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]*',f['name']):
            raise SystemExit('Invalid C symbol')
        if f['size']<=0 or f['size']%4 or f['vram']%4:
            raise SystemExit(f"Invalid chunk geometry: {f}")
        functions.append(f)
functions.sort(key=lambda x:x['vram'])
for before,after in zip(functions,functions[1:]):
    if before['vram']+before['size']>after['vram']:
        raise SystemExit(f"Overlapping chunks {before['name']} and {after['name']}")
lines=['/* Generated from recompiler symbol ranges. Do not edit. */',
       '#include "gdl_runtime.h"','#include "funcs.h"',
       'const gdl_function_entry gdl_functions[] = {']
for f in functions:
    lines.append(f'    {{ 0x{f["vram"]:08x}u, 0x{f["size"]:x}u, {f["name"]}, "{f["name"]}" }},')
lines.extend(['};','const size_t gdl_function_count = sizeof(gdl_functions)/sizeof(gdl_functions[0]);',''])
a.output.parent.mkdir(parents=True,exist_ok=True)
a.output.write_text('\n'.join(lines),encoding='utf-8')
print(f'PC registry: {len(functions)} chunks')
