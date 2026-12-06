// uiskip.dll - feasibility test only (x86, injected): drops the UI's draw calls on every second
// frame to measure how much FPS a cached UI could save at most. The UI will visibly flicker.
//   * learns the UI vertex shaders: those used in the biggest draw segment on the back buffer and
//     nowhere else in the frame (must be stable for 30 frames)
//   * then, on odd frames, draws on the back buffer with a UI vertex shader return S_OK unsent
//   * state calls are left alone; uiskip.off next to the DLL disables the skipping live
// Removes its hooks after RUN_SECONDS.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#define RUN_SECONDS 70
#define VT_N 119
static HMODULE g_self; static FILE *g_out; static char g_offPath[MAX_PATH];
static void **g_vt; static void *g_orig[VT_N];
static DWORD try_read(DWORD a) { DWORD v = 0; __try { v = *(volatile DWORD *)a; } __except (EXCEPTION_EXECUTE_HANDLER) { v = 0; } return v; }

#pragma pack(push, 4)
typedef struct { UINT w, h; DWORD fmt; UINT cnt; DWORD ms, msq, swap; HWND wnd; BOOL windowed, autoDS; DWORD dsFmt, flags; UINT hz, interval; } PP;
#pragma pack(pop)
static DWORD g_ref[2][VT_N]; static int g_nref;
static void make_refs(void) {
    typedef void *(WINAPI * C9)(UINT); typedef ULONG(__stdcall * Rel)(void *); typedef HRESULT(__stdcall * CD)(void *, UINT, DWORD, HWND, DWORD, PP *, void **);
    HMODULE d = GetModuleHandleW(L"d3d9.dll"); C9 c = d ? (C9)GetProcAddress(d, "Direct3DCreate9") : NULL; HWND w; void *o; int i;
    const DWORD fl[2] = {0x40, 0x44};
    if (!c) return;
    w = CreateWindowExW(0, L"STATIC", L"uiskip", WS_POPUP, 0, 0, 64, 64, 0, 0, 0, 0); o = c(32);
    if (!o) { DestroyWindow(w); return; }
    for (i = 0; i < 2; i++) {
        PP pp; void *dev = NULL; memset(&pp, 0, sizeof pp); pp.windowed = TRUE; pp.swap = 1; pp.wnd = w; pp.w = pp.h = 64;
        if (SUCCEEDED(((CD)(*(void ***)o)[16])(o, 0, 1, w, fl[i], &pp, &dev)) && dev) { memcpy(g_ref[g_nref++], *(void **)dev, sizeof g_ref[0]); ((Rel)(*(void ***)dev)[2])(dev); }
    }
    ((Rel)(*(void ***)o)[2])(o); DestroyWindow(w);
}
static void **find_device_vtable(void) {
    HMODULE exe = GetModuleHandleW(NULL); IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)((BYTE *)exe + ((IMAGE_DOS_HEADER *)exe)->e_lfanew);
    IMAGE_SECTION_HEADER *sh = IMAGE_FIRST_SECTION(nt); int i, k, j;
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++, sh++) {
        DWORD a, s = (DWORD)exe + sh->VirtualAddress, e = s + sh->Misc.VirtualSize;
        if (!(sh->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        for (a = s; a + 4 <= e; a += 4) {
            DWORD p = try_read(a), off;
            if (p < 0x10000 || (p & 3)) continue;
            for (off = 0; off < 0x400; off += 4) {
                DWORD q = off ? try_read(p + off) : p, vt;
                if (q < 0x10000 || (q & 3)) continue;
                vt = try_read(q); if (vt < 0x10000 || (vt & 3)) continue;
                for (k = 0; k < g_nref; k++) {
                    int same = 0;
                    if (try_read(vt) != g_ref[k][0]) continue;
                    for (j = 0; j < VT_N; j++) same += try_read(vt + 4 * j) == g_ref[k][j];
                    if (same >= 95) return (void **)vt;
                }
            }
        }
    }
    return NULL;
}

// ---- learning --------------------------------------------------------------------------------
#define MAXVS 64
static void *g_curRt, *g_curVs;
static int g_seg;                                      // segment index within the frame
static void *g_segRt[64]; static int g_segDraws[64];
static void *g_vsSeg[MAXVS]; static int g_vsSegIdx[MAXVS]; static int g_nvsSeg;   // (vs, segment) pairs this frame, deduped per vs
static void *g_vsMulti[MAXVS]; static int g_nvsMulti;  // vs seen in more than one segment this frame
static void *g_ui[8]; static int g_nui; static int g_stable; static void *g_bb;
static volatile LONG g_frame, g_on = 1, g_skipped, g_passed;

static void note_vs_use(void) {
    int i;
    for (i = 0; i < g_nvsSeg; i++) if (g_vsSeg[i] == g_curVs) {
        if (g_vsSegIdx[i] != g_seg) { int j; for (j = 0; j < g_nvsMulti; j++) if (g_vsMulti[j] == g_curVs) break; if (j == g_nvsMulti && g_nvsMulti < MAXVS) g_vsMulti[g_nvsMulti++] = g_curVs; }
        return;
    }
    if (g_nvsSeg < MAXVS) { g_vsSeg[g_nvsSeg] = g_curVs; g_vsSegIdx[g_nvsSeg++] = g_seg; }
}
static void learn_at_present(void) {
    int i, big = -1; void *bb = g_seg >= 0 ? g_segRt[g_seg] : NULL; void *cand[8]; int nc = 0;
    for (i = 0; i <= g_seg && i < 64; i++) if (g_segRt[i] == bb && (big < 0 || g_segDraws[i] > g_segDraws[big])) big = i;
    if (big < 0 || g_segDraws[big] < 30) { g_stable = 0; return; }
    for (i = 0; i < g_nvsSeg && nc < 8; i++) {
        int j, multi = 0;
        if (g_vsSegIdx[i] != big) continue;
        for (j = 0; j < g_nvsMulti; j++) if (g_vsMulti[j] == g_vsSeg[i]) multi = 1;
        if (!multi) cand[nc++] = g_vsSeg[i];
    }
    if (nc == 0) { g_stable = 0; return; }
    if (nc == g_nui && bb == g_bb && !memcmp(cand, g_ui, nc * sizeof(void *))) g_stable++;
    else { memcpy(g_ui, cand, nc * sizeof(void *)); g_nui = nc; g_bb = bb; g_stable = 1; }
}
static int learned(void) { return g_stable >= 30; }
static int is_ui_draw(void) {
    int i;
    if (!learned() || g_curRt != g_bb) return 0;
    for (i = 0; i < g_nui; i++) if (g_ui[i] == g_curVs) return 1;
    return 0;
}
static int skip_now(void) { return g_on && (g_frame & 1) && is_ui_draw(); }
static void count_draw(void) { if (g_seg >= 0 && g_seg < 64) g_segDraws[g_seg]++; if (!learned()) note_vs_use(); }

#define O(slot, T) ((T)g_orig[slot])
static HRESULT __stdcall hSetRT(void *d, DWORD i, void *s) {
    if (i == 0) { g_curRt = s; if (g_seg < 63) { g_seg++; g_segRt[g_seg] = s; g_segDraws[g_seg] = 0; } }
    return O(37, HRESULT(__stdcall *)(void *, DWORD, void *))(d, i, s);
}
static HRESULT __stdcall hSetVS(void *d, void *p) { g_curVs = p; return O(92, HRESULT(__stdcall *)(void *, void *))(d, p); }
#define DRAW_PROLOGUE count_draw(); if (skip_now()) { InterlockedIncrement(&g_skipped); return S_OK; } if (learned() && is_ui_draw()) InterlockedIncrement(&g_passed);
static HRESULT __stdcall hDP(void *d, DWORD t, UINT st, UINT pc) { DRAW_PROLOGUE return O(81, HRESULT(__stdcall *)(void *, DWORD, UINT, UINT))(d, t, st, pc); }
static HRESULT __stdcall hDIP(void *d, DWORD t, INT b, UINT mi, UINT nv, UINT si, UINT pc) { DRAW_PROLOGUE return O(82, HRESULT(__stdcall *)(void *, DWORD, INT, UINT, UINT, UINT, UINT))(d, t, b, mi, nv, si, pc); }
static HRESULT __stdcall hDPUP(void *d, DWORD t, UINT pc, const void *v, UINT s) { DRAW_PROLOGUE return O(83, HRESULT(__stdcall *)(void *, DWORD, UINT, const void *, UINT))(d, t, pc, v, s); }
static HRESULT __stdcall hDIPUP(void *d, DWORD t, UINT mi, UINT nv, UINT pc, const void *i, DWORD f, const void *v, UINT s) { DRAW_PROLOGUE return O(84, HRESULT(__stdcall *)(void *, DWORD, UINT, UINT, UINT, const void *, DWORD, const void *, UINT))(d, t, mi, nv, pc, i, f, v, s); }
static HRESULT __stdcall hPresent(void *d, const RECT *a, const RECT *b, HWND w, const void *r) {
    if (!learned()) learn_at_present();
    g_seg = -1; g_nvsSeg = 0; g_nvsMulti = 0;
    InterlockedIncrement(&g_frame);
    return O(17, HRESULT(__stdcall *)(void *, const RECT *, const RECT *, HWND, const void *))(d, a, b, w, r);
}

static const int kSlots[] = {17, 37, 81, 82, 83, 84, 92};
static void *hook_for(int s) { switch (s) { case 17: return hPresent; case 37: return hSetRT; case 81: return hDP; case 82: return hDIP; case 83: return hDPUP; case 84: return hDIPUP; case 92: return hSetVS; } return NULL; }
static void set_slot(int s, void *fn) { DWORD pr; VirtualProtect(&g_vt[s], 4, PAGE_READWRITE, &pr); g_orig[s] = g_vt[s]; InterlockedExchange((LONG *)&g_vt[s], (LONG)fn); VirtualProtect(&g_vt[s], 4, pr, &pr); }
static void restore_slot(int s) { DWORD pr; VirtualProtect(&g_vt[s], 4, PAGE_READWRITE, &pr); InterlockedExchange((LONG *)&g_vt[s], (LONG)g_orig[s]); VirtualProtect(&g_vt[s], 4, pr, &pr); }

static DWORD WINAPI run(LPVOID x) {
    char path[MAX_PATH], *s; int i, t; LONG ls = 0, lp = 0, lf = 0;
    GetModuleFileNameA(g_self, path, MAX_PATH); s = strrchr(path, 92);
    strcpy(s + 1, "uiskip.off"); strcpy(g_offPath, path);
    strcpy(s + 1, "uiskip.txt"); g_out = fopen(path, "w");
    g_seg = -1;
    make_refs(); g_vt = g_nref ? find_device_vtable() : NULL;
    if (!g_vt) { fprintf(g_out, "device not found\n"); fclose(g_out); return 0; }
    for (i = 0; i < (int)(sizeof kSlots / sizeof kSlots[0]); i++) set_slot(kSlots[i], hook_for(kSlots[i]));
    fprintf(g_out, "# hooked, learning...\n"); fflush(g_out);
    for (t = 0; t < RUN_SECONDS * 2; t++) {
        Sleep(500);
        g_on = GetFileAttributesA(g_offPath) == INVALID_FILE_ATTRIBUTES;
        if (t % 2 == 1) {
            LONG sk = g_skipped - ls, pa = g_passed - lp, fr = g_frame - lf; ls += sk; lp += pa; lf += fr;
            fprintf(g_out, "learned=%d (ui vs: %d) skipping=%s  frames %ld  UI draws skipped %ld, passed %ld\n", learned(), g_nui, g_on ? "on" : "off", fr, sk, pa);
            fflush(g_out);
        }
    }
    for (i = 0; i < (int)(sizeof kSlots / sizeof kSlots[0]); i++) restore_slot(kSlots[i]);
    fprintf(g_out, "# restored\n"); fclose(g_out);
    return 0;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p) {
    if (r == DLL_PROCESS_ATTACH) { g_self = h; DisableThreadLibraryCalls(h); CloseHandle(CreateThread(0, 0, run, 0, 0, 0)); }
    return TRUE;
}
