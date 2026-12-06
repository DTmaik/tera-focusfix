// d3dcount.dll - diagnostics only (x86, injected): counts IDirect3DDevice9 calls per frame.
//
// Device detection never calls into unknown objects:
//   1. create a throw-away D3D9 device on a hidden window (normal and multithreaded flavour) and
//      remember its vtable(s) - all devices of the same kind share one static vtable in d3d9.dll
//   2. confirm by READING memory only: search the exe's globals and the objects they point to for
//      an object whose first dword equals one of those vtables (that is the game's device)
// Then the selected vtable slots are redirected through counting thunks
// ("inc [counter]; jmp [original]"). One line per second goes to d3dcount.txt (unix-ms timestamp,
// per-frame averages). After RUN_SECONDS the original slots are restored.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>

#define RUN_SECONDS 50
enum { S_PRESENT = 17, S_SETRT = 37, S_CLEAR = 43, S_SETVIEWPORT = 47, S_SETRS = 57, S_SETTEX = 65, S_SETTSS = 67,
       S_SETSAMPLER = 69, S_SETSCISSOR = 75, S_DP = 81, S_DIP = 82, S_DPUP = 83, S_DIPUP = 84, S_SETDECL = 87,
       S_SETFVF = 89, S_SETVS = 92, S_SETVSC = 94, S_SETSTREAM = 100, S_SETIDX = 104, S_SETPS = 107, S_SETPSC = 109 };
static const struct { int slot; const char *name; int primArgOfs; } kSlots[] = {
    {S_PRESENT, "Present", 0}, {S_SETRT, "SetRenderTarget", 0}, {S_CLEAR, "Clear", 0}, {S_SETVIEWPORT, "SetViewport", 0},
    {S_SETRS, "SetRenderState", 0}, {S_SETTEX, "SetTexture", 0}, {S_SETTSS, "SetTextureStageState", 0},
    {S_SETSAMPLER, "SetSamplerState", 0}, {S_SETSCISSOR, "SetScissorRect", 0},
    {S_DP, "DrawPrimitive", 0x10}, {S_DIP, "DrawIndexedPrimitive", 0x1c}, {S_DPUP, "DrawPrimitiveUP", 0x0c},
    {S_DIPUP, "DrawIndexedPrimitiveUP", 0x14}, {S_SETDECL, "SetVertexDeclaration", 0}, {S_SETFVF, "SetFVF", 0},
    {S_SETVS, "SetVertexShader", 0}, {S_SETVSC, "SetVertexShaderConstantF", 0}, {S_SETSTREAM, "SetStreamSource", 0},
    {S_SETIDX, "SetIndices", 0}, {S_SETPS, "SetPixelShader", 0}, {S_SETPSC, "SetPixelShaderConstantF", 0},
};
#define NS (sizeof kSlots / sizeof kSlots[0])
static volatile LONG g_count[NS], g_prims[NS];
static void *g_orig[NS];
static void **g_vt;
static HMODULE g_self;
static FILE *g_out;

static DWORD try_read(DWORD a) { DWORD v = 0; __try { v = *(volatile DWORD *)a; } __except (EXCEPTION_EXECUTE_HANDLER) { v = 0; } return v; }

