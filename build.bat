@echo off
rem build de ScreenPad Controller (Win32 natif, CRT en static donc pas de runtime a installer)
rem faut Visual Studio 2022+ ou juste les Build Tools avec "Desktop development with C++" + un Windows SDK
rem vswhere trouve tout seul ou VS est installe, pas besoin de toucher au chemin
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" ( echo vswhere.exe not found, install Visual Studio or the Build Tools & exit /b 1 )
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS ( echo No Visual Studio with the C++ tools found & exit /b 1 )
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
rc /nologo /fo build\app.res app.rc || exit /b 1
cl /nologo /std:c++17 /O2 /MT /EHsc /W3 /utf-8 /DUNICODE /D_UNICODE main.cpp build\app.res ^
   /Fo:build\ /Fe:build\ScreenPadController.exe ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:NO ^
   user32.lib gdi32.lib gdiplus.lib shell32.lib ole32.lib oleaut32.lib comdlg32.lib shcore.lib ^
   advapi32.lib shlwapi.lib wbemuuid.lib dwmapi.lib comctl32.lib || exit /b 1
echo BUILD OK: build\ScreenPadController.exe
