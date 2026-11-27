@echo off
rem Builds tools\xexdump against the already-built XenonUtils libraries.
setlocal
set VS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

set XR=%~dp0..\tools\XenonRecomp
set B=%XR%\build
set OUT=%~dp0..\tools\xexdump

pushd "%OUT%"
clang-cl /nologo /std:c++17 /O2 /EHsc /MT /DNOMINMAX ^
  /I"%XR%\XenonUtils" /I"%XR%\thirdparty\simde" /I"%XR%\thirdparty\disasm" ^
  main.cpp /Fexexdump.exe ^
  /link "%B%\XenonUtils\XenonUtils.lib" "%B%\thirdparty\disasm\disasm.lib" || (popd & exit /b 1)
popd
