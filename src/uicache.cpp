// uicache.cpp - (32-bit client, Direct3D 9) draw the Scaleform HUD less often
//
// Measured: the HUD (skill bar, chat, minimap, unit frames) is drawn in its own render-target
// segment on the back buffer with two vertex shaders that are used nowhere else; ~450-1000
// tiny draw calls per frame. Names over characters and damage numbers are drawn elsewhere and are
// not affected. Dropping half of the HUD draws gave +12% FPS.
//
// Every frame decides:
//   refresh frame (default 60 per second): the HUD draws are redirected into our own render
//     texture (cleared to transparent), with the alpha channel set up to accumulate coverage,
//     then that texture is blended onto the back buffer
//   other frames: the HUD draw calls are dropped and the cached texture is blended instead
// Exactness: normal alpha blending (SRCALPHA/INVSRCALPHA or ONE/INVSRCALPHA) and additive blending
// composite identically; any other mode makes that frame fall back to direct drawing and pauses
// caching for a few seconds. (One rounding difference: an additive glow that saturates over a very
// bright pixel and is then covered by a normal element clamps later than on direct drawing.) Only frames in which the game actually draws HUD get the overlay, so
// hiding the UI (Ctrl+Z) still works. State calls are never dropped - only draw calls.
//
// Hooks sit in front of statefilter (statefilter_vtable), so our own calls go through it.
#if defined(_M_IX86)
#include "common.h"
#include "perf.h"
#include <stdio.h>
#include <string.h>

void **statefilter_vtable();

namespace {

enum Slot { S_RESET = 16, S_PRESENT = 17, S_CREATETEX = 23, S_SETRT = 37, S_GETRT = 38, S_GETVP = 48, S_SETVP = 47, S_CLEAR = 43,
            S_SETRS = 57, S_GETRS = 58, S_GETTEX = 64, S_SETTEX = 65, S_GETTSS = 66, S_SETTSS = 67, S_GETSS = 68, S_SETSS = 69,
            S_DP = 81, S_DIP = 82, S_DPUP = 83, S_DIPUP = 84, S_SETDECL = 87, S_GETDECL = 88, S_SETFVF = 89, S_GETFVF = 90,
            S_SETVS = 92, S_GETVS = 93, S_SETSTREAM = 100, S_GETSTREAM = 101, S_SETIDX = 104, S_GETIDX = 105, S_SETPS = 107, S_GETPS = 108 };
enum RS { RS_ZENABLE = 7, RS_ZWRITE = 14, RS_ALPHATEST = 15, RS_SRCBLEND = 19, RS_DESTBLEND = 20, RS_CULL = 22, RS_ALPHABLEND = 27,
          RS_FOG = 28, RS_STENCIL = 52, RS_LIGHTING = 137, RS_COLORWRITE = 168, RS_BLENDOP = 171, RS_SCISSOR = 174,
          RS_SRGBWRITE = 194, RS_SEPALPHA = 206, RS_SRCBLENDA = 207, RS_DESTBLENDA = 208, RS_BLENDOPA = 209 };
enum Blend { B_ZERO = 1, B_ONE = 2, B_SRCALPHA = 5, B_INVSRCALPHA = 6 };

void **g_vt;
void *g_orig[120];
#define O(slot, T) ((T)g_orig[slot])
#define DEV_CALL(slot, T, ...) O(slot, T)(__VA_ARGS__)

// ---- settings / switches -----------------------------------------------------------------
volatile LONG g_on = 1;
double g_refreshMs = 1000.0 / 60;
LARGE_INTEGER g_qpf;
double now() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart * 1000.0 / g_qpf.QuadPart; }

