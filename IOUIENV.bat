@echo off

rem Version comes from the repo root version.txt (single source of truth).
set "VERSION="
set /p VERSION=<"%~dp0..\version.txt"
if not defined VERSION (
    echo [IOUIENV] version.txt missing or empty: %~dp0..\version.txt
    exit /b 1
)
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

rem ---- plugin id -------------------------------------------------------
rem The caller (props PostBuildEvent) passes ProjectDir -- an ABSOLUTE path
rem that ENDS WITH A SEPARATOR -- while this script wants a bare PLUGIN NAME.
rem Measured 2026-10-15: the n and x modifiers both return EMPTY when the path
rem ends with a separator, so the previous one-liner yielded an empty id and
rem the guard below skipped. pushd then never ran, release.cmd never ran, and
rem EVERY plugin's post-build silently did nothing. That single defect explains
rem both 'plugin configs never reached any package' and 'the Simulator web
rem build stayed months old'.
rem Strip the separators first, then take the last segment. Both forms work:
rem   Simulator                  to Simulator
rem   O:\...\IOUI\Simulator\     to Simulator
rem Keep this block ASCII-only and free of redirection characters: cmd.exe
rem reads .bat in the OEM codepage, and a rem line containing angle brackets
rem still performs redirection. A rem line also still expands percent signs,
rem so never write a tilde-modifier sequence here -- it is parsed as a real
rem substitution and can abort the script.
set "PLUGIN_ARG=%~3"
:strip_sep
if not defined PLUGIN_ARG goto :resolve_id
if "%PLUGIN_ARG:~-1%"=="\" (
    set "PLUGIN_ARG=%PLUGIN_ARG:~0,-1%"
    goto :strip_sep
)
:resolve_id
set "PLUGIN="
for %%I in ("%PLUGIN_ARG%") do set "PLUGIN=%%~nxI"
if not defined PLUGIN (
    echo [IOUIENV] no plugin id given -- skip post-build
    goto :eof
)

rem Simulator bundles a web frontend; make sure it is built first.
rem (node_modules missing to skip; the developer runs npm run build manually.)
if /I "%PLUGIN%"=="Simulator" if exist "%~dp0SimulatorWeb\package.json" (
    if exist "%~dp0SimulatorWeb\node_modules" (
        echo [Simulator] building web frontend ...
        pushd "%~dp0SimulatorWeb"
        call npm run build
        if errorlevel 1 echo [Simulator] WARNING: npm run build failed -- frontend NOT updated
        popd
    ) else (
        echo [Simulator] SimulatorWeb\node_modules missing, skip frontend build
    )
)

rem ---- ProjectDir ------------------------------------------------------
rem release.cmd resolves its config source as ProjectDir + Config + plugin,
rem but that variable is NEVER set anywhere in the call chain, so xcopy saw a
rem path relative to the current drive root and every plugin's config copy
rem failed silently as well. Set it to the IOUI root, with a trailing
rem separator to match how release.cmd concatenates it.
set "ProjectDir=%~dp0"

if not exist "%~dp0%PLUGIN%\Source\release.cmd" (
    echo [IOUIENV] plugin source not found -- skip post-build
    goto :eof
)
rem Call release.cmd by ABSOLUTE path, not by bare name. A bare name relies on
rem cmd.exe searching the current directory, which it does NOT do when
rem NoDefaultCurrentDirectoryInExePath is set -- measured on this machine, and
rem inherited by anything spawned from such a shell. pushd is kept because some
rem plugins' release.cmd still resolve paths relative to the working directory.
pushd "%~dp0%PLUGIN%\Source"
call "%~dp0%PLUGIN%\Source\release.cmd"
popd
