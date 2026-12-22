# SPDX-License-Identifier: GPL-3.0-only
# Local packaging experiment only. Does not create a redistributable release.
param([string]$Qt = "C:\Qt\6.8.1\mingw_64",
      [string]$Compiler = "C:\Qt\Tools\mingw1310_64\bin")
$ErrorActionPreference = 'Stop'
$root = (Get-Location).Path
$stage = Join-Path $root 'build\stage'
$video = (Resolve-Path 'build\devices\sdr.mp4').Path
$ffmpeg = (Get-Command ffmpeg.exe).Source
if (Test-Path -LiteralPath $stage) { throw 'Use an empty stage path for the packaging experiment' }
New-Item -ItemType Directory -Path "$stage\experiments" | Out-Null
Copy-Item -LiteralPath 'build\viewport\trial.exe' -Destination $stage
Copy-Item -LiteralPath 'experiments\Timeline.qml' -Destination "$stage\experiments"
$oldPath = $env:PATH
try {
    $env:PATH = "$Qt\bin;$Compiler;$oldPath"
    & "$Qt\bin\windeployqt.exe" --release --no-translations --compiler-runtime --qmldir "$stage\experiments" "$stage\trial.exe"
    if ($LASTEXITCODE) {throw 'Deployment failed'}
    Copy-Item -LiteralPath $ffmpeg -Destination $stage
    $manifest = Get-ChildItem -LiteralPath $stage -File -Recurse | ForEach-Object {
        [pscustomobject]@{name=$_.FullName.Substring($stage.Length+1); bytes=$_.Length}
    }
    $manifest | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath 'build\package.json'
    $manifest | Measure-Object -Property bytes -Sum
    $env:PATH = "$stage;$env:SystemRoot\System32;$env:SystemRoot"
    $env:QT_PLUGIN_PATH = $stage
    $env:QML_IMPORT_PATH = "$stage\qml"
    $env:QML2_IMPORT_PATH = "$stage\qml"
    $env:QSG_RHI_BACKEND = 'd3d11'
    $env:QML_DISABLE_DISK_CACHE = '1'
    # Presentation requires an exposed window. Do not start it hidden.
    Push-Location $stage
    try {
        & .\trial.exe qml $video staged
        $status = $LASTEXITCODE
    } finally {
        Pop-Location
    }
    if ($status) {
        if (Test-Path "$stage\staged.error") { Get-Content "$stage\staged.error" }
        throw "Staged probe exited with $status"
    }
    Get-Content "$stage\staged.txt"
    if ((Import-Csv "$stage\staged.csv").Count -ne 1000) {throw 'Incomplete staged run'}
} finally {
    $env:PATH = $oldPath
}
