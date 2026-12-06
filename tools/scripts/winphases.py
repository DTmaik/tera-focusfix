# winphases.py <scan_hex> <phases> <phase_s> <out.txt>: TERA in front, open/close a UI window with a
# key (e.g. 25 = K) and verify it via the centre of the screen. Phases alternate closed/open,
# measuring FPS (RTSS); writes "unix_ms_start unix_ms_end closed|open fps". Ends with it closed.
import ctypes, ctypes.wintypes as wt, struct, sys, time, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uitoggle import tera_window, bring, region_sample, diff, tap, u, k
scan, n, sec, out = int(sys.argv[1], 16), int(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
k.OpenFileMappingW.restype = wt.HANDLE
k.MapViewOfFile.restype = ctypes.c_void_p
k.MapViewOfFile.argtypes = [wt.HANDLE, wt.DWORD, wt.DWORD, wt.DWORD, ctypes.c_size_t]
w = tera_window(); pid = wt.DWORD(); u.GetWindowThreadProcessId(w, ctypes.byref(pid))
h = k.OpenFileMappingW(4, False, 'RTSSSharedMemoryV2'); p = k.MapViewOfFile(h, 4, 0, 0, 0)
sig, ver, entsz, arroff, arrsz = struct.unpack('<5I', ctypes.string_at(p, 20))
idx = next(i for i in range(arrsz) if struct.unpack('<I', ctypes.string_at(p + arroff + i * entsz, 4))[0] == pid.value)
def fps_for(s):
    v = []; last = None; end = time.time() + s
    while time.time() < end:
        f, t0, t1, fr, ft = struct.unpack_from('<5I', ctypes.string_at(p + arroff + idx * entsz, 300), 264)
        if (t0, t1) != last and t1 > t0: v.append(fr * 1000.0 / (t1 - t0)); last = (t0, t1)
        time.sleep(0.005)
    v = v[1:] or v; return sum(v) / max(1, len(v))
centre = lambda: region_sample(w, 0.30, 0.25, 0.40, 0.45)
other = u.GetForegroundWindow(); bring(w); time.sleep(1.0)
closed_ref = centre(); is_open = False; lines = []
def set_open(want):
    global is_open
    if want == is_open: return True
    tap(scan); time.sleep(0.8)
    changed = diff(closed_ref, centre()) > 12.0
    if changed != want: return False
    is_open = want; return True
for i in range(n):
    want = (i % 2 == 1)
    if not set_open(want): print('window state not confirmed - stopping'); break
    time.sleep(0.5)
    t0 = time.time(); f = fps_for(sec); t1 = time.time()
    lines.append(f'{int(t0 * 1000)} {int(t1 * 1000)} {"open" if want else "closed"} {f:.1f}')
    print(lines[-1], flush=True)
if is_open: set_open(False)
bring(other)
open(out, 'w').write('\n'.join(lines) + '\n')
