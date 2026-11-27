@echo off
rem DiskBenchBox bauen: build\bin\DiskBenchBox.exe (portabel, eine Datei) und build\test\benchcli.exe
rem Voraussetzung: Visual Studio 2026 (v18) mit C++.
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
for %%d in (build build\obj build\obj\gui build\obj\cli build\bin build\test) do if not exist %%d mkdir %%d

if not exist src\app.ico powershell -NoProfile -ExecutionPolicy Bypass -File tools\make_icon.ps1 || exit /b 1

rem /PDBALTPATH:%%_PDB%% speichert nur den Dateinamen der PDB in der EXE, keinen lokalen Pfad (Benutzername).
set "CFLAGS=/nologo /std:c++20 /O2 /EHsc /W3 /MT /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /Zc:__cplusplus /Zi"

rem ---- Pruefwerkzeug fuer das Messmodul ----
cl %CFLAGS% /Fobuild\obj\cli\ /Fdbuild\obj\cli\ /Fe"build\test\benchcli.exe" tools\benchcli.cpp src\engine.cpp ^
   /link /SUBSYSTEM:CONSOLE /MACHINE:X64 /DEBUG /PDBALTPATH:%%_PDB%% /OPT:REF /OPT:ICF /PDB:build\obj\cli\benchcli.pdb || exit /b 1

rem ---- Oberflaeche ----
if exist src\main.cpp (
   rc /nologo /fo build\obj\gui\app.res src\app.rc || exit /b 1
   cl %CFLAGS% /Fobuild\obj\gui\ /Fdbuild\obj\gui\ /Fe"build\bin\DiskBenchBox.exe" src\main.cpp src\engine.cpp src\theme.cpp build\obj\gui\app.res ^
      /link /SUBSYSTEM:WINDOWS /MACHINE:X64 /MANIFEST:NO /DEBUG /PDBALTPATH:%%_PDB%% /OPT:REF /OPT:ICF /PDB:build\obj\gui\DiskBenchBox.pdb user32.lib gdi32.lib comctl32.lib ^
      shell32.lib comdlg32.lib advapi32.lib ole32.lib uxtheme.lib dwmapi.lib shlwapi.lib uuid.lib gdiplus.lib || exit /b 1
)

echo BUILD OK: %~dp0build\bin
