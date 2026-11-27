@echo off
rem Configures and builds the TDU2 project against the ShiftGlue SDK (tdu2-v4: the v4 game DLL from the Mandatory 04 pack).
rem Usage: build_tdu2_sg.cmd [preset]   (default: win-amd64-release)
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
rem Put VS's LLVM first so the preset's clang/clang++ resolve to it.
set PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%

set PRESET=%1
if "%PRESET%"=="" set PRESET=win-amd64-release

pushd "%~dp0..\tdu2-v4"
cmake --preset %PRESET% -DREXSDK_DIR="%~dp0..\tools\shiftglue-sdk" -DREXGLUE_USE_VULKAN=ON || (popd & exit /b 1)
cmake --build --preset %PRESET% -- -k 0 || (popd & exit /b 1)
popd
