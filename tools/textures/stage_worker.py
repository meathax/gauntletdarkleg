"""Stage the pinned, offline texture processor; reject stale or incomplete bundles."""
import hashlib,json,shutil,sys
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
source=Path(sys.argv[2]).resolve() if len(sys.argv)>2 else ROOT
pin=json.loads((source/'third_party/texture_upscale.json').read_text(encoding='utf-8'))
bundle=ROOT/pin['bundle']
for name,expected in pin['source_hashes'].items():
    if hashlib.sha256((source/name).read_bytes()).hexdigest()!=expected: raise SystemExit('Texture processor source changed; rebuild the frozen bundle: '+name)
for name,expected in pin['files'].items():
    file=bundle/name
    if not file.is_file() or hashlib.sha256(file.read_bytes()).hexdigest()!=expected: raise SystemExit('Texture processor bundle missing or changed: '+str(file))
target=Path(sys.argv[1]);target.mkdir(parents=True,exist_ok=True)
for name in pin['files']:
    to=target/name;to.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(bundle/name,to)
print('Staged verified texture processor:',len(pin['files']),'files')
