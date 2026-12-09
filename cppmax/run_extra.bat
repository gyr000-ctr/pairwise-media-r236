@echo off
rem Repo-local extended verification for cppmax. The prescribed acceptance
rem command remains build.bat (core.cpp + test_core.cpp). This builds and
rem runs extra_check.cpp with the MSVC C++20 toolchain.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
  echo vcvars64.bat not found
  exit /b 1
)
cl /nologo /utf-8 /std:c++20 /EHsc /O2 /W3 core.cpp extra_check.cpp /Fe:"%TEMP%\cppmax_extra_check.exe"
set "RC=%errorlevel%"
del /q core.obj extra_check.obj 2>nul
if not "%RC%"=="0" exit /b %RC%
"%TEMP%\cppmax_extra_check.exe"
exit /b %errorlevel%
