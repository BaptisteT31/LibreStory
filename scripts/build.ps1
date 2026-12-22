# SPDX-License-Identifier: GPL-3.0-only
# Configure, build and test with one named toolchain. Nothing is downloaded.
param([ValidateSet('debug','release')][string[]]$Preset = @('debug','release'),
      [string]$Tools = 'C:\Qt\Tools',
      [string]$Compiler = "$Tools\mingw1310_64\bin",
      [string]$Qt = 'C:\Qt\6.8.1\mingw_64',
      [switch]$Desktop,
      [switch]$Media,
      [switch]$Fresh)
$ErrorActionPreference = 'Stop'
Push-Location "$PSScriptRoot\.."
$path = $env:PATH
try {
    foreach ($folder in "$Tools\CMake_64\bin", "$Tools\Ninja", $Compiler) {
        if (-not (Test-Path $folder)) { throw "Missing $folder. See CONTRIBUTING.md for the required tools." }
    }
    if ($Desktop -and -not (Test-Path $Qt)) { throw "Missing $Qt. See CONTRIBUTING.md for the required tools." }
    $env:PATH = "$Compiler;$Tools\CMake_64\bin;$Tools\Ninja;$env:PATH"
    foreach ($name in $Preset) {
        $options = @('--preset', $name)
        if ($Media) { $options += '-DLIBRESTORY_MEDIA=ON' }
        if ($Desktop) { $options += '-DLIBRESTORY_DESKTOP=ON', "-DCMAKE_PREFIX_PATH=$($Qt -replace '\\', '/')" }
        if ($Fresh) { $options += '--fresh' }
        cmake @options
        if ($LASTEXITCODE) { throw "Configuration failed for $name" }
        cmake --build --preset $name
        if ($LASTEXITCODE) { throw "Build failed for $name" }
        ctest --preset $name --parallel 4
        if ($LASTEXITCODE) { throw "Tests failed for $name" }
    }
} finally {
    $env:PATH = $path
    Pop-Location
}
