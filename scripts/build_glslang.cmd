@echo off
rem Builds glslangValidator (HLSL front end) from ShiftGlue's glslang submodule, for
rem recompiling the native executor's SPIR-V shaders (compile-fh1-native.sh).
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
set PATH=%VS%\VC\Tools\Llvm\x64\bin;%PATH%

set SRC=%~dp0..\tools\shiftglue-sdk\thirdparty\glslang
set OUT=%~dp0..\tools\glslang-build
cmake -S "%SRC%" -B "%OUT%" -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl ^
  -DENABLE_HLSL=ON -DENABLE_GLSLANG_BINARIES=ON -DENABLE_OPT=OFF -DGLSLANG_TESTS=OFF ^
  -DENABLE_SPVREMAPPER=OFF || exit /b 1
cmake --build "%OUT%" --target glslangValidator || exit /b 1
