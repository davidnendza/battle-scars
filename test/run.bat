@echo off
if "%VCVARS%"=="" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
set "PATH=C:\Program Files (x86)\Microsoft Visual Studio\Installer;%PATH%"
call "%VCVARS%" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
cl /nologo /std:c++20 /EHsc /O2 /W3 /Fobuild\ /Febuild\test_holes.exe test_holes.cpp || exit /b 1
if "%~1"=="" (echo usage: run.bat path\to\stormworks64.exe & exit /b 1)
build\test_holes.exe "%~1"