// ---- learning: which vertex shaders draw the HUD, and on which surface ----------------------
const int kMaxVs = 64, kMaxSeg = 64;
void *g_curRt, *g_curVs;
int g_seg = -1;
void *g_segRt[kMaxSeg]; int g_segDraws[kMaxSeg];
void *g_vsSeg[kMaxVs]; int g_vsSegIdx[kMaxVs], g_nvsSeg;
void *g_vsMulti[kMaxVs]; int g_nvsMulti;
void *g_ui[8]; int g_nui, g_stable; void *g_bb;
bool learned() { return g_stable >= 30; }
void note_vs_use() {
    for (int i = 0; i < g_nvsSeg; i++) if (g_vsSeg[i] == g_curVs) {
        if (g_vsSegIdx[i] != g_seg) {
            int j = 0; while (j < g_nvsMulti && g_vsMulti[j] != g_curVs) j++;
            if (j == g_nvsMulti && g_nvsMulti < kMaxVs) g_vsMulti[g_nvsMulti++] = g_curVs;
        }
        return;
    }
    if (g_nvsSeg < kMaxVs) { g_vsSeg[g_nvsSeg] = g_curVs; g_vsSegIdx[g_nvsSeg++] = g_seg; }
}
void learn_at_present() {
    if (g_seg < 0) { g_stable = 0; return; }
    void *bb = g_segRt[g_seg]; int big = -1;
    for (int i = 0; i <= g_seg && i < kMaxSeg; i++) if (g_segRt[i] == bb && (big < 0 || g_segDraws[i] > g_segDraws[big])) big = i;
    if (big < 0 || g_segDraws[big] < 30) { g_stable = 0; return; }
    void *cand[8]; int nc = 0;
    for (int i = 0; i < g_nvsSeg && nc < 8; i++) {
        if (g_vsSegIdx[i] != big) continue;
        bool multi = false; for (int j = 0; j < g_nvsMulti; j++) if (g_vsMulti[j] == g_vsSeg[i]) multi = true;
        if (!multi) cand[nc++] = g_vsSeg[i];
    }
    if (!nc) { g_stable = 0; return; }
    if (nc == g_nui && bb == g_bb && !memcmp(cand, g_ui, nc * sizeof(void *))) g_stable++;
    else { memcpy(g_ui, cand, nc * sizeof(void *)); g_nui = nc; g_bb = bb; g_stable = 1; }
}
bool is_ui_draw() {
    if (!learned() || g_curRt != g_bb) return false;
    for (int i = 0; i < g_nui; i++) if (g_ui[i] == g_curVs) return true;
    return false;
}

// ---- cache texture -----------------------------------------------------------------------
void *g_tex, *g_surf; UINT g_w, g_h; bool g_cacheValid;
typedef ULONG(__stdcall *Release_t)(void *);
void release_cache() {
    if (g_surf) { (*(Release_t *)(*(void ***)g_surf + 2))(g_surf); g_surf = nullptr; }
    if (g_tex) { (*(Release_t *)(*(void ***)g_tex + 2))(g_tex); g_tex = nullptr; }
    g_cacheValid = false;
}
bool ensure_cache(void *dev) {
    struct Desc { DWORD fmt, type, usage, pool, ms, msq; UINT w, h; } d = {};
    typedef HRESULT(__stdcall * GetDesc_t)(void *, Desc *);
    if (!g_bb || FAILED((*(GetDesc_t *)(*(void ***)g_bb + 12))(g_bb, &d))) return false;
    if (d.ms != 0) return false;                                   // multisampled target: not supported
    if (d.fmt != 21 /*A8R8G8B8*/ && d.fmt != 22 /*X8R8G8B8*/) return false;
    if (g_tex && d.w == g_w && d.h == g_h) return true;
    release_cache();
    typedef HRESULT(__stdcall * CreateTex_t)(void *, UINT, UINT, UINT, DWORD, DWORD, DWORD, void **, HANDLE *);
    if (FAILED(DEV_CALL(S_CREATETEX, CreateTex_t, dev, d.w, d.h, 1, 1 /*RENDERTARGET*/, 21, 0 /*DEFAULT*/, &g_tex, nullptr)) || !g_tex) { g_tex = nullptr; return false; }
    typedef HRESULT(__stdcall * GetSurf_t)(void *, UINT, void **);
    if (FAILED((*(GetSurf_t *)(*(void ***)g_tex + 18))(g_tex, 0, &g_surf)) || !g_surf) { release_cache(); return false; }
    g_w = d.w; g_h = d.h;
    return true;
}

