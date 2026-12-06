# vmstat.py [seconds] [interval]: READ-ONLY address-space report for the 32-bit TERA process:
# committed / reserved / free bytes in its 4 GB space, the largest free block, and (with a
# duration) how it changes over time (and when the game's garbage collection runs).
import ctypes, ctypes.wintypes as wt, sys, time, os, struct
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from memtool import pid, rd, u32
k = ctypes.WinDLL('kernel32', use_last_error=True)
k.OpenProcess.restype = wt.HANDLE
k.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
k.VirtualQueryEx.restype = ctypes.c_size_t
class MBI(ctypes.Structure):
    _fields_ = [('BaseAddress', ctypes.c_ulonglong), ('AllocationBase', ctypes.c_ulonglong), ('AllocationProtect', wt.DWORD),
                ('PartitionId', wt.WORD), ('RegionSize', ctypes.c_ulonglong), ('State', wt.DWORD), ('Protect', wt.DWORD), ('Type', wt.DWORD)]
h = k.OpenProcess(0x0400 | 0x0010, False, pid.value)
def snapshot():
    a = 0; commit = reserve = free = 0; largest = 0; m = MBI()
    while a < 0x100000000:
        if not k.VirtualQueryEx(h, ctypes.c_void_p(a), ctypes.byref(m), ctypes.sizeof(m)): break
        sz = m.RegionSize
        if m.State == 0x1000: commit += sz
        elif m.State == 0x2000: reserve += sz
        elif m.State == 0x10000:
            if m.BaseAddress < 0x100000000:
                s = min(sz, 0x100000000 - m.BaseAddress); free += s; largest = max(largest, s)
        a = m.BaseAddress + sz
    return commit, reserve, free, largest
def gc_timer():
    w = u32(0x2133798)
    return struct.unpack('<f', rd(w + 0x184, 4))[0] if w else -1
MB = 1024 * 1024
dur = float(sys.argv[1]) if len(sys.argv) > 1 else 0; step = float(sys.argv[2]) if len(sys.argv) > 2 else 10
t0 = time.time(); last_gc = None
while True:
    c, r, f, l = snapshot(); g = gc_timer()
    gc = ' <- GC ran' if last_gc is not None and g < last_gc - 1 else ''
    print(f'{time.time() - t0:6.0f}s  committed {c / MB:6.0f} MB  reserved {r / MB:6.0f} MB  used {(c + r) / MB:6.0f} MB  free {f / MB:6.0f} MB  largest free block {l / MB:5.0f} MB  gc-timer {g:5.0f}s{gc}', flush=True)
    last_gc = g
    if time.time() - t0 >= dur: break
    time.sleep(step)
