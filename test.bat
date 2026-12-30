@echo off
setlocal
cd /d "%~dp0"
call scripts\dev_env.bat || exit /b 1
if not exist build mkdir build
if not exist build\tests mkdir build\tests
clang-cl /nologo /O2 /W3 /EHsc /MT /DUNICODE /D_UNICODE /Fo:build\tests\ /Fe:build\tests\kofxiv_tests.exe tests\test_main.cpp src\core.cpp src\config.cpp src\text.cpp /link user32.lib
if errorlevel 1 (echo TEST BUILD FAILED & exit /b 1)
build\tests\kofxiv_tests.exe
if errorlevel 1 (echo TESTS FAILED & exit /b 1)
echo TESTS OK
