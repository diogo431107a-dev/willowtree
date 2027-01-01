@echo off
rem Run this from a Visual Studio "x64 Native Tools" command prompt.
rem   build          builds build\willowfile.exe
rem   build test     also builds and runs the tests
setlocal
cd /d "%~dp0"
if not exist build mkdir build
set FLAGS=/nologo /std:c++20 /O2 /EHsc /W4 /utf-8 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /MT /Fobuild\
set CORE=src\outline.cpp src\reader.cpp src\writer.cpp src\disk.cpp
cl %FLAGS% %CORE% src\willowfile_main.cpp /Fe:build\willowfile.exe || exit /b 1
if "%1"=="test" (
    cl %FLAGS% %CORE% tests\tests.cpp /Fe:build\tests.exe || exit /b 1
    build\tests.exe || exit /b 1
)
