@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (echo vcvars64 failed & exit /b 1)
set PATH=C:\Program Files\LLVM\bin;%PATH%
cd /d "%~dp0"
if not exist build mkdir build
clang-cl /nologo /O2 /W3 /EHsc /MT /LD /DUNICODE /D_UNICODE /Fo:build\ /Fe:build\SDL2.dll src\sdl2_proxy.cpp -fuse-ld=lld /link /DEF:src\sdl2_proxy.def /OUT:build\SDL2.dll /IMPLIB:build\SDL2.lib /MAP:build\SDL2.map user32.lib ole32.lib oleaut32.lib bcrypt.lib
if errorlevel 1 (echo BUILD FAILED & exit /b 1)
copy /Y build\SDL2.dll stage\SDL2.dll >nul
echo BUILD OK
