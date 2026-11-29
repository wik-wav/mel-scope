# Builds MelScope.clap, MelScope.exe (the standalone) and the verification tools.
# Toolchain lives in _tools/ (MinGW-w64 GCC + CLAP headers); see README.md.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$tools = Join-Path $root '_tools'
$gpp = Join-Path $tools 'mingw64\bin\g++.exe'
$windres = Join-Path $tools 'mingw64\bin\windres.exe'
$clap = Join-Path $tools 'clap\include'

if (-not (Test-Path $gpp)) { throw "compiler not found: $gpp" }
if (-not (Test-Path $clap)) { throw "CLAP headers not found: $clap" }

# gcc needs a writable TMPDIR
$env:TMP = Join-Path $tools 'tmp'
$env:TEMP = $env:TMP
New-Item -ItemType Directory -Force -Path $env:TMP | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $root 'build') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $root 'dist') | Out-Null

$src = @('src\Plugin.cpp', 'src\App.cpp', 'src\Gui.cpp', 'src\Theme.cpp', 'src\MelCore.cpp')
$common = @("-O2", "-std=c++17", "-I$root\src", "-I$clap")

# The standalone: the same model and editor, plus the file inputs, a decoder and a
# transport. Media Foundation supplies MP3/FLAC/M4A/OGG, WASAPI the playback.
$appSrc = @('src\App.cpp', 'src\Gui.cpp', 'src\Theme.cpp', 'src\MelCore.cpp')
$standaloneSrc = @('standalone\main.cpp', 'standalone\icons.cpp', 'standalone\audiofile.cpp',
                   'standalone\midifile.cpp', 'standalone\player.cpp')
$standaloneLibs = @('-lgdiplus', '-lgdi32', '-luser32', '-lole32', '-loleaut32', '-luuid',
                    '-lcomdlg32', '-lshell32', '-lmfplat', '-lmfreadwrite', '-lmfuuid')

Push-Location $root
try {
    Write-Host 'building MelScope.clap ...'
    & $gpp @common -shared -static -o build\MelScope.clap @src `
        -lgdiplus -lgdi32 -luser32 -lole32 -luuid -lcomdlg32
    $pluginOut = 'build\MelScope.clap'
    if ($LASTEXITCODE -ne 0) {
        # A host has that file loaded, so Windows will not let it be replaced. Build beside it
        # and deliver that one; the host needs a rescan (or a restart) to pick it up.
        Write-Host '  build\MelScope.clap is loaded by a host; building build\MelScope.next.clap ...'
        & $gpp @common -shared -static -o build\MelScope.next.clap @src `
            -lgdiplus -lgdi32 -luser32 -lole32 -luuid -lcomdlg32
        if ($LASTEXITCODE -ne 0) { throw 'plugin build failed' }
        $pluginOut = 'build\MelScope.next.clap'
        Write-Host '  NOTE: unload the plug-in (or close the host) to rebuild build\MelScope.clap.'
    }

    Write-Host 'building the icon resource ...'
    & $windres -i standalone\mel-scope.rc -o build\melscope-res.o
    if ($LASTEXITCODE -ne 0) { throw 'icon resource failed' }

    Write-Host 'building MelScope.exe (standalone) ...'
    & $gpp @common -static -mwindows -municode -o build\MelScope.exe build\melscope-res.o `
        @standaloneSrc @appSrc @standaloneLibs
    if ($LASTEXITCODE -ne 0) { throw 'standalone build failed' }

    Write-Host 'building standalone_check.exe ...'
    & $gpp @common -static -o build\standalone_check.exe standalone\check.cpp `
        standalone\audiofile.cpp standalone\midifile.cpp standalone\player.cpp `
        src\App.cpp src\MelCore.cpp -lole32 -loleaut32 -luuid -lmfplat -lmfreadwrite -lmfuuid
    if ($LASTEXITCODE -ne 0) { throw 'standalone check build failed' }

    Write-Host 'building hosttest.exe ...'
    & $gpp @common -static -o build\hosttest.exe hosttest\main.cpp src\MelCore.cpp `
        -lgdi32 -luser32 -lole32 -luuid
    if ($LASTEXITCODE -ne 0) { throw 'hosttest build failed' }

    Write-Host 'building selftest.exe ...'
    & $gpp @common -static -o build\selftest.exe offline\selftest.cpp src\MelCore.cpp
    if ($LASTEXITCODE -ne 0) { throw 'selftest build failed' }

    Write-Host 'building melrender.exe ...'
    & $gpp @common -static -o build\melrender.exe offline\melrender.cpp src\MelCore.cpp
    if ($LASTEXITCODE -ne 0) { throw 'melrender build failed' }

    Copy-Item  dist\MelScope.clap -Force
    Copy-Item build\MelScope.exe dist\MelScope.exe -Force
    Write-Host ''
    Write-Host ('built: ' + (Get-Item dist\MelScope.clap).Length + ' bytes -> dist\MelScope.clap, from ' + $pluginOut)
    Write-Host ('built: ' + (Get-Item build\MelScope.exe).Length + ' bytes -> build\MelScope.exe, dist\MelScope.exe')
} finally {
    Pop-Location
}
