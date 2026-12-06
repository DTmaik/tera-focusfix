// statefilter.cpp - (32-bit client, Direct3D 9) drop redundant device state calls
//
// Measured on the P31 client: ~88% of all SetRenderState / SetSamplerState / SetTexture /
// shader / vertex-format / buffer calls set the value that is already active (35,000 per frame
// with the Scaleform UI visible, 22,000 without). Every one of them still goes through the D3D9
// runtime into the driver, which is where the render thread and the driver thread spend their time.
//
// The filter keeps a copy ("shadow") of the current device state and only forwards calls that
// change it. The shadow is dropped whenever something can change state behind our back:
//   Reset, BeginStateBlock..EndStateBlock (calls must reach the recorder), state block Apply,
//   SetFVF (changes the vertex declaration), Draw[Indexed]PrimitiveUP (resets stream 0 / indices).
// Bound resources are AddRef'd by D3D9, so a pointer that is still bound can't be reused by a new
// object - comparing pointers is safe.
//
// Device detection never calls into unknown objects: we create our own throw-away device, copy its
// vtable entries and look (read-only) for an object in the game's memory whose vtable matches.
// Under DXVK (Vulkan rendering) d3d9.dll is not the system one and the filter stays off.
#if defined(_M_IX86)
#include "common.h"
#include "perf.h"
#include <string.h>

