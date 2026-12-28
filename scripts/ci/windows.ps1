$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ tools required' }
& "$vs\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
Set-Location "$PSScriptRoot\..\.."
$flags = @('/nologo', '/EHsc', '/utf-8', '/std:c++20', '/Inative/agent')
& cl.exe @flags /DNOMINMAX /c native/agent/tray_windows.cpp "/Fo$env:RUNNER_TEMP\tray.obj"
if ($LASTEXITCODE) { throw 'Failed to compile Windows tray and login settings' }
foreach ($suite in 'signal','window_requests','viewport','display_geometry','file_route_fixture','input_session') {
    $base = "$env:RUNNER_TEMP\$suite"
    & cl.exe @flags "native/tests/${suite}_test.cpp" "/Fo$base.obj" "/Fe$base.exe"
    if ($LASTEXITCODE) { throw "Compile failed: $suite" }
    & "$base.exe"
    if ($LASTEXITCODE) { throw "Test failed: $suite" }
}