// ---- per-frame state -----------------------------------------------------------------------
enum Mode { M_NONE, M_REDIRECT, M_SKIP, M_DIRECT };
Mode g_mode = M_NONE;            // what we do with HUD draws in the current HUD segment
bool g_uiSeen;                   // HUD draws happened in this frame's HUD segment
bool g_hudDone;                  // the cached part of this frame's HUD is finished; later HUD draws go direct
double g_lastRefresh, g_pauseUntil;
DWORD g_game[256];               // the game's own values of the blend states we remap
volatile LONG g_refreshes, g_reuses, g_dropped, g_fallbacks, g_foreign;
bool g_fallbackLogged;

typedef HRESULT(__stdcall *SetRS_t)(void *, DWORD, DWORD);
typedef HRESULT(__stdcall *SetRT_t)(void *, DWORD, void *);
void set_rs(void *dev, DWORD s, DWORD v) { DEV_CALL(S_SETRS, SetRS_t, dev, s, v); }
struct Viewport { DWORD x, y, w, h; float mn, mx; };
void set_rt_keep_vp(void *dev, void *surf) {   // SetRenderTarget resets the viewport; keep the game's
    typedef HRESULT(__stdcall * VP_t)(void *, Viewport *);
    Viewport vp; bool have = SUCCEEDED(DEV_CALL(S_GETVP, VP_t, dev, &vp));
    DEV_CALL(S_SETRT, SetRT_t, dev, 0, surf);
    if (have) DEV_CALL(S_SETVP, VP_t, dev, &vp);
}

// alpha-channel factors that make the cache composite exactly; false = unsupported mode
bool alpha_factors(DWORD &srcA, DWORD &dstA) {
    if (!g_game[RS_ALPHABLEND] || g_game[RS_BLENDOP] != 1 /*ADD*/) return false;
    DWORD s = g_game[RS_SRCBLEND], d = g_game[RS_DESTBLEND];
    if (d == B_INVSRCALPHA && (s == B_SRCALPHA || s == B_ONE)) { srcA = B_ONE; dstA = B_INVSRCALPHA; return true; }  // normal
    if (d == B_ONE && (s == B_SRCALPHA || s == B_ONE)) { srcA = B_ZERO; dstA = B_ONE; return true; }                // additive
    return false;
}
bool apply_alpha_mapping(void *dev) {
    DWORD sa, da;
    if (!alpha_factors(sa, da)) return false;
    set_rs(dev, RS_SEPALPHA, 1); set_rs(dev, RS_SRCBLENDA, sa); set_rs(dev, RS_DESTBLENDA, da); set_rs(dev, RS_BLENDOPA, 1);
    return true;
}
void restore_game_alpha(void *dev) {
    set_rs(dev, RS_SEPALPHA, g_game[RS_SEPALPHA]); set_rs(dev, RS_SRCBLENDA, g_game[RS_SRCBLENDA]);
    set_rs(dev, RS_DESTBLENDA, g_game[RS_DESTBLENDA]); set_rs(dev, RS_BLENDOPA, g_game[RS_BLENDOPA]);
}

