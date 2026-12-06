# uitoggle.py - hide/show the TERA UI (Left Ctrl + the key next to T, scan code 0x15 = "Z" on
# QWERTZ / "Y" on QWERTY) and verify the change by comparing the hotbar region of the screen.
import ctypes, ctypes.wintypes as wt, time

u = ctypes.WinDLL('user32'); g = ctypes.WinDLL('gdi32'); k = ctypes.WinDLL('kernel32')
u.FindWindowW.restype = wt.HWND; u.GetForegroundWindow.restype = wt.HWND; u.GetDC.restype = wt.HDC
g.CreateCompatibleDC.restype = wt.HDC; g.CreateCompatibleDC.argtypes = [wt.HDC]
g.CreateDIBSection.restype = wt.HBITMAP
g.CreateDIBSection.argtypes = [wt.HDC, ctypes.c_void_p, wt.UINT, ctypes.POINTER(ctypes.c_void_p), wt.HANDLE, wt.DWORD]
g.SelectObject.restype = wt.HGDIOBJ; g.SelectObject.argtypes = [wt.HDC, wt.HGDIOBJ]
g.SetStretchBltMode.argtypes = [wt.HDC, ctypes.c_int]
g.StretchBlt.argtypes = [wt.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.HDC, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.DWORD]
g.DeleteObject.argtypes = [wt.HGDIOBJ]; g.DeleteDC.argtypes = [wt.HDC]
u.ReleaseDC.argtypes = [wt.HWND, wt.HDC]
SCAN_LCTRL, SCAN_UI_KEY = 0x1D, 0x15

class KEYBDINPUT(ctypes.Structure):
    _fields_ = [('wVk', wt.WORD), ('wScan', wt.WORD), ('dwFlags', wt.DWORD), ('time', wt.DWORD), ('dwExtraInfo', ctypes.c_size_t)]
class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [('ki', KEYBDINPUT), ('pad', ctypes.c_byte * 32)]
    _fields_ = [('type', wt.DWORD), ('u', _U)]

def _key(scan, up):
    i = INPUT(); i.type = 1; i.u.ki = KEYBDINPUT(0, scan, 0x0008 | (0x0002 if up else 0), 0, 0)
    u.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT))

def tera_window():
    return u.FindWindowW('LaunchUnrealUWindowsClient', 'TERA')

def bring(w):
    fg = u.GetForegroundWindow(); me = k.GetCurrentThreadId(); ft = u.GetWindowThreadProcessId(fg, None)
    u.AttachThreadInput(me, ft, True); u.SetForegroundWindow(w); u.BringWindowToTop(w); u.AttachThreadInput(me, ft, False)
    if u.GetForegroundWindow() != w: u.SwitchToThisWindow(w, True)

class BIH(ctypes.Structure):
    _fields_ = [('biSize', wt.DWORD), ('biWidth', ctypes.c_long), ('biHeight', ctypes.c_long), ('biPlanes', wt.WORD), ('biBitCount', wt.WORD),
                ('biCompression', wt.DWORD), ('biSizeImage', wt.DWORD), ('a', ctypes.c_long), ('b', ctypes.c_long), ('c', wt.DWORD), ('d', wt.DWORD)]

def hotbar_sample(w):
    """Grey values of a 240x40 grid over the bottom-centre 45% x 10% of the window (hotbar area)."""
    return region_sample(w, 0.30, 0.86, 0.45, 0.10)

def tap(scan):
    _key(scan, False); time.sleep(0.05); _key(scan, True)

def region_sample(w, fx, fy, fw, fh, sw=240, sh=40):
    """Grey values of a sw x sh grid over a window region given as fractions of the window size."""
    r = wt.RECT(); u.GetWindowRect(w, ctypes.byref(r))
    W, H = r.right - r.left, r.bottom - r.top
    x0, y0, cw, ch = r.left + int(W * fx), r.top + int(H * fy), int(W * fw), int(H * fh)
    scr = u.GetDC(None); mem = g.CreateCompatibleDC(scr)
    bih = BIH(); bih.biSize = ctypes.sizeof(BIH); bih.biWidth = sw; bih.biHeight = -sh; bih.biPlanes = 1; bih.biBitCount = 32
    bits = ctypes.c_void_p(); bm = g.CreateDIBSection(scr, ctypes.byref(bih), 0, ctypes.byref(bits), None, 0)
    old = g.SelectObject(mem, bm); g.SetStretchBltMode(mem, 3)
    g.StretchBlt(mem, 0, 0, sw, sh, scr, x0, y0, cw, ch, 0x00CC0020); g.GdiFlush()
    raw = ctypes.string_at(bits, sw * sh * 4)
    g.SelectObject(mem, old); g.DeleteObject(bm); g.DeleteDC(mem); u.ReleaseDC(None, scr)
    return [(raw[i] + raw[i + 1] + raw[i + 2]) // 3 for i in range(0, len(raw), 4)]

def diff(a, b):
    return sum(abs(x - y) for x, y in zip(a, b)) / len(a)

def press_ctrl_z():
    _key(SCAN_LCTRL, False); time.sleep(0.05); _key(SCAN_UI_KEY, False); time.sleep(0.05)
    _key(SCAN_UI_KEY, True); time.sleep(0.05); _key(SCAN_LCTRL, True)

# TERA cycles through three states with LCtrl+Z: UI on -> UI off -> first-person (UI off) -> UI on.
# So: hide = 1 press, show = 2 presses. The state is checked against a reference sample of the
# hotbar taken while the UI is known to be on.
class UiControl:
    def __init__(self, w):
        self.w = w
        self.ref_on = hotbar_sample(w)   # call while the UI is visible
    def is_on(self, threshold=12.0):
        return diff(self.ref_on, hotbar_sample(self.w)) < threshold
    def hide(self):
        if not self.is_on(): return True
        press_ctrl_z(); time.sleep(0.7)
        return not self.is_on()
    def show(self):
        for _ in range(3):                # at most one full cycle
            if self.is_on(): return True
            press_ctrl_z(); time.sleep(0.7)
        return self.is_on()

# compatibility helper for older scripts: flip between on and off
_ctl = {}
def toggle_verified(w):
    c = _ctl.setdefault(w, UiControl(w))
    return c.hide() if c.is_on() else c.show()

if __name__ == '__main__':
    import sys
    w = tera_window(); other = u.GetForegroundWindow(); bring(w); time.sleep(0.8)
    c = UiControl(w)                      # assumes the UI is on right now
    action = sys.argv[1] if len(sys.argv) > 1 else 'hide'
    ok = c.hide() if action == 'hide' else c.show()
    print(f'UI {action}: {"ok" if ok else "NOT confirmed"}')
    bring(other)
