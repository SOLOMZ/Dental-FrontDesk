@echo off
rem dentasm - Windows 11 x64 build: NASM -> lld-link (ASLR, high-entropy VA, DEP, CET shadow stack,
rem no CRT, IAT limited to the 12 audited kernel32 imports) -> Authenticode via signtool when available.
setlocal
cd /d "%~dp0.."
where nasm >nul 2>&1 || set "PATH=C:\msys64\ucrt64\bin;%PATH%"

if not exist build\kernel32.lib (
  > build\kernel32.def echo LIBRARY kernel32.dll
  >> build\kernel32.def echo EXPORTS
  for %%f in (LoadLibraryA GetProcAddress CreateFileA GetFileSizeEx CreateFileMappingA MapViewOfFile UnmapViewOfFile GetStdHandle ReadFile WriteFile CloseHandle ExitProcess) do >> build\kernel32.def echo   %%f
  lld-link /lib /def:build\kernel32.def /machine:x64 /out:build\kernel32.lib || exit /b 1
)

nasm -f win64 -DWIN64 -I. -Isrc src\main.asm -o build\dentasm.obj || exit /b 1
lld-link build\dentasm.obj build\kernel32.lib /OUT:build\dentasm.exe ^
  /SUBSYSTEM:CONSOLE /ENTRY:_start /NODEFAULTLIB ^
  /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT /OPT:REF /OPT:ICF || exit /b 1

where ptxas >nul 2>&1 && (ptxas -arch=sm_86 src\kernels_sm86.ptx -o nul || exit /b 1)
where signtool >nul 2>&1 && (signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 /a build\dentasm.exe || echo warning: signtool failed, build\dentasm.exe is unsigned) || echo note: signtool not found, build\dentasm.exe is unsigned
for %%A in (build\dentasm.exe) do echo built build\dentasm.exe (%%~zA bytes)