// ---- step 1: vtables of our own throw-away devices -----------------------------------
typedef struct { DWORD dummy; } D3DPP_PLACEHOLDER;
#pragma pack(push, 4)
typedef struct {   // D3DPRESENT_PARAMETERS (d3d9.h), declared here to avoid the SDK dependency
    UINT BackBufferWidth, BackBufferHeight; DWORD BackBufferFormat; UINT BackBufferCount;
    DWORD MultiSampleType, MultiSampleQuality, SwapEffect; HWND hDeviceWindow; BOOL Windowed, EnableAutoDepthStencil;
    DWORD AutoDepthStencilFormat, Flags; UINT FullScreen_RefreshRateInHz, PresentationInterval;
} PP;
#pragma pack(pop)
#define VT_N 119
static DWORD g_ownVt[2][VT_N];   // copies of our own devices' vtable entries (the tables themselves are per-device)
static int own_device_vtables(DWORD out[2]) {
    typedef void *(WINAPI * Create9_t)(UINT);
    typedef ULONG(__stdcall * Rel_t)(void *);
    typedef HRESULT(__stdcall * CreateDev_t)(void *, UINT, DWORD, HWND, DWORD, PP *, void **);
    HMODULE d3d = GetModuleHandleW(L"d3d9.dll");
    Create9_t create = d3d ? (Create9_t)GetProcAddress(d3d, "Direct3DCreate9") : NULL;
    HWND w; void *d3d9; int n = 0, i;
    const DWORD flags[2] = {0x40 /*HARDWARE_VERTEXPROCESSING*/, 0x40 | 0x4 /*| MULTITHREADED*/};
    if (!create) return 0;
    w = CreateWindowExW(0, L"STATIC", L"d3dcount", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
    d3d9 = create(32 /*D3D_SDK_VERSION*/);
    if (!d3d9) { DestroyWindow(w); return 0; }
    for (i = 0; i < 2; i++) {
        PP pp; void *dev = NULL; HRESULT hr;
        memset(&pp, 0, sizeof pp); pp.Windowed = TRUE; pp.SwapEffect = 1 /*DISCARD*/; pp.hDeviceWindow = w; pp.BackBufferWidth = pp.BackBufferHeight = 64;
        hr = ((CreateDev_t)(*(void ***)d3d9)[16])(d3d9, 0, 1 /*HAL*/, w, flags[i], &pp, &dev);
        if (SUCCEEDED(hr) && dev) {
            memcpy(g_ownVt[n], *(void **)dev, sizeof g_ownVt[n]);
            out[n++] = *(DWORD *)dev; ((Rel_t)(*(void ***)dev)[2])(dev);
        }
        if (g_out) fprintf(g_out, "# own device (flags 0x%lx): hr=0x%08lx vtable %08lx\n", flags[i], (DWORD)hr, n ? out[n - 1] : 0);
    }
    ((Rel_t)(*(void ***)d3d9)[2])(d3d9);
    DestroyWindow(w);
    return n;
}

// ---- step 2: read-only search for the game's device ------------------------------------
static DWORD find_object_with_vtable(const DWORD *vts, int nvt, DWORD *foundVt) {
    HMODULE exe = GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)((BYTE *)exe + ((IMAGE_DOS_HEADER *)exe)->e_lfanew);
    IMAGE_SECTION_HEADER *sh = IMAGE_FIRST_SECTION(nt); int i, k;
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++, sh++) {
        DWORD a, s = (DWORD)exe + sh->VirtualAddress, e = s + sh->Misc.VirtualSize;
        if (!(sh->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        for (a = s; a + 4 <= e; a += 4) {
            DWORD p = try_read(a), off;
            if (p < 0x10000 || (p & 3)) continue;
            for (off = 0; off < 0x400; off += 4) {
                DWORD q = off == 0 ? p : try_read(p + off), vt;
                if (q < 0x10000 || (q & 3)) continue;
                vt = try_read(q);
                if (vt < 0x10000 || (vt & 3)) continue;
                for (k = 0; k < nvt; k++) {
                    int j, same = 0;
                    if (try_read(vt) != g_ownVt[k][0]) continue;        // QueryInterface must match first
                    for (j = 0; j < VT_N; j++) same += try_read(vt + 4 * j) == g_ownVt[k][j];
                    if (same >= 100) {   // overlays may have redirected a few slots
                        if (g_out) fprintf(g_out, "# game device at %08lx (global %08lx + 0x%lx), vtable %08lx, %d/%d slots like our flavour %d\n", q, a, off, vt, same, VT_N, k);
                        *foundVt = vt; return q;
                    }
                }
            }
        }
    }
    return 0;
}

// ---- redundancy measurement: shadow the state and count calls that set the current value -------
// (calls are still forwarded unchanged; only counted)
static DWORD g_rs[256]; static BYTE g_rsKnown[256];
static DWORD g_ss[16][16]; static BYTE g_ssKnown[16][16];
static void *g_tex[16]; static BYTE g_texKnown[16];
static void *g_vs, *g_ps, *g_decl, *g_ib; static BYTE g_vsK, g_psK, g_declK, g_ibK;
static void *g_vb[4]; static UINT g_vbOff[4], g_vbStride[4]; static BYTE g_vbK[4];
static volatile LONG g_redund[NS];
static int idx_of(int slot) { int i; for (i = 0; i < (int)NS; i++) if (kSlots[i].slot == slot) return i; return 0; }
#define ORIG(slot, T) ((T)g_orig[idx_of(slot)])
#define HIT(slot, redundant) do { int _i = idx_of(slot); InterlockedIncrement(&g_count[_i]); if (redundant) InterlockedIncrement(&g_redund[_i]); } while (0)

// ---- resource locks (vertex/index buffer Lock, texture LockRect) by flag -----------------
// IDirect3DVertexBuffer9/IndexBuffer9: Lock = slot 11. IDirect3DTexture9: LockRect = slot 19.
enum { LK_VB, LK_IB, LK_TEX, LK_KINDS };
enum { LF_DISCARD, LF_NOOVERWRITE, LF_READONLY, LF_PLAIN, LF_FLAGS };
static volatile LONG g_lock[LK_KINDS][LF_FLAGS], g_lockBytes[LK_KINDS];
typedef struct { void **vt; void *orig; } LockHook;
static LockHook g_lh[LK_KINDS][16]; static int g_nlh[LK_KINDS];
static CRITICAL_SECTION g_lhCs;
static void *lock_orig(int kind, void *obj) {
    void **vt = *(void ***)obj; int i;
    for (i = 0; i < g_nlh[kind]; i++) if (g_lh[kind][i].vt == vt) return g_lh[kind][i].orig;
    return NULL;
}
static void lock_count(int kind, DWORD flags, UINT bytes) {
    int f = (flags & 0x2000) ? LF_DISCARD : (flags & 0x1000) ? LF_NOOVERWRITE : (flags & 0x10) ? LF_READONLY : LF_PLAIN;
    InterlockedIncrement(&g_lock[kind][f]); InterlockedExchangeAdd(&g_lockBytes[kind], (LONG)bytes);
}
static HRESULT __stdcall hVbLock(void *b, UINT off, UINT size, void **p, DWORD fl) {
    lock_count(LK_VB, fl, size); return ((HRESULT(__stdcall *)(void *, UINT, UINT, void **, DWORD))lock_orig(LK_VB, b))(b, off, size, p, fl);
}
static HRESULT __stdcall hIbLock(void *b, UINT off, UINT size, void **p, DWORD fl) {
    lock_count(LK_IB, fl, size); return ((HRESULT(__stdcall *)(void *, UINT, UINT, void **, DWORD))lock_orig(LK_IB, b))(b, off, size, p, fl);
}
static HRESULT __stdcall hTexLock(void *t, UINT lvl, void *lr, const RECT *rc, DWORD fl) {
    lock_count(LK_TEX, fl, rc ? (UINT)((rc->right - rc->left) * (rc->bottom - rc->top)) : 0);
    return ((HRESULT(__stdcall *)(void *, UINT, void *, const RECT *, DWORD))lock_orig(LK_TEX, t))(t, lvl, lr, rc, fl);
}
static void hook_lock(int kind, void *obj) {
    void **vt; int i, slot = kind == LK_TEX ? 19 : 11; void *fn = kind == LK_VB ? (void *)hVbLock : kind == LK_IB ? (void *)hIbLock : (void *)hTexLock;
    DWORD pr; int wantType = kind == LK_VB ? 6 : kind == LK_IB ? 7 : 3;   // D3DRTYPE_VERTEXBUFFER / INDEXBUFFER / TEXTURE
    if (!obj) return;
    vt = *(void ***)obj;
    if (vt[slot] == fn) return;
    // only plain 2D textures / buffers: cube and volume textures have a different LockRect signature
    if (((int(__stdcall *)(void *))vt[10])(obj) != wantType) return;
    EnterCriticalSection(&g_lhCs);
    for (i = 0; i < g_nlh[kind]; i++) if (g_lh[kind][i].vt == vt) { LeaveCriticalSection(&g_lhCs); return; }
    if (g_nlh[kind] < 16) {
        g_lh[kind][g_nlh[kind]].vt = vt; g_lh[kind][g_nlh[kind]].orig = vt[slot]; g_nlh[kind]++;
        VirtualProtect(&vt[slot], 4, PAGE_READWRITE, &pr); InterlockedExchange((LONG *)&vt[slot], (LONG)fn); VirtualProtect(&vt[slot], 4, pr, &pr);
    }
    LeaveCriticalSection(&g_lhCs);
}
static void unhook_locks(void) {
    int k, i; DWORD pr;
    for (k = 0; k < LK_KINDS; k++) for (i = 0; i < g_nlh[k]; i++) {
        int slot = k == LK_TEX ? 19 : 11; void **vt = g_lh[k][i].vt;
        VirtualProtect(&vt[slot], 4, PAGE_READWRITE, &pr); InterlockedExchange((LONG *)&vt[slot], (LONG)g_lh[k][i].orig); VirtualProtect(&vt[slot], 4, pr, &pr);
    }
}

static HRESULT __stdcall hSetRS(void *d, DWORD s, DWORD v) {
    int r = s < 256 && g_rsKnown[s] && g_rs[s] == v; if (s < 256) { g_rs[s] = v; g_rsKnown[s] = 1; }
    HIT(S_SETRS, r); return ORIG(S_SETRS, HRESULT(__stdcall *)(void *, DWORD, DWORD))(d, s, v);
}
static HRESULT __stdcall hSetSS(void *d, DWORD smp, DWORD t, DWORD v) {
    int k = smp & 15, r = t < 16 && g_ssKnown[k][t] && g_ss[k][t] == v; if (t < 16) { g_ss[k][t] = v; g_ssKnown[k][t] = 1; }
    HIT(S_SETSAMPLER, r); return ORIG(S_SETSAMPLER, HRESULT(__stdcall *)(void *, DWORD, DWORD, DWORD))(d, smp, t, v);
}
static HRESULT __stdcall hSetTex(void *d, DWORD st, void *t) {
    int k = st & 15, r = g_texKnown[k] && g_tex[k] == t; g_tex[k] = t; g_texKnown[k] = 1;
    if (t && !r) hook_lock(LK_TEX, t);
    HIT(S_SETTEX, r); return ORIG(S_SETTEX, HRESULT(__stdcall *)(void *, DWORD, void *))(d, st, t);
}
#define PTRHOOK(name, slot, var, known) \
    static HRESULT __stdcall name(void *d, void *p) { int r = known && var == p; var = p; known = 1; HIT(slot, r); \
        return ORIG(slot, HRESULT(__stdcall *)(void *, void *))(d, p); }
PTRHOOK(hSetVS, S_SETVS, g_vs, g_vsK)
PTRHOOK(hSetPS, S_SETPS, g_ps, g_psK)
PTRHOOK(hSetDecl, S_SETDECL, g_decl, g_declK)
static HRESULT __stdcall hSetIdx(void *d, void *p) {
    int r = g_ibK && g_ib == p; g_ib = p; g_ibK = 1; HIT(S_SETIDX, r);
    if (p && !r) hook_lock(LK_IB, p);
    return ORIG(S_SETIDX, HRESULT(__stdcall *)(void *, void *))(d, p);
}
static HRESULT __stdcall hSetStream(void *d, UINT n, void *vb, UINT off, UINT stride) {
    int k = n & 3, r = g_vbK[k] && g_vb[k] == vb && g_vbOff[k] == off && g_vbStride[k] == stride;
    if (vb && !r) hook_lock(LK_VB, vb);
    g_vb[k] = vb; g_vbOff[k] = off; g_vbStride[k] = stride; g_vbK[k] = 1;
    HIT(S_SETSTREAM, r); return ORIG(S_SETSTREAM, HRESULT(__stdcall *)(void *, UINT, void *, UINT, UINT))(d, n, vb, off, stride);
}
static void *redundancy_hook(int slot) {
    switch (slot) {
    case S_SETRS: return hSetRS; case S_SETSAMPLER: return hSetSS; case S_SETTEX: return hSetTex;
    case S_SETVS: return hSetVS; case S_SETPS: return hSetPS; case S_SETDECL: return hSetDecl;
    case S_SETIDX: return hSetIdx; case S_SETSTREAM: return hSetStream;
    }
    return NULL;
}

static BYTE *make_thunk(int i) {
    BYTE *t = (BYTE *)VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE), *p = t;
    if (kSlots[i].primArgOfs) {                                             // mov eax,[esp+ofs] ; add [prims],eax
        *p++ = 0x8b; *p++ = 0x44; *p++ = 0x24; *p++ = (BYTE)kSlots[i].primArgOfs;
        *p++ = 0x01; *p++ = 0x05; *(DWORD *)p = (DWORD)&g_prims[i]; p += 4;
    }
    *p++ = 0xff; *p++ = 0x05; *(DWORD *)p = (DWORD)&g_count[i]; p += 4;   // inc dword [count]
    *p++ = 0xff; *p++ = 0x25; *(DWORD *)p = (DWORD)&g_orig[i]; p += 4;    // jmp dword [orig]
    FlushInstructionCache(GetCurrentProcess(), t, 32);
    return t;
}
static void set_slot(int slot, void *fn) {
    DWORD pr; VirtualProtect(&g_vt[slot], 4, PAGE_READWRITE, &pr);
    InterlockedExchange((LONG *)&g_vt[slot], (LONG)fn);
    VirtualProtect(&g_vt[slot], 4, pr, &pr);
}
static unsigned long long unix_ms(void) {
    FILETIME ft; ULARGE_INTEGER u; GetSystemTimeAsFileTime(&ft); u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return (u.QuadPart - 116444736000000000ULL) / 10000ULL;
}

