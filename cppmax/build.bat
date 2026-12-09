@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cl /nologo /utf-8 /std:c++20 /EHsc /O2 /Fe:test.exe core.cpp test_core.cpp
if errorlevel 1 exit /b 1
test.exe
