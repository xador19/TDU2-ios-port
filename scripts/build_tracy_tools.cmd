@echo off
rem Builds Tracy's command-line capture and csvexport tools from the ShiftGlue copy.
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
set PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%
set SRC=%~dp0..\tools\shiftglue-sdk\thirdparty\tracy
set OUT=%~dp0..\tools\tracy-build
for %%T in (capture csvexport) do (
  cmake -S "%SRC%\%%T" -B "%OUT%\%%T" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl -DNO_FILESELECTOR=ON || exit /b 1
  cmake --build "%OUT%\%%T" || exit /b 1
)
