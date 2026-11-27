@echo off
rem Builds the ShiftGlue SDK (default target: the rexglue CLI) with the win-amd64 preset.
rem Usage: build_shiftglue.cmd [target]
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
rem Put VS's LLVM first so the preset's clang/clang++ resolve to it.
set PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%

set TARGET=%1
if "%TARGET%"=="" set TARGET=rexglue

pushd "%~dp0..\tools\shiftglue-sdk"
cmake --preset win-amd64 || (popd & exit /b 1)
cmake --build --preset win-amd64-release --target %TARGET% || (popd & exit /b 1)
popd
