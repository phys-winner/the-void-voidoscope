#include "MinHook.h"
#include "d3d9_hook.h"
#include "imgui.h"
#include "imgui_impl_dx9.h"
#include "imgui_impl_win32.h"
#include "void_esp.h"
#include <cstdio>
#include <windows.h>

// Typedefs
typedef long(__stdcall *EndSceneFn)(IDirect3DDevice9 *device);
EndSceneFn oEndScene = nullptr;

typedef BOOL(WINAPI *SetCursorPosFn)(int x, int y);
SetCursorPosFn oSetCursorPos = nullptr;

typedef HRESULT(__stdcall *ResetFn)(IDirect3DDevice9 *device,
                                    D3DPRESENT_PARAMETERS *pp);
ResetFn oReset = nullptr;

// Global State
bool g_Initialized = false;
bool g_ShowMenu = true;
bool g_BlockInput = false;
bool g_ESP = true;
bool g_ShowAll = false;           // show every actor class, not just gameplay
bool g_Interactive = false;       // show only Color sources + creatures
bool g_Skeleton = true;           // bone-line overlay on creatures
volatile bool g_Unload = false;   // unload requested (END key / button)
bool g_Cleaned = false;           // render-thread teardown done once
HMODULE g_hModule = NULL;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd,
                                                             UINT msg,
                                                             WPARAM wParam,
                                                             LPARAM lParam);

WNDPROC oWndProc;
HWND window = NULL;
IDirect3DDevice9 *g_pDevice = nullptr; // device ImGui is currently bound to

// Submitting draw data can fault if the device was reset/recreated between
// frames; the ImGui frame is already complete here, so swallowing the fault
// skips one on-screen frame instead of taking down the game.
static void SafeRenderDrawData() {
  __try {
    ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

BOOL WINAPI Hooked_SetCursorPos(int x, int y) {
  if (g_ShowMenu && g_BlockInput)
    return TRUE;
  return oSetCursorPos(x, y);
}

LRESULT __stdcall WndProc(const HWND hWnd, UINT uMsg, WPARAM wParam,
                          LPARAM lParam) {
  if (uMsg == WM_KEYDOWN && wParam == VK_INSERT)
    g_ShowMenu = !g_ShowMenu;
  if (uMsg == WM_KEYDOWN && wParam == VK_END)
    g_Unload = true;

  if (g_ShowMenu) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, uMsg, wParam, lParam))
      return true;

    if (g_BlockInput) {
      switch (uMsg) {
      case WM_LBUTTONDOWN:
      case WM_LBUTTONUP:
      case WM_LBUTTONDBLCLK:
      case WM_RBUTTONDOWN:
      case WM_RBUTTONUP:
      case WM_RBUTTONDBLCLK:
      case WM_MBUTTONDOWN:
      case WM_MBUTTONUP:
      case WM_MBUTTONDBLCLK:
      case WM_MOUSEMOVE:
      case WM_MOUSEWHEEL:
      case WM_MOUSEHWHEEL:
      case WM_KEYDOWN:
      case WM_KEYUP:
      case WM_SYSKEYDOWN:
      case WM_SYSKEYUP:
        return true;
      }
    }
  }

  return CallWindowProc(oWndProc, hWnd, uMsg, wParam, lParam);
}

// The game resets the D3D device on resolution / level changes; ImGui's DX9
// backend must drop its D3DPOOL_DEFAULT objects before the reset and recreate
// them after, or the next frame renders on freed resources and crashes.
HRESULT __stdcall Hooked_Reset(IDirect3DDevice9 *device,
                               D3DPRESENT_PARAMETERS *pp) {
  if (g_Initialized)
    ImGui_ImplDX9_InvalidateDeviceObjects();
  HRESULT hr = oReset(device, pp);
  if (g_Initialized && SUCCEEDED(hr))
    ImGui_ImplDX9_CreateDeviceObjects();
  return hr;
}

