@echo off
rem Builds tools\sampler\sampler.exe (thread sampling profiler).
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
set PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%
pushd "%~dp0..\tools\sampler"
clang-cl /O2 /EHsc /std:c++20 sampler.cpp /Fe:sampler.exe dbghelp.lib winmm.lib || (popd & exit /b 1)
popd
