// winmm_proxy.cpp - lets the DLL be loaded as <TERA>\Binaries\winmm.dll
//
// For clients whose own launcher already ships a dinput8.dll (P100 Phoenix). TERA.exe imports
// WINMM.dll, so Windows loads ours from the game folder; every export jumps to the real
// %SystemRoot%\System32\winmm.dll (stubs in winmm_stubs.asm). The client's own DLL stays as it is.
#include "common.h"

extern "C" {
extern const char *const winmm_names[];
extern const DWORD winmm_count;
extern FARPROC winmm_fn[];
}

void winmm_proxy_init() {
    wchar_t p[MAX_PATH];
    GetSystemDirectoryW(p, MAX_PATH);
    wcscat_s(p, L"\\winmm.dll");
    HMODULE real = LoadLibraryW(p);
    DWORD ok = 0;
    for (DWORD i = 0; real && i < winmm_count; i++)
        if (FARPROC f = GetProcAddress(real, winmm_names[i])) { winmm_fn[i] = f; ok++; }
    logf("winmm: %u of %u functions forwarded to the system winmm.dll", ok, winmm_count);
}