long __stdcall Hooked_EndScene(IDirect3DDevice9 *device) {
  // Unload path: tear down render-thread-owned state once, then keep passing
  // frames through to the original until MainThread frees the module.
  if (g_Unload) {
    if (!g_Cleaned) {
      tv::RemovePlayerHook(); // restore the game vtable before we free
      if (g_Initialized) {
        if (window)
          SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)oWndProc);
        ImGui_ImplDX9_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g_Initialized = false;
      }
      g_Cleaned = true; // signal MainThread it may remove hooks + FreeLibrary
    }
    return oEndScene(device);
  }

  // While the device is lost / awaiting reset (level load, alt-tab, resize),
  // don't init or render ImGui -- touching its device objects then crashes.
  if (device->TestCooperativeLevel() != D3D_OK)
    return oEndScene(device);

  // Level changes can recreate the D3D device (a Reset keeps the same pointer;
  // a full teardown gives a new one). If it changed, drop the ImGui context --
  // its old D3DPOOL objects die with the old device, so don't Shutdown through
  // that dead device -- and rebuild on the new one below.
  if (g_Initialized && device != g_pDevice) {
    ImGui::DestroyContext();
    g_Initialized = false;
  }

  if (!g_Initialized) {
    D3DDEVICE_CREATION_PARAMETERS parameters;
    device->GetCreationParameters(&parameters);
    HWND hwnd = parameters.hFocusWindow;
    if (hwnd) {
      // Re-subclass only when the window actually changed; re-subclassing the
      // same window would set oWndProc to ourselves -> infinite recursion.
      if (hwnd != window) {
        if (window)
          SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)oWndProc);
        window = hwnd;
        oWndProc =
            (WNDPROC)SetWindowLongPtr(window, GWLP_WNDPROC, (LONG_PTR)WndProc);
      }
      ImGui::CreateContext();
      ImGuiIO &io = ImGui::GetIO();
      io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
      ImGui_ImplWin32_Init(window);
      ImGui_ImplDX9_Init(device);
      g_pDevice = device;
      g_Initialized = true;
    }
  }

  if (g_Initialized) {
    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    ImGuiIO &io = ImGui::GetIO();
    io.MouseDrawCursor = g_ShowMenu;

    // ESP straight from game memory (actor graph + camera).
    if (g_ESP)
      tv::RenderEsp(ImGui::GetForegroundDrawList(), io.DisplaySize.x,
                    io.DisplaySize.y, g_ShowAll, g_Interactive, g_Skeleton);

    if (g_ShowMenu) {
      ImVec2 center = ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
      ImGui::SetNextWindowPos(center, ImGuiCond_Once, ImVec2(0.5f, 0.5f));
      ImGui::SetNextWindowSize(ImVec2(360, 0), ImGuiCond_Once);

      ImGui::Begin("Voidoscope - The Void ESP", &g_ShowMenu);
      ImGui::Text("INSERT: hide menu   END: unload");
      ImGui::Separator();
      ImGui::Checkbox("ESP (read from memory)", &g_ESP);
      ImGui::Checkbox("Interactive only (Color + creatures)", &g_Interactive);
      ImGui::Checkbox("Show all actor classes", &g_ShowAll);
      ImGui::Checkbox("Skeleton on creatures", &g_Skeleton);
      ImGui::Checkbox("Block Game Input", &g_BlockInput);
      ImGui::Separator();

      const tv::Diag &d = tv::g_diag;
      ImGui::Text("player: %s", d.playerOk ? "found" : "NOT FOUND");
      ImGui::Text("camera: %s", d.camOk ? "ok" : "unavailable");
      ImGui::Text("actors: %d   drawn: %d   skeletons: %d", d.actors, d.drawn,
                  d.skels);
      if (d.camOk)
        ImGui::Text("eye: %.2f  %.2f  %.2f", d.eye[0], d.eye[1], d.eye[2]);
      ImGui::Separator();
      ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.47f, 1.0f), "green");
      ImGui::SameLine(); ImGui::Text("sprout/tree ");
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.27f, 0.86f, 0.86f, 1.0f), "cyan");
      ImGui::SameLine(); ImGui::Text("source ");
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(1.0f, 0.63f, 0.1f, 1.0f), "gold");
      ImGui::SameLine(); ImGui::Text("lymph/heart");
      ImGui::TextColored(ImVec4(1.0f, 0.2f, 0.2f, 1.0f), "red");
      ImGui::SameLine(); ImGui::Text("enemy ");
      ImGui::SameLine();
      ImGui::TextColored(ImVec4(0.82f, 0.35f, 1.0f, 1.0f), "purple");
      ImGui::SameLine(); ImGui::Text("secret");

      if (ImGui::Button("Unload DLL (END)"))
        g_Unload = true;
      ImGui::End();
    }

    ImGui::EndFrame();
    ImGui::Render();
    SafeRenderDrawData();
  }
  return oEndScene(device);
}

DWORD WINAPI MainThread(LPVOID lpReserved) {
  g_hModule = (HMODULE)lpReserved;

  void *pEndScene = GetD3D9VTableFunction(42);
  if (!pEndScene)
    return 1;
  void *pReset = GetD3D9VTableFunction(16); // IDirect3DDevice9::Reset

  MH_Initialize();
  MH_CreateHook(pEndScene, (LPVOID)&Hooked_EndScene,
                reinterpret_cast<void **>(&oEndScene));
  MH_CreateHook((LPVOID)&SetCursorPos, (LPVOID)Hooked_SetCursorPos,
                reinterpret_cast<LPVOID *>(&oSetCursorPos));
  if (pReset)
    MH_CreateHook(pReset, (LPVOID)&Hooked_Reset,
                  reinterpret_cast<void **>(&oReset));
  MH_EnableHook(MH_ALL_HOOKS);

  // Console for live visibility. Close button disabled: closing an AllocConsole
  // window can terminate the host game, so unload only via END / button.
  AllocConsole();
  freopen("CONOUT$", "w", stdout);
  SetConsoleTitleA("Voidoscope - The Void ESP debug");
  HWND cw = GetConsoleWindow();
  if (cw) {
    HMENU sm = GetSystemMenu(cw, FALSE);
    if (sm)
      DeleteMenu(sm, SC_CLOSE, MF_BYCOMMAND);
  }
  printf("[voidoscope] memory ESP active. INSERT=menu, END=unload.\n");

  while (!g_Cleaned)
    Sleep(50);

  Sleep(100); // let any in-flight Hooked_EndScene call return first
  MH_DisableHook(MH_ALL_HOOKS);
  MH_Uninitialize();
  FreeConsole();
  Sleep(50);

  FreeLibraryAndExitThread(g_hModule, 0);
  return 0;
}

BOOL WINAPI DllMain(HMODULE hModule, DWORD dwReason, LPVOID lpReserved) {
  if (dwReason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(hModule);
    CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)MainThread, hModule, 0,
                 nullptr);
  }
  return TRUE;
}
