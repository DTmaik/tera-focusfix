# teracap.py <out.png> [front]: capture the TERA window (screen copy) to a PNG (scaled to 1280 wide)
import ctypes, ctypes.wintypes as wt, struct, sys, time, zlib
u = ctypes.WinDLL('user32'); g = ctypes.WinDLL('gdi32'); k = ctypes.WinDLL('kernel32')
u.FindWindowW.restype = wt.HWND; u.GetForegroundWindow.restype = wt.HWND; u.GetDC.restype = wt.HDC
g.CreateCompatibleDC.restype = wt.HDC; g.CreateCompatibleDC.argtypes = [wt.HDC]
g.CreateDIBSection.restype = wt.HBITMAP
g.CreateDIBSection.argtypes = [wt.HDC, ctypes.c_void_p, wt.UINT, ctypes.POINTER(ctypes.c_void_p), wt.HANDLE, wt.DWORD]
g.SelectObject.restype = wt.HGDIOBJ; g.SelectObject.argtypes = [wt.HDC, wt.HGDIOBJ]
g.SetStretchBltMode.argtypes = [wt.HDC, ctypes.c_int]
g.StretchBlt.argtypes = [wt.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.DWORD]
tera = u.FindWindowW('LaunchUnrealUWindowsClient', 'TERA')
def bring(w):
    fg = u.GetForegroundWindow(); me = k.GetCurrentThreadId(); ft = u.GetWindowThreadProcessId(fg, None)
    u.AttachThreadInput(me, ft, True); u.SetForegroundWindow(w); u.BringWindowToTop(w); u.AttachThreadInput(me, ft, False)
other = u.GetForegroundWindow()
if len(sys.argv) > 2: bring(tera); time.sleep(0.8)
r = wt.RECT(); u.GetWindowRect(tera, ctypes.byref(r))
W, H = r.right - r.left, r.bottom - r.top
scale = max(1, W // 1280); w, h = W // scale, H // scale
scr = u.GetDC(None); mem = g.CreateCompatibleDC(scr)
class BIH(ctypes.Structure):
    _fields_ = [('biSize', wt.DWORD), ('biWidth', ctypes.c_long), ('biHeight', ctypes.c_long), ('biPlanes', wt.WORD), ('biBitCount', wt.WORD),
                ('biCompression', wt.DWORD), ('biSizeImage', wt.DWORD), ('a', ctypes.c_long), ('b', ctypes.c_long), ('c', wt.DWORD), ('d', wt.DWORD)]
bih = BIH(); bih.biSize = ctypes.sizeof(BIH); bih.biWidth = w; bih.biHeight = -h; bih.biPlanes = 1; bih.biBitCount = 32
bits = ctypes.c_void_p(); bm = g.CreateDIBSection(scr, ctypes.byref(bih), 0, ctypes.byref(bits), None, 0)
g.SelectObject(mem, bm); g.SetStretchBltMode(mem, 4)
g.StretchBlt(mem, 0, 0, w, h, scr, r.left, r.top, W, H, 0x00CC0020); g.GdiFlush()
raw = ctypes.string_at(bits, w * h * 4)
if len(sys.argv) > 2: bring(other)
rows = b''.join(b'\x00' + bytes(x for px in range(w) for x in (raw[(y * w + px) * 4 + 2], raw[(y * w + px) * 4 + 1], raw[(y * w + px) * 4])) for y in range(h))
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b'')
open(sys.argv[1], 'wb').write(png); print(f'{sys.argv[1]} {w}x{h}')
