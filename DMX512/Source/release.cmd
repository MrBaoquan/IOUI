@echo off
rem DMX512 plugin deploy: DLL + config
if not exist "%IOUI_DST_PATH%" mkdir "%IOUI_DST_PATH%"
copy "%IOUI_SRC_PATH%IOUI-%PLATFORM%-DMX512.dll" "%IOUI_DST_PATH%" /y
if not exist "%IOUI_DST_PATH%Config\DMX512" mkdir "%IOUI_DST_PATH%Config\DMX512"
xcopy "%ProjectDir%DMX512\Config\DMX512" "%IOUI_DST_PATH%Config\DMX512\" /E /F /Y
