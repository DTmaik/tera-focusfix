// uiprobe.dll - diagnostics only (x86, injected, read-only towards the game): records the frame
// structure of the D3D9 stream to find where the UI is drawn.
//   * every SetRenderTarget(0, x) starts a new "segment"; per frame we keep the segment list
//   * for the final segment (the one Present shows) the draw calls are recorded with shaders,
//     blend states, viewport, primitive count, texture
// Every 2 s one sample frame is written to uiprobe.txt; every second a summary line.
// Device detection: own throw-away device as template, then read-only search (as in d3dcount).
// The hooks are removed again after RUN_SECONDS.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#define RUN_SECONDS 50
#define VT_N 119
static HMODULE g_self; static FILE *g_out;
static void **g_vt; static void *g_orig[VT_N];
static DWORD try_read(DWORD a) { DWORD v = 0; __try { v = *(volatile DWORD *)a; } __except (EXCEPTION_EXECUTE_HANDLER) { v = 0; } return v; }

// ---- device detection (same approach as d3dcount) ------------------------------------------
#pragma pack(push, 4)
typedef struct { UINT w, h; DWORD fmt; UINT cnt; DWORD ms, msq, swap; HWND wnd; BOOL windowed, autoDS; DWORD dsFmt, flags; UINT hz, interval; } PP;
#pragma pack(pop)
static DWORD g_ref[2][VT_N]; static int g_nref;
static void make_refs(void) {
    typedef void *(WINAPI * C9)(UINT); typedef ULONG(__stdcall * Rel)(void *); typedef HRESULT(__stdcall * CD)(void *, UINT, DWORD, HWND, DWORD, PP *, void **);
    HMODULE d = GetModuleHandleW(L"d3d9.dll"); C9 c = d ? (C9)GetProcAddress(d, "Direct3DCreate9") : NULL; HWND w; void *o; int i;
    const DWORD fl[2] = {0x40, 0x44};
    if (!c) return;
    w = CreateWindowExW(0, L"STATIC", L"uiprobe", WS_POPUP, 0, 0, 64, 64, 0, 0, 0, 0); o = c(32);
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
                    if (same >= 95) { fprintf(g_out, "# device %08lx vtable %08lx (%d/%d slots match)\n", q, vt, same, VT_N); return (void **)vt; }
                }
            }
        }
    }
    return NULL;
}

// ---- tracked state ---------------------------------------------------------------------------
static void *g_vs, *g_ps, *g_tex0; static DWORD g_rs[256]; static DWORD g_vpW, g_vpH;
typedef struct { int kind, seg; UINT prims; void *vs, *ps, *tex0; DWORD abe, src, dst, sep, srcA, dstA, z, vpW, vpH, blendop; } Ev;
#define MAXEV 16384
#define MAXSEG 64
static Ev g_ev[MAXEV]; static int g_nev;           // all draws of the frame, tagged with their segment
static void *g_segRt[MAXSEG]; static int g_segDraws[MAXSEG], g_nseg;
static int g_curDraws;
static volatile LONG g_frames, g_sumFinal, g_sumSegs, g_sample;
enum { RS_ZENABLE = 7, RS_SRCBLEND = 19, RS_DESTBLEND = 20, RS_ALPHABLENDENABLE = 27, RS_BLENDOP = 171, RS_SEPALPHA = 206, RS_SRCBLENDALPHA = 207, RS_DESTBLENDALPHA = 208 };

static void record_draw(int kind, UINT prims) {
    g_curDraws++;
    if (g_nev < MAXEV) {
        Ev *e = &g_ev[g_nev++];
        e->kind = kind; e->seg = g_nseg - 1; e->prims = prims; e->vs = g_vs; e->ps = g_ps; e->tex0 = g_tex0;
        e->abe = g_rs[RS_ALPHABLENDENABLE]; e->src = g_rs[RS_SRCBLEND]; e->dst = g_rs[RS_DESTBLEND]; e->blendop = g_rs[RS_BLENDOP];
        e->sep = g_rs[RS_SEPALPHA]; e->srcA = g_rs[RS_SRCBLENDALPHA]; e->dstA = g_rs[RS_DESTBLENDALPHA]; e->z = g_rs[RS_ZENABLE];
        e->vpW = g_vpW; e->vpH = g_vpH;
    }
}
static void close_segment(void) { if (g_nseg > 0) g_segDraws[g_nseg - 1] = g_curDraws; }

