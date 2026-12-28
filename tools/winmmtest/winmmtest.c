// winmmtest.exe - tests build\x64-winmm\winmm.dll the way a client with its own dinput8.dll loads it.
// The exe imports WINMM.dll and DINPUT8.dll statically, like TERA.exe. With /DSTANDIN this file builds
// the stand-in for the client's dinput8.dll: it only passes DirectInput8Create on to the system DLL.
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <mmsystem.h>
#include <dinput.h>
#include <stdio.h>
typedef HRESULT(WINAPI *Create_t)(HINSTANCE, DWORD, REFIID, LPVOID *, LPUNKNOWN);

#if defined(STANDIN)
HRESULT WINAPI DirectInput8Create(HINSTANCE h, DWORD v, REFIID r, LPVOID *o, LPUNKNOWN u) {
    wchar_t p[MAX_PATH];
    GetSystemDirectoryW(p, MAX_PATH);
    wcscat_s(p, MAX_PATH, L"\\dinput8.dll");
    return ((Create_t)GetProcAddress(LoadLibraryW(p), "DirectInput8Create"))(h, v, r, o, u);
}
#else
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "dinput8.lib")
#pragma comment(lib, "winmm.lib")
static double now(void) { LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / f.QuadPart; }
static BOOL CALLBACK cb(LPCDIDEVICEINSTANCEW i, LPVOID p) { ++*(int *)p; return DIENUM_CONTINUE; }

// Every export of the system winmm must exist in ours under the same ordinal and jump to the same address.
static int check_exports(HMODULE mine, HMODULE sys) {
    BYTE *b = (BYTE *)sys;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_EXPORT_DIRECTORY *e = (IMAGE_EXPORT_DIRECTORY *)(b + nt->OptionalHeader.DataDirectory[0].VirtualAddress);
    DWORD *names = (DWORD *)(b + e->AddressOfNames), *fn = (DWORD *)(b + e->AddressOfFunctions), i;
    int bad = 0, n = 0;
    for (i = 0; i < e->NumberOfFunctions; i++) {
        BYTE *s, *want;
        if (!fn[i]) continue;
        want = (BYTE *)GetProcAddress(sys, MAKEINTRESOURCEA(e->Base + i));
        s = (BYTE *)GetProcAddress(mine, MAKEINTRESOURCEA(e->Base + i));
        n++;
        if (!s || s[0] != 0xFF || s[1] != 0x25 || *(BYTE **)(s + 6 + *(int *)(s + 2)) != want) { bad++; printf("  ordinal %lu wrong\n", e->Base + i); }
    }
    for (i = 0; i < e->NumberOfNames; i++) {
        const char *nm = (const char *)(b + names[i]);
        BYTE *s = (BYTE *)GetProcAddress(mine, nm);
        if (!s || *(BYTE **)(s + 6 + *(int *)(s + 2)) != (BYTE *)GetProcAddress(sys, nm)) { bad++; printf("  %s wrong\n", nm); }
    }
    printf("exports: %d checked, %d wrong\n", n, bad);
    return bad;
}

int main(void) {
    wchar_t p[MAX_PATH], q[MAX_PATH];
    HMODULE mine = GetModuleHandleW(L"winmm.dll");
    IDirectInput8W *di; int k, i, n, bad = 0; DWORD t0;
    GetModuleFileNameW(mine, p, MAX_PATH); printf("winmm   = %ls\n", p);
    GetModuleFileNameW(GetModuleHandleW(L"dinput8.dll"), q, MAX_PATH); printf("dinput8 = %ls\n", q);
    if (GetModuleHandleW(L"kernel32.dll") && !wcsstr(p, L"System32") && !wcsstr(p, L"SYSTEM32")) {
        wchar_t s[MAX_PATH]; GetSystemDirectoryW(s, MAX_PATH); wcscat_s(s, MAX_PATH, L"\\winmm.dll");
        bad += check_exports(mine, GetModuleHandleW(s));
    }
    t0 = timeGetTime(); timeBeginPeriod(1); Sleep(200); timeEndPeriod(1);
    printf("timeGetTime over Sleep(200): %lu ms, waveOut devices: %u\n", timeGetTime() - t0, waveOutGetNumDevs());
    if (FAILED(DirectInput8Create(GetModuleHandleW(0), DIRECTINPUT_VERSION, &IID_IDirectInput8W, (void **)&di, 0))) { puts("create failed"); return 1; }
    for (k = 0; k < 4; k++) {   // what TERA does each time it is activated
        double a = now(), b;
        n = 0;
        di->lpVtbl->EnumDevices(di, DI8DEVCLASS_GAMECTRL, cb, &n, DIEDFL_ATTACHEDONLY);
        b = now();
        for (i = 0; i < 4; i++) di->lpVtbl->GetDeviceStatus(di, &GUID_NULL);
        printf("activation %d: %d gamepads, search %.2f ms, status x4 %.2f ms\n", k + 1, n, b - a, now() - b);
    }
    di->lpVtbl->Release(di);
    printf("%s\n", bad ? "FAILED" : "OK");
    return bad != 0;
}
#endif
