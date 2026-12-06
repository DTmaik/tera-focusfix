// d3dhost.exe - test target for d3dcount: a D3D9 window that draws 3 triangles per frame for ~40 s.
// The device pointer is kept in a global inside a heap object, like UE3 does.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>
#pragma comment(lib, "d3d9.lib")
#pragma comment(lib, "user32.lib")

typedef struct { int pad[3]; IDirect3DDevice9 *dev; } Rhi;   // device one level deep, at +0xC
Rhi *g_rhi;

int main(void) {
    HWND w = CreateWindowExW(0, L"STATIC", L"d3dhost", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 320, 240, 0, 0, 0, 0);
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp = {0};
    struct { float x, y, z, rhw; DWORD c; } v[3] = {{50, 50, 0, 1, 0xffff0000}, {250, 50, 0, 1, 0xff00ff00}, {150, 200, 0, 1, 0xff0000ff}};
    DWORD t0 = GetTickCount();
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = w;
    g_rhi = (Rhi *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Rhi));
    if (FAILED(d3d->lpVtbl->CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &g_rhi->dev))) return 1;
    while (GetTickCount() - t0 < 40000) {
        MSG m; IDirect3DDevice9 *d = g_rhi->dev; int i;
        while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        d->lpVtbl->Clear(d, 0, 0, D3DCLEAR_TARGET, 0xff202020, 1, 0);
        d->lpVtbl->BeginScene(d);
        d->lpVtbl->SetFVF(d, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        for (i = 0; i < 3; i++) { d->lpVtbl->SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE); d->lpVtbl->DrawPrimitiveUP(d, D3DPT_TRIANGLELIST, 1, v, sizeof v[0]); }
        d->lpVtbl->EndScene(d);
        d->lpVtbl->Present(d, 0, 0, 0, 0);
        Sleep(10);
    }
    return 0;
}
