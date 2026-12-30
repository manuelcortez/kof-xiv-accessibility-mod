@echo off
setlocal
cd /d "%~dp0"
call scripts\dev_env.bat || exit /b 1
if not exist build mkdir build
if not exist stage mkdir stage
set "SRCS="
for %%f in (src\*.cpp) do call set "SRCS=%%SRCS%% %%f"
clang-cl /nologo /O2 /W3 /EHsc /MT /LD /DUNICODE /D_UNICODE /Fo:build\ /Fe:build\SDL2.dll %SRCS% -fuse-ld=lld /link /DEF:src\sdl2_proxy.def /OUT:build\SDL2.dll /IMPLIB:build\SDL2.lib /MAP:build\SDL2.map user32.lib ole32.lib oleaut32.lib bcrypt.lib
if errorlevel 1 (echo BUILD FAILED & exit /b 1)
copy /Y build\SDL2.dll stage\SDL2.dll >nul
echo BUILD OK
