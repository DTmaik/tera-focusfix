// uihost.exe <dinput8.dll> <out.bmp> - test target for uicache.
// Renders a frame shaped like TERA's: world on the back buffer, an offscreen pass, then a "HUD"
// segment on the back buffer with its own vertex shader (40 alpha-blended / additive quads).
// Loads the given proxy DLL, runs ~12 s and writes the back buffer of the last frame to a BMP.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#include <d3dcommon.h>
#include <stdio.h>
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

typedef HRESULT(WINAPI *Compile_t)(const void *, SIZE_T, const char *, const void *, void *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
IDirect3DDevice9 *g_dev;   // global like UE3's RHI device

static void *compile(Compile_t c, const char *src, const char *target) {
    ID3DBlob *b = 0, *e = 0;
    if (FAILED(c(src, strlen(src), 0, 0, 0, "main", target, 0, 0, &b, &e))) { printf("compile failed: %s\n", e ? (char *)e->lpVtbl->GetBufferPointer(e) : "?"); exit(2); }
    return b;
}
typedef struct { float x, y, z; DWORD c; } V;
static void quad(float x0, float y0, float x1, float y1, DWORD c) {
    V v[4] = {{x0, y0, 0, c}, {x1, y0, 0, c}, {x0, y1, 0, c}, {x1, y1, 0, c}};
    g_dev->lpVtbl->DrawPrimitiveUP(g_dev, D3DPT_TRIANGLESTRIP, 2, v, sizeof(V));
}
static void save_bmp(IDirect3DDevice9 *d, IDirect3DSurface9 *bb, const char *path, UINT w, UINT h) {
    IDirect3DSurface9 *sys; D3DLOCKED_RECT lr; FILE *f; UINT y;
    BITMAPFILEHEADER fh = {0x4d42}; BITMAPINFOHEADER ih = {sizeof ih};
    d->lpVtbl->CreateOffscreenPlainSurface(d, w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, 0);
    if (FAILED(d->lpVtbl->GetRenderTargetData(d, bb, sys))) { printf("GetRenderTargetData failed\n"); return; }
    sys->lpVtbl->LockRect(sys, &lr, 0, D3DLOCK_READONLY);
    ih.biWidth = w; ih.biHeight = -(LONG)h; ih.biPlanes = 1; ih.biBitCount = 32;
    fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + w * h * 4;
    f = fopen(path, "wb"); fwrite(&fh, sizeof fh, 1, f); fwrite(&ih, sizeof ih, 1, f);
    for (y = 0; y < h; y++) fwrite((BYTE *)lr.pBits + y * lr.Pitch, 4, w, f);
    fclose(f); sys->lpVtbl->UnlockRect(sys); sys->lpVtbl->Release(sys);
}

// marker: tells the DLL that this is a test program, so it runs its performance patches here too
__declspec(dllexport) int focusfix_test_host = 1;

int wmain(int argc, wchar_t **argv) {
    const UINT W = 640, H = 360;
    HWND w; IDirect3D9 *d3d; D3DPRESENT_PARAMETERS pp = {0}; IDirect3DDevice9 *d;
    IDirect3DSurface9 *bb, *offS; IDirect3DTexture9 *off;
    IDirect3DVertexShader9 *vsWorld, *vsUi; IDirect3DPixelShader9 *ps;
    Compile_t compileFn; ID3DBlob *b; DWORD t0, frames = 0; char out[MAX_PATH];
    if (argc < 3) { printf("usage: uihost <dinput8.dll> <out.bmp>\n"); return 1; }
    WideCharToMultiByte(CP_ACP, 0, argv[2], -1, out, MAX_PATH, 0, 0);
    w = CreateWindowExW(0, L"STATIC", L"uihost", WS_POPUP | WS_VISIBLE, 100, 100, W, H, 0, 0, 0, 0);
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = w; pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    if (FAILED(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &g_dev))) return 1;
    d = g_dev;
    compileFn = (Compile_t)GetProcAddress(LoadLibraryW(L"d3dcompiler_47.dll"), "D3DCompile");
    b = compile(compileFn, "float4 main(float4 p:POSITION, float4 c:COLOR0, out float4 oc:COLOR0):POSITION{oc=c;return p;}", "vs_3_0");
    d->lpVtbl->CreateVertexShader(d, b->lpVtbl->GetBufferPointer(b), &vsWorld);
    b = compile(compileFn, "float4 main(float4 p:POSITION, float4 c:COLOR0, out float4 oc:COLOR0):POSITION{oc=c.bgra;return float4(p.xy,0,1);}", "vs_3_0");
    d->lpVtbl->CreateVertexShader(d, b->lpVtbl->GetBufferPointer(b), &vsUi);
    b = compile(compileFn, "float4 main(float4 c:COLOR0):COLOR{return c;}", "ps_3_0");
    d->lpVtbl->CreatePixelShader(d, b->lpVtbl->GetBufferPointer(b), &ps);
    d->lpVtbl->GetBackBuffer(d, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    d->lpVtbl->CreateTexture(d, 256, 256, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &off, 0);
    off->lpVtbl->GetSurfaceLevel(off, 0, &offS);

    if (!LoadLibraryW(argv[1])) { printf("LoadLibrary failed %lu\n", GetLastError()); return 1; }
    t0 = GetTickCount();
    for (;;) {
        MSG m; int i; BOOL last = GetTickCount() - t0 > 12000;
        while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        d->lpVtbl->BeginScene(d);
        d->lpVtbl->SetFVF(d, D3DFVF_XYZ | D3DFVF_DIFFUSE);
        d->lpVtbl->SetPixelShader(d, ps);
        d->lpVtbl->SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE);
        d->lpVtbl->SetRenderState(d, D3DRS_ZENABLE, FALSE);
        d->lpVtbl->SetRenderState(d, D3DRS_LIGHTING, FALSE);
        // world
        d->lpVtbl->SetRenderTarget(d, 0, bb);
        d->lpVtbl->Clear(d, 0, 0, D3DCLEAR_TARGET, 0xff304050, 1, 0);
        d->lpVtbl->SetVertexShader(d, vsWorld);
        d->lpVtbl->SetRenderState(d, D3DRS_ALPHABLENDENABLE, FALSE);
        quad(-0.9f, -0.9f, 0.2f, 0.6f, 0xff20a040);
        quad(-0.2f, -0.5f, 0.9f, 0.9f, 0xffc08020);
        // offscreen pass (vsWorld is used here too, so it is not "HUD")
        d->lpVtbl->SetRenderTarget(d, 0, offS);
        quad(-1, -1, 1, 1, 0xff000000);
        // HUD segment: own vertex shader, normal + additive blending, 40 draws
        d->lpVtbl->SetRenderTarget(d, 0, bb);
        d->lpVtbl->SetVertexShader(d, vsUi);
        d->lpVtbl->SetRenderState(d, D3DRS_ALPHABLENDENABLE, TRUE);
        d->lpVtbl->SetRenderState(d, D3DRS_BLENDOP, D3DBLENDOP_ADD);
        for (i = 0; i < 40; i++) {
            float x = -0.95f + (i % 10) * 0.19f, y = -0.9f + (i / 10) * 0.45f;
            BOOL add = (i % 7) == 3;
            DWORD a = 0x30 + (i * 37) % 0xc0, col = (a << 24) | ((i * 53) & 0xff) << 16 | ((i * 91) & 0xff) << 8 | ((i * 29) & 0xff);
            d->lpVtbl->SetRenderState(d, D3DRS_SRCBLEND, (i % 5) == 1 ? D3DBLEND_ONE : D3DBLEND_SRCALPHA);
            d->lpVtbl->SetRenderState(d, D3DRS_DESTBLEND, add ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
            if ((i % 5) == 1) col = (a << 24) | ((((col >> 16) & 0xff) * a / 255) << 16) | ((((col >> 8) & 0xff) * a / 255) << 8) | ((col & 0xff) * a / 255);
            quad(x, y, x + 0.3f, y + 0.6f, col);
        }
        d->lpVtbl->SetRenderState(d, D3DRS_ALPHABLENDENABLE, FALSE);
        d->lpVtbl->SetRenderTarget(d, 0, bb);   // like the game switching targets after the HUD
        d->lpVtbl->EndScene(d);
        if (last) { save_bmp(d, bb, out, W, H); printf("%lu frames\n", frames); break; }
        d->lpVtbl->Present(d, 0, 0, 0, 0);
        frames++;
    }
    return 0;
}
