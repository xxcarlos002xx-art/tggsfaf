@echo off
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do set VS=%%i
if not defined VS ( echo Visual Studio / Build Tools fehlt & pause & exit /b 1 )
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
cl /nologo /O2 /EHsc /std:c++17 /utf-8 RobRun.cpp /Fe:RobRun.exe user32.lib gdi32.lib
if errorlevel 1 ( echo BUILD FEHLGESCHLAGEN & pause & exit /b 1 )
echo Fertig: RobRun.exe
pause