// ---- composite the cache onto the back buffer (all touched state saved and restored) -----------
void composite(void *dev) {
    typedef HRESULT(__stdcall * GetRS_t)(void *, DWORD, DWORD *);
    typedef HRESULT(__stdcall * P1_t)(void *, void *);
    typedef HRESULT(__stdcall * GetP1_t)(void *, void **);
    typedef HRESULT(__stdcall * TSS_t)(void *, DWORD, DWORD, DWORD);
    typedef HRESULT(__stdcall * GetTSS_t)(void *, DWORD, DWORD, DWORD *);
    typedef HRESULT(__stdcall * SetTex_t)(void *, DWORD, void *);
    typedef HRESULT(__stdcall * GetTex_t)(void *, DWORD, void **);
    typedef HRESULT(__stdcall * FVF_t)(void *, DWORD);
    typedef HRESULT(__stdcall * GetFVF_t)(void *, DWORD *);
    typedef HRESULT(__stdcall * SetStream_t)(void *, UINT, void *, UINT, UINT);
    typedef HRESULT(__stdcall * GetStream_t)(void *, UINT, void **, UINT *, UINT *);
    typedef HRESULT(__stdcall * DPUP_t)(void *, DWORD, UINT, const void *, UINT);
    static const DWORD rsList[] = {RS_ALPHABLEND, RS_SRCBLEND, RS_DESTBLEND, RS_BLENDOP, RS_SEPALPHA, RS_ZENABLE, RS_ZWRITE, RS_CULL,
                                   RS_SCISSOR, RS_STENCIL, RS_ALPHATEST, RS_COLORWRITE, RS_FOG, RS_LIGHTING};
    const int nrs = sizeof rsList / sizeof rsList[0];
    DWORD rs[nrs], srgb = 0;
    for (int i = 0; i < nrs; i++) DEV_CALL(S_GETRS, GetRS_t, dev, rsList[i], &rs[i]);
    DEV_CALL(S_GETRS, GetRS_t, dev, RS_SRGBWRITE, &srgb);
    void *vs = nullptr, *ps = nullptr, *decl = nullptr, *tex0 = nullptr, *vb = nullptr, *ib = nullptr; DWORD fvf = 0; UINT vbOff = 0, vbStride = 0;
    DEV_CALL(S_GETVS, GetP1_t, dev, &vs); DEV_CALL(S_GETPS, GetP1_t, dev, &ps); DEV_CALL(S_GETDECL, GetP1_t, dev, &decl);
    DEV_CALL(S_GETFVF, GetFVF_t, dev, &fvf); DEV_CALL(S_GETTEX, GetTex_t, dev, 0, &tex0);
    DEV_CALL(S_GETSTREAM, GetStream_t, dev, 0, &vb, &vbOff, &vbStride); DEV_CALL(S_GETIDX, GetP1_t, dev, &ib);
    static const DWORD tssList[][2] = {{0, 1 /*COLOROP*/}, {0, 2 /*COLORARG1*/}, {0, 4 /*ALPHAOP*/}, {0, 5 /*ALPHAARG1*/}, {1, 1}, {1, 4}};
    DWORD tss[6];
    for (int i = 0; i < 6; i++) DEV_CALL(S_GETTSS, GetTSS_t, dev, tssList[i][0], tssList[i][1], &tss[i]);
    static const DWORD ssList[] = {5 /*MAGFILTER*/, 6 /*MINFILTER*/, 7 /*MIPFILTER*/, 1 /*ADDRESSU*/, 2 /*ADDRESSV*/, 11 /*SRGBTEXTURE*/};
    DWORD ss[6];
    for (int i = 0; i < 6; i++) DEV_CALL(S_GETSS, GetTSS_t, dev, 0, ssList[i], &ss[i]);

    // draw: fixed function, pre-transformed quad, premultiplied "over"
    DEV_CALL(S_SETVS, P1_t, dev, nullptr); DEV_CALL(S_SETPS, P1_t, dev, nullptr);
    DEV_CALL(S_SETFVF, FVF_t, dev, 0x104 /*XYZRHW|TEX1*/);
    DEV_CALL(S_SETTEX, SetTex_t, dev, 0, g_tex);
    DEV_CALL(S_SETTSS, TSS_t, dev, 0, 1, 2); DEV_CALL(S_SETTSS, TSS_t, dev, 0, 2, 2); DEV_CALL(S_SETTSS, TSS_t, dev, 0, 4, 2); DEV_CALL(S_SETTSS, TSS_t, dev, 0, 5, 2);
    DEV_CALL(S_SETTSS, TSS_t, dev, 1, 1, 1); DEV_CALL(S_SETTSS, TSS_t, dev, 1, 4, 1);
    DEV_CALL(S_SETSS, TSS_t, dev, 0, 5, 1); DEV_CALL(S_SETSS, TSS_t, dev, 0, 6, 1); DEV_CALL(S_SETSS, TSS_t, dev, 0, 7, 0);
    DEV_CALL(S_SETSS, TSS_t, dev, 0, 1, 3); DEV_CALL(S_SETSS, TSS_t, dev, 0, 2, 3); DEV_CALL(S_SETSS, TSS_t, dev, 0, 11, srgb);
    set_rs(dev, RS_ALPHABLEND, 1); set_rs(dev, RS_SRCBLEND, B_ONE); set_rs(dev, RS_DESTBLEND, B_INVSRCALPHA); set_rs(dev, RS_BLENDOP, 1);
    set_rs(dev, RS_SEPALPHA, 0); set_rs(dev, RS_ZENABLE, 0); set_rs(dev, RS_ZWRITE, 0); set_rs(dev, RS_CULL, 1);
    set_rs(dev, RS_SCISSOR, 0); set_rs(dev, RS_STENCIL, 0); set_rs(dev, RS_ALPHATEST, 0); set_rs(dev, RS_COLORWRITE, 0xf);
    set_rs(dev, RS_FOG, 0); set_rs(dev, RS_LIGHTING, 0);
    const float w = (float)g_w, h = (float)g_h;
    const float q[4][6] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {w - 0.5f, -0.5f, 0, 1, 1, 0}, {-0.5f, h - 0.5f, 0, 1, 0, 1}, {w - 0.5f, h - 0.5f, 0, 1, 1, 1}};
    DEV_CALL(S_DPUP, DPUP_t, dev, 5 /*TRIANGLESTRIP*/, 2, q, 24);

    // restore
    for (int i = 0; i < 6; i++) DEV_CALL(S_SETSS, TSS_t, dev, 0, ssList[i], ss[i]);
    for (int i = 0; i < 6; i++) DEV_CALL(S_SETTSS, TSS_t, dev, tssList[i][0], tssList[i][1], tss[i]);
    for (int i = 0; i < nrs; i++) set_rs(dev, rsList[i], rs[i]);
    DEV_CALL(S_SETTEX, SetTex_t, dev, 0, tex0);
    if (decl) DEV_CALL(S_SETDECL, P1_t, dev, decl); else DEV_CALL(S_SETFVF, FVF_t, dev, fvf);
    DEV_CALL(S_SETVS, P1_t, dev, vs); DEV_CALL(S_SETPS, P1_t, dev, ps);
    DEV_CALL(S_SETSTREAM, SetStream_t, dev, 0, vb, vbOff, vbStride); DEV_CALL(S_SETIDX, P1_t, dev, ib);
    void *refs[] = {vs, ps, decl, tex0, vb, ib};   // Get* calls AddRef'd these
    for (void *r : refs) if (r) (*(Release_t *)(*(void ***)r + 2))(r);
}

