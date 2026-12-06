# uibench.py <rounds> [phase_s]: TERA in front, measure FPS (RTSS) with UI on / off.
# The UI is toggled with LCtrl+Z (QWERTZ; see uitoggle.py) and every toggle is verified on screen;
# if a toggle can't be confirmed the run stops. Ends with the UI back on.
import ctypes, ctypes.wintypes as wt, struct, sys, time, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uitoggle import tera_window, bring, UiControl, u, k

k.OpenFileMappingW.restype = wt.HANDLE
k.MapViewOfFile.restype = ctypes.c_void_p
k.MapViewOfFile.argtypes = [wt.HANDLE, wt.DWORD, wt.DWORD, wt.DWORD, ctypes.c_size_t]
rounds = int(sys.argv[1]); phase = float(sys.argv[2]) if len(sys.argv) > 2 else 5

tera = tera_window()
pid = wt.DWORD(); u.GetWindowThreadProcessId(tera, ctypes.byref(pid)); pid = pid.value
h = k.OpenFileMappingW(4, False, 'RTSSSharedMemoryV2'); p = k.MapViewOfFile(h, 4, 0, 0, 0)
sig, ver, entsz, arroff, arrsz = struct.unpack('<5I', ctypes.string_at(p, 20))
idx = next(i for i in range(arrsz) if struct.unpack('<I', ctypes.string_at(p + arroff + i * entsz, 4))[0] == pid)
def ent(): return struct.unpack_from('<5I', ctypes.string_at(p + arroff + idx * entsz, 300), 264)
def measure(sec):
    fps = []; last = None; end = time.time() + sec
    while time.time() < end:
        f, t0, t1, fr, ft = ent()
        if (t0, t1) != last and t1 > t0: fps.append(fr * 1000.0 / (t1 - t0)); last = (t0, t1)
        time.sleep(0.005)
    fps = fps[1:] or fps
    return sum(fps) / max(1, len(fps))

other = u.GetForegroundWindow(); bring(tera); time.sleep(1.0)
ctl = UiControl(tera)   # UI must be visible now
res = {True: [], False: []}; aborted = False
for r in range(rounds):
    for want in ((True, False) if r % 2 == 0 else (False, True)):
        if not (ctl.show() if want else ctl.hide()): print('UI state change not confirmed - stopping'); aborted = True; break
        time.sleep(0.8)
        v = measure(phase); res[want].append(v)
        print(f'round {r} UI {"ON " if want else "OFF"} {v:6.1f} fps', flush=True)
    if aborted: break
if not ctl.show(): print('WARNING: could not switch the UI back on - press LCtrl+Z')
bring(other)
if res[True] and res[False]:
    a = sum(res[True]) / len(res[True]); b = sum(res[False]) / len(res[False])
    print(f'== UI ON avg {a:.1f} fps   UI OFF avg {b:.1f} fps   -> without UI {b / a:.2f}x ({(b / a - 1) * 100:+.0f}%)')
