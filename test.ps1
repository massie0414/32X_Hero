param(
    [string]$ToolchainRoot = 'C:\32X_Toolchain',
    [string]$PicoDriveCore = ''    # picodrive_libretro.dll。指定すると ROM の動作も確かめる
)
$ErrorActionPreference = 'Stop'
$savedPath = $env:PATH
Push-Location $PSScriptRoot
try {
    $env:PATH = "$(Join-Path $ToolchainRoot 'msys64\mingw64\bin');$savedPath"
    New-Item -ItemType Directory -Force build | Out-Null
    & gcc -O2 -fwrapv -Wall -Wextra -Isrc tests/cape_test.c src/fx.c src/anim.c src/cape.c src/hero_data.c -o build/cape_test.exe -lm
    if ($LASTEXITCODE -ne 0) { throw 'cape_test: compile failed' }
    & .\build\cape_test.exe
    if ($LASTEXITCODE -ne 0) { throw 'cape_test failed' }
    if ($PicoDriveCore) {
        & "$PSScriptRoot\build.ps1" -ToolchainRoot $ToolchainRoot
        & python tools/smoke_picodrive.py $PicoDriveCore
        if ($LASTEXITCODE -ne 0) { throw 'smoke_picodrive failed' }
    }
} finally {
    $env:PATH = $savedPath
    Pop-Location
}
