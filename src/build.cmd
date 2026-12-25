@echo off
setlocal
cd /d "%~dp0"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars32.bat" >nul || exit /b 1
python gen.py || exit /b 1
cl /nologo /O2 /MT /std:c++17 /EHsc /LD camera.cpp /link /def:proxy.def /out:d3d9.dll