#define O(slot, T) ((T)g_orig[slot])
static HRESULT __stdcall hSetRT(void *d, DWORD i, void *s) {
    if (i == 0) { close_segment(); if (g_nseg < MAXSEG) g_segRt[g_nseg++] = s; g_curDraws = 0; }
    return O(37, HRESULT(__stdcall *)(void *, DWORD, void *))(d, i, s);
}
static HRESULT __stdcall hSetRS(void *d, DWORD s, DWORD v) { if (s < 256) g_rs[s] = v; return O(57, HRESULT(__stdcall *)(void *, DWORD, DWORD))(d, s, v); }
static HRESULT __stdcall hSetTex(void *d, DWORD st, void *t) { if (st == 0) g_tex0 = t; return O(65, HRESULT(__stdcall *)(void *, DWORD, void *))(d, st, t); }
static HRESULT __stdcall hSetVS(void *d, void *p) { g_vs = p; return O(92, HRESULT(__stdcall *)(void *, void *))(d, p); }
static HRESULT __stdcall hSetPS(void *d, void *p) { g_ps = p; return O(107, HRESULT(__stdcall *)(void *, void *))(d, p); }
static HRESULT __stdcall hSetVP(void *d, const DWORD *vp) { if (vp) { g_vpW = vp[2]; g_vpH = vp[3]; } return O(47, HRESULT(__stdcall *)(void *, const DWORD *))(d, vp); }
static HRESULT __stdcall hDP(void *d, DWORD t, UINT st, UINT pc) { record_draw(1, pc); return O(81, HRESULT(__stdcall *)(void *, DWORD, UINT, UINT))(d, t, st, pc); }
static HRESULT __stdcall hDIP(void *d, DWORD t, INT b, UINT mi, UINT nv, UINT si, UINT pc) { record_draw(2, pc); return O(82, HRESULT(__stdcall *)(void *, DWORD, INT, UINT, UINT, UINT, UINT))(d, t, b, mi, nv, si, pc); }
static HRESULT __stdcall hDPUP(void *d, DWORD t, UINT pc, const void *v, UINT s) { record_draw(3, pc); return O(83, HRESULT(__stdcall *)(void *, DWORD, UINT, const void *, UINT))(d, t, pc, v, s); }
static HRESULT __stdcall hDIPUP(void *d, DWORD t, UINT mi, UINT nv, UINT pc, const void *i, DWORD f, const void *v, UINT s) { record_draw(4, pc); return O(84, HRESULT(__stdcall *)(void *, DWORD, UINT, UINT, UINT, const void *, DWORD, const void *, UINT))(d, t, mi, nv, pc, i, f, v, s); }

static void dump_frame(void) {
    // the "UI candidate": the segment with the most draws on the render target Present shows
    int i, j, ui = -1, shown = 0; void *bb = g_nseg ? g_segRt[g_nseg - 1] : NULL;
    static void *vsUi[128], *psUi[128]; static int vsN[128], psN[128]; int nvs = 0, nps = 0;
    static void *other[4096]; int nother = 0;
    fprintf(g_out, "== sample frame: %d segments:", g_nseg);
    for (i = 0; i < g_nseg; i++) {
        fprintf(g_out, " [rt %p: %d]", g_segRt[i], g_segDraws[i]);
        if (g_segRt[i] == bb && (ui < 0 || g_segDraws[i] > g_segDraws[ui])) ui = i;
    }
    fprintf(g_out, "\n");
    if (ui < 0 || g_segDraws[ui] == 0) { fprintf(g_out, "   no draws on the backbuffer\n"); fflush(g_out); return; }
    fprintf(g_out, "   UI candidate = segment %d (%d draws); its first 30 and last 4 draws:\n", ui, g_segDraws[ui]);
    for (i = 0; i < g_nev; i++) {
        Ev *e = &g_ev[i];
        if (e->seg != ui) {   // collect shaders used anywhere else in the frame
            for (j = 0; j < nother; j++) if (other[j] == e->vs) break;
            if (j == nother && nother < 4096) other[nother++] = e->vs;
            continue;
        }
        if (shown < 30 || i >= g_nev - 4 || (i + 1 < g_nev && g_ev[i + 1].seg != ui && shown >= 30))
            fprintf(g_out, "   #%-4d k%d prims %-6u vs %p ps %p tex %p blend %lu %lu>%lu op%lu sepA %lu %lu>%lu z%lu vp %lux%lu\n",
                    shown, e->kind, e->prims, e->vs, e->ps, e->tex0, e->abe, e->src, e->dst, e->blendop, e->sep, e->srcA, e->dstA, e->z, e->vpW, e->vpH);
        else if (shown == 30) fprintf(g_out, "   ...\n");
        shown++;
        for (j = 0; j < nvs; j++) if (vsUi[j] == e->vs) { vsN[j]++; break; }
        if (j == nvs && nvs < 128) { vsUi[nvs] = e->vs; vsN[nvs++] = 1; }
        for (j = 0; j < nps; j++) if (psUi[j] == e->ps) { psN[j]++; break; }
        if (j == nps && nps < 128) { psUi[nps] = e->ps; psN[nps++] = 1; }
    }
    fprintf(g_out, "   UI vertex shaders (x count, * = also used outside the UI segment):");
    for (j = 0; j < nvs; j++) { int k, used = 0; for (k = 0; k < nother; k++) if (other[k] == vsUi[j]) used = 1; fprintf(g_out, " %p x%d%s", vsUi[j], vsN[j], used ? "*" : ""); }
    fprintf(g_out, "\n   UI pixel shaders:");
    for (j = 0; j < nps; j++) fprintf(g_out, " %p x%d", psUi[j], psN[j]);
    fprintf(g_out, "\n"); fflush(g_out);
}
static HRESULT __stdcall hPresent(void *d, const RECT *a, const RECT *b, HWND w, const void *r) {
    close_segment();
    InterlockedIncrement(&g_frames); InterlockedExchangeAdd(&g_sumFinal, g_nseg ? g_segDraws[g_nseg - 1] : 0); InterlockedExchangeAdd(&g_sumSegs, g_nseg);
    if (InterlockedExchange(&g_sample, 0)) dump_frame();
    g_nseg = 0; g_nev = 0; g_curDraws = 0;
    return O(17, HRESULT(__stdcall *)(void *, const RECT *, const RECT *, HWND, const void *))(d, a, b, w, r);
}

