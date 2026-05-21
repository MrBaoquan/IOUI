goto start

rem PLATFORM:                    Win32 | Win64
rem CONFIGURE:                   Debug | Release

:start
set SIMULATOR_CONFIG_SRC=%~dp0..\..\Config\Simulator

copy %IOUI_SRC_PATH%IOUI-%PLATFORM%-Simulator.dll %IOUI_DST_PATH% /y

if %CONFIGURE% equ Debug (
	xcopy %SIMULATOR_CONFIG_SRC% %IOUI_SRC_PATH%ExternalLibraries\Config\Simulator\ /E /F /Y
) else (
	xcopy %SIMULATOR_CONFIG_SRC% %IOUI_DST_PATH%Config\Simulator\ /E /F /Y
)
