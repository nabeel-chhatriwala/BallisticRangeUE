# W14 KIT QA: dump the layout pieces of a spec (JSON on stdout).   python3 -P dump_pieces.py '{"type": "B"}'
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kit_layout as KL
b, ps = KL.layout(json.loads(sys.argv[1]))
print(json.dumps([{k: (list(v) if isinstance(v, tuple) else v) for k, v in p.items()} for p in ps]))