// ---- HUD segment begin / end -----------------------------------------------------------------
int g_deviceOk = -1;   // -1 unknown, 0 pure device (Get* unavailable -> can't restore state), 1 ok
bool device_ok(void *dev) {
    if (g_deviceOk < 0) {
        struct { UINT adapter; DWORD type; HWND focus; DWORD behavior; } cp = {};
        typedef HRESULT(__stdcall * GetCP_t)(void *, void *);
        g_deviceOk = SUCCEEDED((*(GetCP_t *)(*(void ***)dev + 9))(dev, &cp)) && !(cp.behavior & 0x10 /*PUREDEVICE*/);
        if (!g_deviceOk) logf("uicache: pure Direct3D device - disabled");
    }
    return g_deviceOk == 1;
}

void begin_ui(void *dev) {
    g_uiSeen = true;
    const double t = now();
    if (g_hudDone || !device_ok(dev)) { g_mode = M_DIRECT; return; }
    if (!g_on || t < g_pauseUntil || !ensure_cache(dev)) { g_mode = M_DIRECT; return; }
    if (g_cacheValid && t - g_lastRefresh < g_refreshMs) { g_mode = M_SKIP; return; }
    // refresh: draw the HUD into our texture
    DWORD sa, da;
    if (!alpha_factors(sa, da)) { g_mode = M_DIRECT; return; }
    set_rt_keep_vp(dev, g_surf);
    typedef HRESULT(__stdcall * GetRS_t)(void *, DWORD, DWORD *);
    DWORD sc = 0; DEV_CALL(S_GETRS, GetRS_t, dev, RS_SCISSOR, &sc);
    set_rs(dev, RS_SCISSOR, 0);
    typedef HRESULT(__stdcall * Clear_t)(void *, DWORD, const void *, DWORD, DWORD, float, DWORD);
    DEV_CALL(S_CLEAR, Clear_t, dev, 0, nullptr, 1 /*TARGET*/, 0, 1.0f, 0);
    set_rs(dev, RS_SCISSOR, sc);
    apply_alpha_mapping(dev);
    g_mode = M_REDIRECT;
    // keep the average rate exact: next refresh is one period after the scheduled one, unless we lag
    g_lastRefresh = t - g_lastRefresh < 2 * g_refreshMs ? g_lastRefresh + g_refreshMs : t;
}
void end_ui(void *dev) {   // called with the HUD's back buffer still bound (or our texture while redirecting)
    if (!g_uiSeen) return;
    if (g_mode == M_REDIRECT) {
        restore_game_alpha(dev);
        set_rt_keep_vp(dev, g_bb);
        g_cacheValid = true;
        InterlockedIncrement(&g_refreshes);
        composite(dev);
    } else if (g_mode == M_SKIP) {
        InterlockedIncrement(&g_reuses);
        composite(dev);
    }
    if (g_mode != M_DIRECT) g_hudDone = true;
    g_mode = M_NONE; g_uiSeen = false;
}
// an unsupported blend mode showed up while redirecting: put what we have on screen and draw the
// rest of the HUD directly; pause caching for a while
void fall_back(void *dev) {
    restore_game_alpha(dev);
    set_rt_keep_vp(dev, g_bb);
    composite(dev);
    g_cacheValid = false; g_mode = M_DIRECT; g_pauseUntil = now() + 5000;
    InterlockedIncrement(&g_fallbacks);
}

