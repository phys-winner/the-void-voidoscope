#include "d3d9_hook.h"
#include <cstring>

// Helper: Create a dummy window for device creation
HWND GetProcessWindow() {
  WNDCLASSEX wc = {sizeof(WNDCLASSEX)};
  wc.lpfnWndProc = DefWindowProc;
  wc.lpszClassName = TEXT("DummyWindow");
  RegisterClassEx(&wc);
  return CreateWindow(wc.lpszClassName, TEXT("Dummy Window"), 0, 0, 0, 0, 0, 0,
                      0, wc.hInstance, 0);
}

void *GetD3D9VTableFunction(int index) {
  // The device vtable is identical for any HAL device, so create one throwaway
  // device once and cache its copied vtable for all callers.
  static void *vtable[128] = {};
  static bool loaded = false;
  if (!loaded) {
    IDirect3D9 *d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d)
      return nullptr;

    D3DPRESENT_PARAMETERS d3dpp = {};
    d3dpp.Windowed = TRUE;
    d3dpp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    d3dpp.hDeviceWindow = GetProcessWindow();

    IDirect3DDevice9 *device = nullptr;
    HRESULT hr = d3d->CreateDevice(
        D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, d3dpp.hDeviceWindow,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING, &d3dpp, &device);

    if (FAILED(hr) || !device) {
      d3d->Release();
      return nullptr;
    }

    memcpy(vtable, *reinterpret_cast<void ***>(device), sizeof(vtable));
    loaded = true;
    device->Release();
    d3d->Release();
  }
  return (index >= 0 && index < 128) ? vtable[index] : nullptr;
}