static DWORD WINAPI run(LPVOID x) {
    char path[MAX_PATH], *s; int i, sec, nvt; LONG last[NS] = {0}, lastP[NS] = {0}; DWORD vts[2], vt = 0;
    GetModuleFileNameA(g_self, path, MAX_PATH); s = strrchr(path, 92); strcpy(s + 1, "d3dcount.txt");
    g_out = fopen(path, "w");
    InitializeCriticalSection(&g_lhCs);
    nvt = own_device_vtables(vts);
    if (!nvt || !find_object_with_vtable(vts, nvt, &vt)) { fprintf(g_out, "device not found - nothing hooked\n"); fclose(g_out); return 0; }
    g_vt = (void **)vt;
    fprintf(g_out, "# hooking vtable %p\n# unix_ms frames", g_vt);
    for (i = 1; i < (int)NS; i++) fprintf(g_out, " %s", kSlots[i].name);
    fprintf(g_out, " | prims: DP DIP DPUP DIPUP (per frame) || redundant per frame: RS SS TEX VS PS DECL IDX STREAM\n"); fflush(g_out);
    for (i = 0; i < (int)NS; i++) {
        void *h = redundancy_hook(kSlots[i].slot);
        g_orig[i] = g_vt[kSlots[i].slot];
        set_slot(kSlots[i].slot, h ? h : make_thunk(i));
    }
    for (sec = 0; sec < RUN_SECONDS; sec++) {
        static LONG lastR[NS];
        LONG fr, c[NS], p[NS], rd[NS];
        Sleep(1000);
        for (i = 0; i < (int)NS; i++) {
            c[i] = g_count[i] - last[i]; last[i] += c[i]; p[i] = g_prims[i] - lastP[i]; lastP[i] += p[i];
            rd[i] = g_redund[i] - lastR[i]; lastR[i] += rd[i];
        }
        fr = c[0] ? c[0] : 1;
        fprintf(g_out, "%llu %ld", unix_ms(), c[0]);
        for (i = 1; i < (int)NS; i++) fprintf(g_out, " %.1f", c[i] / (double)fr);
        fprintf(g_out, " | %.0f %.0f %.0f %.0f ||", p[9] / (double)fr, p[10] / (double)fr, p[11] / (double)fr, p[12] / (double)fr);
        {
            static const int rs[] = {S_SETRS, S_SETSAMPLER, S_SETTEX, S_SETVS, S_SETPS, S_SETDECL, S_SETIDX, S_SETSTREAM};
            static LONG lastL[LK_KINDS][LF_FLAGS], lastB[LK_KINDS];
            int j, kk, ff;
            for (j = 0; j < 8; j++) fprintf(g_out, " %.1f", rd[idx_of(rs[j])] / (double)fr);
            fprintf(g_out, " ##");   // locks per frame: VB disc/noov/ro/plain bytes, IB ..., TEX ...
            for (kk = 0; kk < LK_KINDS; kk++) {
                for (ff = 0; ff < LF_FLAGS; ff++) { LONG v = g_lock[kk][ff]; fprintf(g_out, " %.1f", (v - lastL[kk][ff]) / (double)fr); lastL[kk][ff] = v; }
                { LONG v = g_lockBytes[kk]; fprintf(g_out, " %.0f", (v - lastB[kk]) / (double)fr); lastB[kk] = v; }
            }
        }
        fputc('\n', g_out);
        fflush(g_out);
    }
    for (i = 0; i < (int)NS; i++) set_slot(kSlots[i].slot, g_orig[i]);   // thunks stay allocated on purpose
    unhook_locks();
    fprintf(g_out, "# restored\n"); fclose(g_out);
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID p) {
    if (r == DLL_PROCESS_ATTACH) { g_self = h; DisableThreadLibraryCalls(h); CloseHandle(CreateThread(0, 0, run, 0, 0, 0)); }
    return TRUE;
}