// ---- hooks -----------------------------------------------------------------------------------
HRESULT __stdcall hSetRT(void *d, DWORD i, void *s) {
    if (i == 0) {
        if (g_mode != M_NONE) end_ui(d);
        g_curRt = s;
        if (g_seg < kMaxSeg - 1) { g_seg++; g_segRt[g_seg] = s; g_segDraws[g_seg] = 0; }
    }
    return O(S_SETRT, SetRT_t)(d, i, s);
}
// while redirecting, the game must still see its back buffer as render target 0
HRESULT __stdcall hGetRT(void *d, DWORD i, void **s) {
    if (i == 0 && g_mode == M_REDIRECT && s) { (*(ULONG(__stdcall **)(void *))(*(void ***)g_bb + 1))(g_bb); *s = g_bb; return S_OK; }
    return O(S_GETRT, HRESULT(__stdcall *)(void *, DWORD, void **))(d, i, s);
}
HRESULT __stdcall hSetVS(void *d, void *p) { g_curVs = p; return O(S_SETVS, HRESULT(__stdcall *)(void *, void *))(d, p); }
HRESULT __stdcall hSetRS(void *d, DWORD s, DWORD v) {
    if (s < 256) g_game[s] = v;
    if (g_mode == M_REDIRECT) {
        if (s == RS_SEPALPHA || s == RS_SRCBLENDA || s == RS_DESTBLENDA || s == RS_BLENDOPA) return S_OK;   // ours while redirecting
        HRESULT hr = O(S_SETRS, SetRS_t)(d, s, v);
        if (s == RS_ALPHABLEND || s == RS_SRCBLEND || s == RS_DESTBLEND || s == RS_BLENDOP) apply_alpha_mapping(d);   // re-evaluated at the next draw
        return hr;
    }
    return O(S_SETRS, SetRS_t)(d, s, v);
}
// returns true if the draw must not be sent
bool before_draw(void *d) {
    if (g_seg >= 0 && g_seg < kMaxSeg) g_segDraws[g_seg]++;
    if (!learned()) { note_vs_use(); return false; }
    if (!is_ui_draw()) {
        // something else drawn onto the back buffer while the HUD is cached: finish the cached part
        // first so the order stays right; HUD draws after it in this frame go direct (every frame alike)
        if (g_curRt == g_bb && (g_mode == M_REDIRECT || g_mode == M_SKIP)) { InterlockedIncrement(&g_foreign); end_ui(d); }
        return false;
    }
    if (g_mode == M_NONE) begin_ui(d);
    if (g_mode == M_SKIP) { InterlockedIncrement(&g_dropped); return true; }
    if (g_mode == M_REDIRECT) { DWORD sa, da; if (!alpha_factors(sa, da)) fall_back(d); }
    return false;
}
HRESULT __stdcall hDP(void *d, DWORD t, UINT st, UINT pc) { if (before_draw(d)) return S_OK; return O(S_DP, HRESULT(__stdcall *)(void *, DWORD, UINT, UINT))(d, t, st, pc); }
HRESULT __stdcall hDIP(void *d, DWORD t, INT b, UINT mi, UINT nv, UINT si, UINT pc) { if (before_draw(d)) return S_OK; return O(S_DIP, HRESULT(__stdcall *)(void *, DWORD, INT, UINT, UINT, UINT, UINT))(d, t, b, mi, nv, si, pc); }
HRESULT __stdcall hDPUP(void *d, DWORD t, UINT pc, const void *v, UINT s) { if (before_draw(d)) return S_OK; return O(S_DPUP, HRESULT(__stdcall *)(void *, DWORD, UINT, const void *, UINT))(d, t, pc, v, s); }
HRESULT __stdcall hDIPUP(void *d, DWORD t, UINT mi, UINT nv, UINT pc, const void *i, DWORD f, const void *v, UINT s) { if (before_draw(d)) return S_OK; return O(S_DIPUP, HRESULT(__stdcall *)(void *, DWORD, UINT, UINT, UINT, const void *, DWORD, const void *, UINT))(d, t, mi, nv, pc, i, f, v, s); }
HRESULT __stdcall hPresent(void *d, const RECT *a, const RECT *b, HWND w, const void *r) {
    if (g_mode != M_NONE) end_ui(d);
    if (!learned()) learn_at_present();
    g_seg = -1; g_nvsSeg = 0; g_nvsMulti = 0; g_hudDone = false;
    return O(S_PRESENT, HRESULT(__stdcall *)(void *, const RECT *, const RECT *, HWND, const void *))(d, a, b, w, r);
}
HRESULT __stdcall hReset(void *d, void *pp) {
    release_cache();                  // DEFAULT-pool textures must be gone before Reset
    g_stable = 0; g_mode = M_NONE; g_uiSeen = false; g_hudDone = false;
    return O(S_RESET, HRESULT(__stdcall *)(void *, void *))(d, pp);
}