static void set_slot(int s, void *fn) { DWORD pr; VirtualProtect(&g_vt[s], 4, PAGE_READWRITE, &pr); g_orig[s] = g_vt[s]; InterlockedExchange((LONG *)&g_vt[s], (LONG)fn); VirtualProtect(&g_vt[s], 4, pr, &pr); }
static void restore_slot(int s) { DWORD pr; VirtualProtect(&g_vt[s], 4, PAGE_READWRITE, &pr); InterlockedExchange((LONG *)&g_vt[s], (LONG)g_orig[s]); VirtualProtect(&g_vt[s], 4, pr, &pr); }
static const int kSlots[] = {17, 37, 47, 57, 65, 81, 82, 83, 84, 92, 107};
static void *hook_for(int s) {
    switch (s) { case 17: return hPresent; case 37: return hSetRT; case 47: return hSetVP; case 57: return hSetRS; case 65: return hSetTex;
    case 81: return hDP; case 82: return hDIP; case 83: return hDPUP; case 84: return hDIPUP; case 92: return hSetVS; case 107: return hSetPS; }
    return NULL;
}

static DWORD WINAPI run(LPVOID x) {
    char path[MAX_PATH], *s; int i, sec; LONG lf = 0, lsum = 0, lseg = 0;
    GetModuleFileNameA(g_self, path, MAX_PATH); s = strrchr(path, 92); strcpy(s + 1, "uiprobe.txt");
    g_out = fopen(path, "w");
    make_refs();
    g_vt = g_nref ? find_device_vtable() : NULL;
    if (!g_vt) { fprintf(g_out, "device not found - nothing hooked\n"); fclose(g_out); return 0; }
    for (i = 0; i < (int)(sizeof kSlots / sizeof kSlots[0]); i++) set_slot(kSlots[i], hook_for(kSlots[i]));
    fprintf(g_out, "# hooked\n"); fflush(g_out);
    for (sec = 0; sec < RUN_SECONDS; sec++) {
        LONG f, sm, sg; FILETIME ft; ULARGE_INTEGER u;
        Sleep(1000);
        f = g_frames - lf; sm = g_sumFinal - lsum; sg = g_sumSegs - lseg; lf += f; lsum += sm; lseg += sg;
        GetSystemTimeAsFileTime(&ft); u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
        fprintf(g_out, "%llu fps %ld final-segment draws/frame %.1f segments/frame %.1f\n", (u.QuadPart - 116444736000000000ULL) / 10000ULL, f, f ? sm / (double)f : 0, f ? sg / (double)f : 0);
        fflush(g_out);
        if (sec % 2 == 1) g_sample = 1;
    }
    for (i = 0; i < (int)(sizeof kSlots / sizeof kSlots[0]); i++) restore_slot(kSlots[i]);
    fprintf(g_out, "# restored\n"); fclose(g_out);
    return 0;
}
BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p) {
    if (r == DLL_PROCESS_ATTACH) { g_self = h; DisableThreadLibraryCalls(h); CloseHandle(CreateThread(0, 0, run, 0, 0, 0)); }
    return TRUE;
}