namespace {

enum Slot {
    S_RESET = 16, S_PRESENT = 17, S_CREATESB = 59, S_BEGINSB = 60, S_ENDSB = 61, S_SETRS = 57, S_SETTEX = 65, S_SETSAMPLER = 69,
    S_DPUP = 83, S_DIPUP = 84, S_SETDECL = 87, S_SETFVF = 89, S_SETVS = 92, S_SETSTREAM = 100, S_SETIDX = 104, S_SETPS = 107,
};
const int VT_N = 119;

// ---- shadow state --------------------------------------------------------------------------
const int kSamplers = 22;   // 0..15 pixel samplers, 16..20 = D3DDMAPSAMPLER(256) and vertex samplers 257..260
struct Shadow {
    DWORD rs[256]; bool rsK[256];
    DWORD ss[kSamplers][16]; bool ssK[kSamplers][16];
    void *tex[kSamplers]; bool texK[kSamplers];
    void *vs, *ps, *decl, *ib; bool vsK, psK, declK, ibK;
    void *vb[16]; UINT vbOff[16], vbStride[16]; bool vbK[16];
};
Shadow g_sh;
volatile LONG g_on = 1;
volatile LONG g_recording;   // inside BeginStateBlock..EndStateBlock
volatile LONG g_forgetReq;   // set by other threads; the render thread clears the shadow itself
volatile LONG g_calls, g_skipped;

void forget_all() { memset(&g_sh, 0, sizeof g_sh); }
int sampler_index(DWORD s) { return s < 16 ? (int)s : (s >= 256 && s <= 260) ? 16 + (int)(s - 256) : -1; }
bool filtering() {
    if (g_forgetReq) { forget_all(); g_forgetReq = 0; }
    return g_on && !g_recording;
}

void **g_vt;
void *g_orig[VT_N];
#define ORIG(slot, T) ((T)g_orig[slot])

HRESULT __stdcall hSetRS(void *d, DWORD s, DWORD v) {
    InterlockedIncrement(&g_calls);
    if (s < 256) {
        if (filtering() && g_sh.rsK[s] && g_sh.rs[s] == v) { InterlockedIncrement(&g_skipped); return S_OK; }
        g_sh.rs[s] = v; g_sh.rsK[s] = !g_recording;
    }
    return ORIG(S_SETRS, HRESULT(__stdcall *)(void *, DWORD, DWORD))(d, s, v);
}
HRESULT __stdcall hSetSS(void *d, DWORD smp, DWORD t, DWORD v) {
    InterlockedIncrement(&g_calls);
    int k = sampler_index(smp);
    if (k >= 0 && t < 16) {
        if (filtering() && g_sh.ssK[k][t] && g_sh.ss[k][t] == v) { InterlockedIncrement(&g_skipped); return S_OK; }
        g_sh.ss[k][t] = v; g_sh.ssK[k][t] = !g_recording;
    }
    return ORIG(S_SETSAMPLER, HRESULT(__stdcall *)(void *, DWORD, DWORD, DWORD))(d, smp, t, v);
}
HRESULT __stdcall hSetTex(void *d, DWORD st, void *t) {
    InterlockedIncrement(&g_calls);
    int k = sampler_index(st);
    if (k >= 0) {
        if (filtering() && g_sh.texK[k] && g_sh.tex[k] == t) { InterlockedIncrement(&g_skipped); return S_OK; }
        HRESULT hr = ORIG(S_SETTEX, HRESULT(__stdcall *)(void *, DWORD, void *))(d, st, t);
        if (SUCCEEDED(hr)) { g_sh.tex[k] = t; g_sh.texK[k] = !g_recording; } else g_sh.texK[k] = false;
        return hr;
    }
    return ORIG(S_SETTEX, HRESULT(__stdcall *)(void *, DWORD, void *))(d, st, t);
}
#define PTR_HOOK(name, slot, var, known)                                                          \
    HRESULT __stdcall name(void *d, void *p) {                                                    \
        InterlockedIncrement(&g_calls);                                                           \
        if (filtering() && g_sh.known && g_sh.var == p) { InterlockedIncrement(&g_skipped); return S_OK; } \
        HRESULT hr = ORIG(slot, HRESULT(__stdcall *)(void *, void *))(d, p);                      \
        if (SUCCEEDED(hr)) { g_sh.var = p; g_sh.known = !g_recording; } else g_sh.known = false;  \
        return hr;                                                                                \
    }
PTR_HOOK(hSetVS, S_SETVS, vs, vsK)
PTR_HOOK(hSetPS, S_SETPS, ps, psK)
PTR_HOOK(hSetIdx, S_SETIDX, ib, ibK)
HRESULT __stdcall hSetDecl(void *d, void *p) {
    InterlockedIncrement(&g_calls);
    if (filtering() && g_sh.declK && g_sh.decl == p) { InterlockedIncrement(&g_skipped); return S_OK; }
    HRESULT hr = ORIG(S_SETDECL, HRESULT(__stdcall *)(void *, void *))(d, p);
    if (SUCCEEDED(hr)) { g_sh.decl = p; g_sh.declK = !g_recording; } else g_sh.declK = false;
    return hr;
}
HRESULT __stdcall hSetStream(void *d, UINT n, void *vb, UINT off, UINT stride) {
    InterlockedIncrement(&g_calls);
    if (n < 16) {
        if (filtering() && g_sh.vbK[n] && g_sh.vb[n] == vb && g_sh.vbOff[n] == off && g_sh.vbStride[n] == stride) { InterlockedIncrement(&g_skipped); return S_OK; }
        HRESULT hr = ORIG(S_SETSTREAM, HRESULT(__stdcall *)(void *, UINT, void *, UINT, UINT))(d, n, vb, off, stride);
        if (SUCCEEDED(hr)) { g_sh.vb[n] = vb; g_sh.vbOff[n] = off; g_sh.vbStride[n] = stride; g_sh.vbK[n] = !g_recording; } else g_sh.vbK[n] = false;
        return hr;
    }
    return ORIG(S_SETSTREAM, HRESULT(__stdcall *)(void *, UINT, void *, UINT, UINT))(d, n, vb, off, stride);
}
// state changes we don't track individually -> forget the affected part
HRESULT __stdcall hSetFVF(void *d, DWORD fvf) { g_sh.declK = false; return ORIG(S_SETFVF, HRESULT(__stdcall *)(void *, DWORD))(d, fvf); }
HRESULT __stdcall hDPUP(void *d, DWORD t, UINT n, const void *data, UINT stride) {
    HRESULT hr = ORIG(S_DPUP, HRESULT(__stdcall *)(void *, DWORD, UINT, const void *, UINT))(d, t, n, data, stride);
    g_sh.vbK[0] = false; g_sh.ibK = false;   // D3D9 leaves stream 0 / indices set to NULL
    return hr;
}
HRESULT __stdcall hDIPUP(void *d, DWORD t, UINT mi, UINT nv, UINT pc, const void *idx, DWORD fmt, const void *vtx, UINT stride) {
    HRESULT hr = ORIG(S_DIPUP, HRESULT(__stdcall *)(void *, DWORD, UINT, UINT, UINT, const void *, DWORD, const void *, UINT))(d, t, mi, nv, pc, idx, fmt, vtx, stride);
    g_sh.vbK[0] = false; g_sh.ibK = false;
    return hr;
}
HRESULT __stdcall hReset(void *d, void *pp) { forget_all(); HRESULT hr = ORIG(S_RESET, HRESULT(__stdcall *)(void *, void *))(d, pp); forget_all(); return hr; }
// Overlays (RTSS, Discord, ...) save/restore device state around Present, possibly with state
// blocks created before we were installed. Starting every frame with an empty shadow makes the
// filter immune to that; it only costs the first call of each state per frame.
HRESULT __stdcall hPresent(void *d, const RECT *a, const RECT *b, HWND w, const void *r) {
    HRESULT hr = ORIG(S_PRESENT, HRESULT(__stdcall *)(void *, const RECT *, const RECT *, HWND, const void *))(d, a, b, w, r);
    forget_all();
    return hr;
}
HRESULT __stdcall hBeginSB(void *d) { InterlockedExchange(&g_recording, 1); return ORIG(S_BEGINSB, HRESULT(__stdcall *)(void *))(d); }
HRESULT __stdcall hEndSB(void *d, void **sb);
HRESULT __stdcall hCreateSB(void *d, DWORD type, void **sb);

// ---- state block objects: Apply changes device state -> forget everything ------------------
// IDirect3DStateBlock9: 0 QI, 1 AddRef, 2 Release, 3 GetDevice, 4 Capture, 5 Apply.
// Vtables may be per object, so remember every distinct one (and its original Apply).
const int kMaxSbVt = 16;
void **g_sbVt[kMaxSbVt]; void *g_sbApply[kMaxSbVt]; int g_nSbVt;
HRESULT __stdcall hSbApply(void *sb) {
    void **vt = *(void ***)sb; void *orig = nullptr;
    for (int i = 0; i < g_nSbVt; i++) if (g_sbVt[i] == vt) { orig = g_sbApply[i]; break; }
    HRESULT hr = orig ? ((HRESULT(__stdcall *)(void *))orig)(sb) : E_FAIL;
    forget_all();
    return hr;
}
void hook_stateblock(void *sb) {
    if (!sb) return;
    void **vt = *(void ***)sb;
    for (int i = 0; i < g_nSbVt; i++) if (g_sbVt[i] == vt) return;
    if (g_nSbVt >= kMaxSbVt || vt[5] == (void *)hSbApply) return;
    g_sbVt[g_nSbVt] = vt; g_sbApply[g_nSbVt] = vt[5]; g_nSbVt++;   // register before swapping
    vtable_swap_slot(vt, 5, (void *)hSbApply);
}
HRESULT __stdcall hEndSB(void *d, void **sb) {
    HRESULT hr = ORIG(S_ENDSB, HRESULT(__stdcall *)(void *, void **))(d, sb);
    InterlockedExchange(&g_recording, 0);
    forget_all();   // anything set while recording was not applied to the device
    if (SUCCEEDED(hr) && sb) hook_stateblock(*sb);
    return hr;
}
HRESULT __stdcall hCreateSB(void *d, DWORD type, void **sb) {
    HRESULT hr = ORIG(S_CREATESB, HRESULT(__stdcall *)(void *, DWORD, void **))(d, type, sb);
    if (SUCCEEDED(hr) && sb) hook_stateblock(*sb);
    return hr;
}

// ---- device detection ----------------------------------------------------------------------
DWORD try_read(uintptr_t a) { DWORD v = 0; __try { v = *(volatile DWORD *)a; } __except (EXCEPTION_EXECUTE_HANDLER) { v = 0; } return v; }

#pragma pack(push, 4)
struct PP {   // D3DPRESENT_PARAMETERS
    UINT BackBufferWidth, BackBufferHeight; DWORD BackBufferFormat; UINT BackBufferCount;
    DWORD MultiSampleType, MultiSampleQuality, SwapEffect; HWND hDeviceWindow; BOOL Windowed, EnableAutoDepthStencil;
    DWORD AutoDepthStencilFormat, Flags; UINT FullScreen_RefreshRateInHz, PresentationInterval;
};
#pragma pack(pop)
DWORD g_ref[2][VT_N]; int g_nref;

bool make_reference_vtables(HMODULE d3d) {
    typedef void *(WINAPI * Create9_t)(UINT);
    typedef ULONG(__stdcall * Rel_t)(void *);
    typedef HRESULT(__stdcall * CreateDev_t)(void *, UINT, DWORD, HWND, DWORD, PP *, void **);
    Create9_t create = (Create9_t)GetProcAddress(d3d, "Direct3DCreate9");
    if (!create) return false;
    HWND w = CreateWindowExW(0, L"STATIC", L"focusfix", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    void *d3d9 = create(32);
    if (!d3d9) { DestroyWindow(w); return false; }
    const DWORD flags[2] = {0x40 /*HARDWARE_VERTEXPROCESSING*/, 0x44 /*... | MULTITHREADED*/};
    g_nref = 0;
    for (DWORD f : flags) {
        PP pp = {}; void *dev = nullptr;
        pp.Windowed = TRUE; pp.SwapEffect = 1; pp.hDeviceWindow = w; pp.BackBufferWidth = pp.BackBufferHeight = 64;
        if (SUCCEEDED(((CreateDev_t)(*(void ***)d3d9)[16])(d3d9, 0, 1, w, f, &pp, &dev)) && dev) {
            memcpy(g_ref[g_nref++], *(void **)dev, sizeof g_ref[0]);
            ((Rel_t)(*(void ***)dev)[2])(dev);
        }
    }
    ((Rel_t)(*(void ***)d3d9)[2])(d3d9);
    DestroyWindow(w);
    return g_nref > 0;
}

// read-only: exe globals -> (object) -> object whose vtable matches a reference device vtable
void **find_game_device_vtable() {
    HMODULE exe = GetModuleHandleW(nullptr);
    auto *nt = (IMAGE_NT_HEADERS32 *)((BYTE *)exe + ((IMAGE_DOS_HEADER *)exe)->e_lfanew);
    auto *sh = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sh++) {
        if (!(sh->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        uintptr_t s = (uintptr_t)exe + sh->VirtualAddress, e = s + sh->Misc.VirtualSize;
        for (uintptr_t a = s; a + 4 <= e; a += 4) {
            DWORD p = try_read(a);
            if (p < 0x10000 || (p & 3)) continue;
            for (DWORD off = 0; off < 0x400; off += 4) {
                DWORD q = off ? try_read(p + off) : p;
                if (q < 0x10000 || (q & 3)) continue;
                DWORD vt = try_read(q);
                if (vt < 0x10000 || (vt & 3)) continue;
                for (int k = 0; k < g_nref; k++) {
                    if (try_read(vt) != g_ref[k][0]) continue;
                    int same = 0;
                    for (int j = 0; j < VT_N; j++) same += try_read(vt + 4 * j) == g_ref[k][j];
                    if (same >= 100) return (void **)vt;
                }
            }
        }
    }
    return nullptr;
}

bool is_system_d3d9(HMODULE d3d) {
    wchar_t p[MAX_PATH], sys[MAX_PATH];
    GetModuleFileNameW(d3d, p, MAX_PATH);
    GetSystemDirectoryW(sys, MAX_PATH);
    return _wcsnicmp(p, sys, wcslen(sys)) == 0;
}

void hook(int slot, void *fn) { g_orig[slot] = g_vt[slot]; vtable_swap_slot(g_vt, slot, fn); }

} // namespace

PatchResult statefilter_install() {
    HMODULE d3d = GetModuleHandleW(L"d3d9.dll");
    if (!d3d) return kPatchNotReady;
    if (!is_system_d3d9(d3d)) { logf("statefilter: d3d9.dll is not the system one (Vulkan/DXVK or a wrapper) - not needed"); return kPatchMismatch; }
    if (!g_nref && !make_reference_vtables(d3d)) return kPatchNotReady;
    void **vt = find_game_device_vtable();
    if (!vt) return kPatchNotReady;
    g_vt = vt;
    forget_all();
    hook(S_RESET, (void *)hReset); hook(S_PRESENT, (void *)hPresent); hook(S_CREATESB, (void *)hCreateSB); hook(S_BEGINSB, (void *)hBeginSB); hook(S_ENDSB, (void *)hEndSB);
    hook(S_DPUP, (void *)hDPUP); hook(S_DIPUP, (void *)hDIPUP); hook(S_SETFVF, (void *)hSetFVF);
    hook(S_SETRS, (void *)hSetRS); hook(S_SETSAMPLER, (void *)hSetSS); hook(S_SETTEX, (void *)hSetTex);
    hook(S_SETVS, (void *)hSetVS); hook(S_SETPS, (void *)hSetPS); hook(S_SETDECL, (void *)hSetDecl);
    hook(S_SETIDX, (void *)hSetIdx); hook(S_SETSTREAM, (void *)hSetStream);
    return kPatchApplied;
}
bool statefilter_enable(bool on) { g_forgetReq = 1; g_on = on; return true; }
bool statefilter_enabled() { return g_on != 0; }
void statefilter_stats(LONG *calls, LONG *skipped) { *calls = g_calls; *skipped = g_skipped; }
void **statefilter_vtable() { return g_vt; }   // the game's device vtable once found (uicache builds on it)
#endif
