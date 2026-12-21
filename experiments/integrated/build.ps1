# SPDX-License-Identifier: GPL-3.0-only
param([string]$Qt = "C:\Qt\6.8.1\mingw_64",
      [string]$Compiler = "C:\Qt\Tools\mingw1310_64\bin",
      [string[]]$Targets = @("studio","transfer","sync","playback","stress","live","reverse","gpu","seekproof","timeline","engines","tileproof"))
$ErrorActionPreference = 'Stop'
Set-Location "$PSScriptRoot\..\.."
$env:PATH = "$Qt\bin;$Compiler;$env:PATH"
New-Item -ItemType Directory -Force build\integrated | Out-Null
$includes = @("-I$Qt\include")
foreach ($module in 'QtQuick','QtGui','QtQml','QtCore','QtNetwork','QtQmlIntegration') {
    $includes += "-I$Qt\include\$module"
}
foreach ($name in $Targets) {
    $src = "experiments\integrated\$name.cpp"
    $options = @()
    if ($name -eq 'studio') {
        & "$Qt\bin\moc.exe" $src -o build\integrated\studio.moc
        if ($LASTEXITCODE) { throw 'moc failed' }
    }
    if ($name -in @('studio','playback','stress','live','reverse','timeline')) {
        $options = $includes + @("-L$Qt\lib", "-lQt6Quick","-lQt6Qml","-lQt6Gui","-lQt6Core","-lwinmm","-lpsapi")
    }
    if ($name -in @('transfer','seekproof')) { $options = @("-ld3d11","-ldxgi") }
    if ($name -eq 'live') { $options += '-lavrt' }
    if ($name -eq 'timeline') { $options += @("-ld3d11","-ldxgi") }
    if ($name -eq 'engines') {
        $options = @('-Ibuild/deps/mlt-dev/ucrt64/include/mlt-7','build/deps/ucrt64/bin/libmlt-7.dll','-lpsapi')
    }
    if ($name -eq 'tileproof') { $options = @('-lpsapi') }
    if ($name -in @('studio','gpu','tileproof')) { $options += @("-ld3d11","-ldxgi","-ld3dcompiler_47") }
    & g++.exe -std=c++20 -O3 -Wall -Wextra -DNOMINMAX -Ibuild/integrated -Ibuild/deps/ucrt64/include $src -Lbuild/deps/ucrt64/lib -lavformat -lavcodec -lavutil -lswscale @options -o "build\integrated\$name.exe"
    if ($LASTEXITCODE) { throw "Compilation failed for $name" }
}
