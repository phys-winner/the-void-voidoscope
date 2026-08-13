@echo off
setlocal
pushd "%~dp0"

set "VS_DEV_CMD=C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat"
set "EXIT_CODE=0"

if not exist "%VS_DEV_CMD%" (
    echo Error: VsDevCmd.bat not found at "%VS_DEV_CMD%"
    set "EXIT_CODE=1"
    goto :done
)

call "%VS_DEV_CMD%" -arch=x86
if errorlevel 1 (
    echo Error: failed to initialize the Visual Studio x86 toolchain.
    set "EXIT_CODE=1"
    goto :done
)

if not exist "build" mkdir "build"

echo Building Voidoscope 32-bit D3D9 DLL...
cl /nologo /O2 /W4 /EHsc /MD /LD ^
    /I "deps\imgui" ^
    /I "deps\imgui\backends" ^
    /I "deps\minhook\include" ^
    /D "IMGUI_IMPL_WIN32_DISABLE_GAMEPAD" ^
    /Fo:build\ ^
    src\dllmain.cpp ^
    src\d3d9_hook.cpp ^
    deps\minhook\src\buffer.c ^
    deps\minhook\src\hook.c ^
    deps\minhook\src\trampoline.c ^
    deps\minhook\src\hde\hde32.c ^
    deps\imgui\imgui.cpp ^
    deps\imgui\imgui_draw.cpp ^
    deps\imgui\imgui_widgets.cpp ^
    deps\imgui\imgui_tables.cpp ^
    deps\imgui\backends\imgui_impl_dx9.cpp ^
    deps\imgui\backends\imgui_impl_win32.cpp ^
    /Fe:build\voidoscope.dll ^
    /link /DLL user32.lib d3d9.lib

if errorlevel 1 (
    echo Build failed.
    set "EXIT_CODE=1"
    goto :done
)

echo Build successful. Output: build\voidoscope.dll

:done
popd
endlocal & exit /b %EXIT_CODE%
