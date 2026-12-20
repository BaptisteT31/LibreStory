# SPDX-License-Identifier: GPL-3.0-only
param([string]$Qt = "C:\Qt\6.8.1\mingw_64",
      [string]$Compiler = "C:\Qt\Tools\mingw1310_64\bin",
      [switch]$BuildOnly)
$ErrorActionPreference = 'Stop'
$env:PATH = "$Qt\bin;$Compiler;$env:PATH"
$env:QSG_RHI_BACKEND = 'd3d11'
$env:QSG_RENDER_LOOP = 'threaded'
New-Item -ItemType Directory -Force build\viewport | Out-Null
$includes = @("-I$Qt\include")
foreach ($module in 'QtQuick','QtGui','QtWidgets','QtQml','QtCore','QtNetwork','QtQmlIntegration') {
    $includes += "-I$Qt\include\$module"
}
& g++.exe -std=c++20 -O2 -Wall -Wextra @includes experiments\viewport.cpp "-L$Qt\lib" -lQt6Quick -lQt6Qml -lQt6Widgets -lQt6Gui -lQt6Core -o build\viewport\trial.exe
if ($LASTEXITCODE) { throw 'Viewport compilation failed' }
if ($BuildOnly) { return }
$media = (Resolve-Path build\devices\sdr.mp4).Path
foreach ($hostName in 'qml','widgets','quick') {
    $prefix = "build\viewport\$hostName"
    & .\build\viewport\trial.exe $hostName $media $prefix
    if ($LASTEXITCODE) { throw "Viewport failed with exit $LASTEXITCODE" }
    Get-Content "$prefix.txt"
    $rows = Import-Csv "$prefix.csv"
    if ($rows.Count -ne 1000) { throw 'Missing updates' }
    foreach ($metric in 'paint_us','completion_us') {
        $sorted = $rows | ForEach-Object { [double]$_.$metric } | Sort-Object
        Write-Output "$hostName $metric median $($sorted[499]) p95 $($sorted[949]) p99 $($sorted[989])"
    }
}
