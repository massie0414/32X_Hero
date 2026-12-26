param(
    [string]$ToolchainRoot = 'C:\32X_Toolchain'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$savedPath = $env:PATH
Push-Location $PSScriptRoot
try {
    $sh = Join-Path $ToolchainRoot 'sh2\bin'
    $env:PATH = "$sh;$(Join-Path $ToolchainRoot 'msys64\mingw64\bin');$(Join-Path $ToolchainRoot 'msys64\usr\bin');$savedPath"
    function Run([string]$Exe, [string[]]$Arguments) {
        & $Exe @Arguments
        if ($LASTEXITCODE -ne 0) { throw "$Exe failed (exit $LASTEXITCODE)" }
    }
    New-Item -ItemType Directory -Force build | Out-Null
    $flags = @('-m2', '-mb', '-O2', '-fomit-frame-pointer', '-fwrapv', '-fno-strict-aliasing', '-ffreestanding', '-fno-common',
        '-fno-unwind-tables', '-fno-asynchronous-unwind-tables', '-std=gnu11', '-Wall', '-Wextra', '-Werror')
    Run "$sh\sh-elf-gcc.exe" @('-m2', '-mb', '-c', 'src/startup.S', '-o', 'build/startup.o')
    Run "$sh\sh-elf-gcc.exe" @('-m2', '-mb', '-c', 'src/span.S', '-o', 'build/span.o')
    $objects = @('build/startup.o', 'build/span.o')
    foreach ($name in @('main', 'render', 'raster', 'cape', 'anim', 'fx', 'runtime', 'hero_data')) {
        Run "$sh\sh-elf-gcc.exe" ($flags + @('-c', "src/$name.c", '-o', "build/$name.o"))
        $objects += "build/$name.o"
    }
    Run "$sh\sh-elf-gcc.exe" (@('-m2', '-mb', '-nostdlib', '-Wl,-T,linker.ld',
        '-Wl,-Map,build/hero.map', '-o', 'build/hero.elf') + $objects + @('-lgcc'))
    # SDRAM へコピーされる部分と、カートリッジに置いたまま読む部分
    Run "$sh\sh-elf-objcopy.exe" @('-O', 'binary', '--remove-section=.romdata', 'build/hero.elf', 'build/sh2.bin')
    Run "$sh\sh-elf-objcopy.exe" @('-O', 'binary', '--only-section=.romdata', 'build/hero.elf', 'build/romdata.bin')
    Run "$sh\sh-elf-gcc.exe" @('-m2', '-mb', '-c', 'src/rom.S', '-o', 'build/rom.o')
    Run "$sh\sh-elf-objcopy.exe" @('-O', 'binary', '-j', '.text', 'build/rom.o', 'build/hero.32x')

    $romPath = Join-Path $PWD 'build/hero.32x'
    [byte[]]$rom = [IO.File]::ReadAllBytes($romPath)
    if ($rom.Length -ne 0x80000) { throw 'ROM must be 512 KiB' }
    [uint32]$sum = 0
    for ($i = 0x200; $i -lt $rom.Length; $i += 2) {
        $sum = ($sum + [uint32]$rom[$i] * 256 + $rom[$i + 1]) -band 65535
    }
    $rom[0x18e] = [byte]($sum -shr 8)
    $rom[0x18f] = [byte]($sum -band 255)
    [IO.File]::WriteAllBytes($romPath, $rom)
    Run "$sh\sh-elf-size.exe" @('build/hero.elf')
    Write-Host ('Built build/hero.32x (512 KiB, checksum {0:X4})' -f $sum)
} finally {
    $env:PATH = $savedPath
    Pop-Location
}
