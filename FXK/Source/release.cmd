goto start

rem PLATFORM:                    Win32 | Win64
rem CONFIGURE:                   Debug | Release

:start
set FXK_CONFIG_SRC=%~dp0..\..\Config\FXK

copy %IOUI_SRC_PATH%IOUI-%PLATFORM%-FXK.dll %IOUI_DST_PATH% /y

if %CONFIGURE% equ Debug (
	xcopy %FXK_CONFIG_SRC% %IOUI_SRC_PATH%ExternalLibraries\Config\FXK\ /E /F /Y
) else (
	xcopy %FXK_CONFIG_SRC% %IOUI_DST_PATH%Config\FXK\ /E /F /Y
)