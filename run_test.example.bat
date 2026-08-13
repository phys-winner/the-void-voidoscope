@echo off
setlocal

set "GAME_DIR=C:\Program Files (x86)\Steam\steamapps\common\The Void\bin\win32"
set "INJECTOR=C:\Path\to\inject_dll.exe"
set "DLL=%~dp0build\voidoscope.dll"

if not exist "%GAME_DIR%\Game.exe" (
    echo Error: Game.exe not found in "%GAME_DIR%"
    exit /b 1
)

if not exist "%INJECTOR%" (
    echo Error: injector not found at "%INJECTOR%"
    exit /b 1
)

if not exist "%DLL%" (
    echo Error: build\voidoscope.dll not found. Run build.bat first.
    exit /b 1
)

pushd "%GAME_DIR%"
"%INJECTOR%" "%DLL%" Game.exe
set "EXIT_CODE=%ERRORLEVEL%"
popd

endlocal & exit /b %EXIT_CODE%
