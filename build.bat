@echo off
setlocal
cd /d "%~dp0"

set "VCVARS="
if defined VCINSTALLDIR if exist "%VCINSTALLDIR%Auxiliary\Build\vcvars64.bat" set "VCVARS=%VCINSTALLDIR%Auxiliary\Build\vcvars64.bat"
if not defined VCVARS (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
  )
)
if not defined VCVARS if defined VSDIR set "VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS (
  echo BUILD FAILED: vcvars64.bat from Visual Studio was not found.
  exit /b 1
)
call "%VCVARS%" >nul
if errorlevel 1 (echo vcvars64 failed & exit /b 1)

where clang-cl >nul 2>&1
if errorlevel 1 if exist "C:\Program Files\LLVM\bin\clang-cl.exe" set "PATH=C:\Program Files\LLVM\bin;%PATH%"
where clang-cl >nul 2>&1 || (echo BUILD FAILED: clang-cl not found in PATH ^(install LLVM^). & exit /b 1)

if not exist build mkdir build
if not exist stage mkdir stage
set "SRCS="
for %%f in (src\*.cpp) do call set "SRCS=%%SRCS%% %%f"
clang-cl /nologo /O2 /W3 /EHsc /MT /LD /DUNICODE /D_UNICODE /Fo:build\ /Fe:build\SDL2.dll %SRCS% -fuse-ld=lld /link /DEF:src\sdl2_proxy.def /OUT:build\SDL2.dll /IMPLIB:build\SDL2.lib /MAP:build\SDL2.map user32.lib ole32.lib oleaut32.lib bcrypt.lib
if errorlevel 1 (echo BUILD FAILED & exit /b 1)
copy /Y build\SDL2.dll stage\SDL2.dll >nul
echo BUILD OK
