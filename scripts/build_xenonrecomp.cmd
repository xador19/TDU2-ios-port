@echo off
rem Builds XenonRecomp / XenonAnalyse with clang-cl + Ninja (Release).
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

set SRC=%~dp0..\tools\XenonRecomp
set OUT=%SRC%\build

cmake -S "%SRC%" -B "%OUT%" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER=clang-cl ^
  -DCMAKE_CXX_COMPILER=clang-cl || exit /b 1

cmake --build "%OUT%" --target XenonAnalyse XenonRecomp || exit /b 1
