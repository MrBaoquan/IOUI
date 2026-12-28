param([string]$VisualStudioRoot=$env:VSINSTALLDIR)
if (!$VisualStudioRoot) {
    $finder=Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $VisualStudioRoot=& $finder -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$VisualStudioRoot) { throw 'Set -VisualStudioRoot to an installation with the C++ tools.' }
}
$ErrorActionPreference='Stop'
$plugin=Split-Path $PSScriptRoot -Parent
$repo=Split-Path $plugin -Parent
$out=Join-Path $repo '.tmp\array-dmx-tests'
New-Item -ItemType Directory -Path $out -Force | Out-Null
$source=Join-Path $plugin 'Source\Private'
$batch=@"
@echo off
call "$VisualStudioRoot\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl /nologo /EHsc /std:c++17 /utf-8 /I"$source" /I"$repo\vendor\includes" "$PSScriptRoot\DmxManagedSessionTests.cpp" "$source\DmxConfig.cpp" "$source\DmxEngine.cpp" "$source\Transports\ArtNetTransport.cpp" "$source\Transports\EnttecUsbProTransport.cpp" "$source\Transports\M220Transport.cpp" "$source\Transports\RawSerialTransport.cpp" "$source\Transports\SimulatorTransport.cpp" /Fo"$out\\" /Fe"$out\DmxManagedSessionTests.exe" /link ws2_32.lib
if errorlevel 1 exit /b 1
"$out\DmxManagedSessionTests.exe"
"@
$file=Join-Path $out 'run.cmd'
$batch | Set-Content $file -Encoding ascii
cmd /c $file
exit $LASTEXITCODE
