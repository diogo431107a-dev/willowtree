@echo off
rem Run this from a Visual Studio "x64 Native Tools" command prompt.
rem   build              builds build\willow.exe
rem   build test         also builds and runs the tests
rem   build testwindow   also drives the window itself; hands off the keyboard meanwhile
setlocal
cd /d "%~dp0"
if not exist build mkdir build
set FLAGS=/nologo /std:c++20 /O2 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /MT /Fobuild\
set CORE=src\outline.cpp src\reader.cpp src\writer.cpp src\disk.cpp src\editor.cpp
set LIBS=user32.lib gdi32.lib shell32.lib comdlg32.lib d2d1.lib dwrite.lib
cl %FLAGS% %CORE% src\window.cpp /Fe:build\willow.exe /link /SUBSYSTEM:WINDOWS %LIBS% || exit /b 1
if "%1"=="" exit /b 0
cl %FLAGS% %CORE% tests\tests.cpp /Fe:build\tests.exe || exit /b 1
build\tests.exe || exit /b 1
if not "%1"=="testwindow" exit /b 0
cl %FLAGS% %CORE% tests\window_test.cpp /Fe:build\window_test.exe /link %LIBS% || exit /b 1
build\window_test.exe build\willow.exe build\window || exit /b 1
