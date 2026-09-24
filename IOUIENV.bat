@echo off

set VERSION=V2.4.1
set PLATFORM=%1
set CONFIGURE=%2

if "%PLATFORM%" neq "Win64" (
	if "%PLATFORM%" neq "Win32" exit
)

rem 下面用 %~dp0 (脚本自身所在即 IOUI 根) 定位路径, 避免依赖调用者的当前工作目录, 双击 / 任意 cwd 都一致。
set SOLUTION_ROOT_PATH=%~dp0

if %CONFIGURE% equ Debug (
	set dst_root_path=%SOLUTION_ROOT_PATH%Binaries\%PLATFORM%\Debug\
	set IOUI_SRC_PATH=%SOLUTION_ROOT_PATH%Binaries\%PLATFORM%\Debug\
) else (
	set dst_root_path=%SOLUTION_ROOT_PATH%\%VERSION%\IOToolkit\
	set IOUI_SRC_PATH=%SOLUTION_ROOT_PATH%Binaries\%PLATFORM%\Release\
)
if not exist %dst_root_path% md %dst_root_path%

set IOUI_SRC_CORE_PATH=%IOUI_SRC_PATH%Libraries\

if %CONFIGURE% equ Debug (
	set IOUI_DST_ROOT_PATH=%dst_root_path%\
) else (
	set IOUI_DST_ROOT_PATH=%dst_root_path%binaries\%PLATFORM%\
)
if not exist %IOUI_DST_ROOT_PATH% md %IOUI_DST_ROOT_PATH%

set IOUI_DST_PATH=%IOUI_DST_ROOT_PATH%ExternalLibraries\
if not exist %IOUI_DST_PATH% md %IOUI_DST_PATH%

set IOUI_DST_CORE_PATH=%IOUI_DST_PATH%Core\
if not exist %IOUI_DST_CORE_PATH% md %IOUI_DST_CORE_PATH%

rem 模拟器插件带 Web 前端: release.cmd 会拷贝 IOUI/Config/Simulator 到运行时。
rem 这里先确保前端产物已构建 (node_modules 缺失则跳过, 由开发者手动 npm run build)。
if /I "%3"=="Simulator" if exist "%~dp0SimulatorWeb\package.json" (
	if exist "%~dp0SimulatorWeb\node_modules" (
		echo [Simulator] building web frontend ...
		pushd "%~dp0SimulatorWeb"
		call npm run build
		popd
	) else (
		echo [Simulator] SimulatorWeb\node_modules missing, skip frontend build
	)
)

pushd "%~dp0%3\Source"
call release.cmd
popd
