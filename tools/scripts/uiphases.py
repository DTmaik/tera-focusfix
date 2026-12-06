# uiphases.py <phases> <phase_s> <out.txt>: TERA in front, alternate UI on/off (verified against a
# reference taken at the start, so the UI must be visible when this starts). Writes
# "unix_ms_start unix_ms_end on|off" per phase and always ends with the UI on.
import sys, time, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uitoggle import tera_window, bring, UiControl, u
n, sec, out = int(sys.argv[1]), float(sys.argv[2]), sys.argv[3]
w = tera_window(); other = u.GetForegroundWindow(); bring(w); time.sleep(1.0)
ui = UiControl(w); lines = []
for i in range(n):
    want_on = (i % 2 == 0)
    ok = ui.show() if want_on else ui.hide()
    if not ok: print('UI state change not confirmed - stopping'); break
    time.sleep(0.5)
    t0 = time.time(); time.sleep(sec); t1 = time.time()
    lines.append(f'{int(t0 * 1000)} {int(t1 * 1000)} {"on" if want_on else "off"}')
    print(lines[-1], flush=True)
if not ui.show(): print('WARNING: UI could not be switched back on - press LCtrl+Z')
bring(other)
open(out, 'w').write('\n'.join(lines) + '\n')