void hook(int slot, void *fn) { g_orig[slot] = g_vt[slot]; vtable_swap_slot(g_vt, slot, fn); }
void fill_orig(int slot) { g_orig[slot] = g_vt[slot]; }

} // namespace

PatchResult uicache_install() {
    void **vt = statefilter_vtable();
    if (!vt) return kPatchNotReady;   // needs the device found by statefilter (DX9 only)
    QueryPerformanceFrequency(&g_qpf);
    {
        wchar_t p[MAX_PATH]; self_path(p, L"uicache_hz.value");
        if (FILE *f = _wfopen(p, L"r")) { double hz; if (fscanf(f, "%lf", &hz) == 1 && hz >= 10 && hz <= 240) g_refreshMs = 1000.0 / hz; fclose(f); }
    }
    g_vt = vt;
    // methods we only call (not hook): take whatever is in the table now (statefilter's or d3d9's)
    const int calls[] = {S_CREATETEX, S_GETVP, S_SETVP, S_CLEAR, S_GETRS, S_GETTEX, S_SETTEX, S_GETTSS, S_SETTSS, S_GETSS, S_SETSS,
                         S_SETDECL, S_GETDECL, S_SETFVF, S_GETFVF, S_GETVS, S_SETSTREAM, S_GETSTREAM, S_SETIDX, S_GETIDX, S_SETPS, S_GETPS};
    for (int s : calls) fill_orig(s);
    hook(S_RESET, (void *)hReset); hook(S_PRESENT, (void *)hPresent); hook(S_SETRT, (void *)hSetRT); hook(S_GETRT, (void *)hGetRT);
    hook(S_SETRS, (void *)hSetRS); hook(S_SETVS, (void *)hSetVS);
    hook(S_DP, (void *)hDP); hook(S_DIP, (void *)hDIP); hook(S_DPUP, (void *)hDPUP); hook(S_DIPUP, (void *)hDIPUP);
    logf("uicache: refresh rate %.0f per second", 1000.0 / g_refreshMs);
    return kPatchApplied;
}
bool uicache_enable(bool on) { g_on = on; return true; }
bool uicache_enabled() { return g_on != 0; }
void uicache_stats(LONG *refreshes, LONG *reuses, LONG *dropped, LONG *fallbacks, LONG *foreign) { *refreshes = g_refreshes; *reuses = g_reuses; *dropped = g_dropped; *fallbacks = g_fallbacks; *foreign = g_foreign; }
#endif
