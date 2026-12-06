# winkey.py <scan_hex> open|close : bring TERA to front, open/close a UI window with a key, verify via
# the screen centre against a reference saved in winkey_ref.json (made on "open" while it is closed),
# then give the focus back.
import sys, os, json, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uitoggle import tera_window, bring, region_sample, diff, tap, u
scan, action = int(sys.argv[1], 16), sys.argv[2]
ref_path = os.path.join(os.environ.get('TEMP', '.'), 'winkey_ref.json')
w = tera_window(); other = u.GetForegroundWindow(); bring(w); time.sleep(0.8)
centre = lambda: region_sample(w, 0.30, 0.25, 0.40, 0.45)
if action == 'open':
    ref = centre(); json.dump(ref, open(ref_path, 'w'))
    tap(scan); time.sleep(0.8)
    ok = diff(ref, centre()) > 12.0
else:
    ref = json.load(open(ref_path))
    tap(scan); time.sleep(0.8)
    ok = diff(ref, centre()) <= 12.0
print(f'window {action}: {"ok" if ok else "NOT confirmed"}')
bring(other)
