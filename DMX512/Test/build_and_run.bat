@echo off
setlocal
where cl.exe >nul 2>&1
if errorlevel 1 (
  echo Run from an x64 Visual Studio Developer Command Prompt.
  exit /b 1
)
set "repo=%~dp0..\.."
set "out=%repo%\.tmp\dmx-smoke"
if not exist "%out%" mkdir "%out%"
cl /nologo /EHsc /std:c++17 /utf-8 /I"%repo%\vendor\includes" "%~dp0Dmx512SmokeTest.cpp" /Fo"%out%\Dmx512SmokeTest.obj" /Fe:"%out%\Dmx512SmokeTest.exe" /link /SUBSYSTEM:CONSOLE
if errorlevel 1 exit /b 1
"%out%\Dmx512SmokeTest.exe" "%repo%\Binaries\Win64\Release\IOUI-Win64-DMX512.dll" "%~dp0.."
exit /b %errorlevel%
