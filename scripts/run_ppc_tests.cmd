@echo off
rem Builds and runs ReXGlue's PPC instruction tests (hardware-verified expected values).
rem Usage: run_ppc_tests.cmd [catch2 filter]
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
set PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%

pushd "%~dp0..\tools\rexglue-sdk"
cmake --preset win-amd64 -DREXGLUE_BUILD_TESTS=ON || (popd & exit /b 1)
cmake --build --preset win-amd64-release --target ppc_tests || (popd & exit /b 1)
"out\win-amd64\Release\ppc_tests.exe" %1 --reporter compact
set RC=%ERRORLEVEL%
popd
exit /b %RC%
