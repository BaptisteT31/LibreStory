# SPDX-License-Identifier: GPL-3.0-only
param([string]$Qt = "C:\Qt\6.8.1\mingw_64",
      [string]$Compiler = "C:\Qt\Tools\mingw1310_64\bin",
      [ValidateSet('studio','transfer','sync','playback','stress','live','reverse','gpu','seekproof','timeline','engines','tileproof')][string]$Target = 'studio',
      [string[]]$Options = @())
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot\..\..\build\integrated"
$previousPath = $env:PATH
$previousBackend = $env:QSG_RHI_BACKEND
$previousLoop = $env:QSG_RENDER_LOOP
try {
    $env:PATH = "$(Resolve-Path ..\deps\ucrt64\bin);$Qt\bin;$Compiler;$previousPath"
    $env:QSG_RHI_BACKEND = 'd3d11'
    $env:QSG_RENDER_LOOP = 'threaded'
    $env:MLT_REPOSITORY = (Resolve-Path ..\deps\ucrt64\lib\mlt).Path
    $env:MLT_DATA = (Resolve-Path ..\deps\ucrt64\share\mlt).Path
    & ".\$Target.exe" @Options
    if ($LASTEXITCODE) { throw "$Target failed with exit $LASTEXITCODE" }
} finally {
    $env:PATH = $previousPath
    $env:QSG_RHI_BACKEND = $previousBackend
    $env:QSG_RENDER_LOOP = $previousLoop
    Pop-Location
}
