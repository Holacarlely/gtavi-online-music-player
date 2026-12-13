# Builds standalone NetEaseRadio.asi (ViceHook, zero Kerosene) and NetEaseRadioWeb.exe using llvm-mingw (UCRT x86_64)
param(
    [string]$MingwRoot = $env:LLVM_MINGW_ROOT
)
$ErrorActionPreference = 'Stop'
$proj = $PSScriptRoot

function Resolve-Tool([string]$exeName) {
    if ($MingwRoot) {
        $candidate = Join-Path $MingwRoot "bin\$exeName"
        if (Test-Path $candidate) { return $candidate }
    }
    $onPath = Get-Command $exeName -ErrorAction SilentlyContinue
    if ($onPath) { return $onPath.Source }
    throw "Cannot find $exeName. Add llvm-mingw\bin to PATH, set `$env:LLVM_MINGW_ROOT, or pass -MingwRoot <path>."
}

$clang   = Resolve-Tool 'x86_64-w64-mingw32-clang++.exe'
$dlltool = Resolve-Tool 'x86_64-w64-mingw32-dlltool.exe'
$outDir  = Join-Path $proj 'dist'
New-Item -ItemType Directory -Force $outDir | Out-Null

$vhDef = Join-Path $proj 'sdk\vicehook\ViceHook.def'
$vhLib = Join-Path $outDir 'libViceHook.a'
& $dlltool -d $vhDef -l $vhLib -m i386:x86-64
if ($LASTEXITCODE -ne 0) { throw "dlltool failed ($LASTEXITCODE)" }

$commonSrc = @(
    (Join-Path $proj 'src\http_client.cpp'),
    (Join-Path $proj 'src\browser_login.cpp'),
    (Join-Path $proj 'src\netease_api.cpp'),
    (Join-Path $proj 'src\qqmusic_api.cpp'),
    (Join-Path $proj 'src\audio_player.cpp'),
    (Join-Path $proj 'src\radio_engine.cpp'),
    (Join-Path $proj 'src\qrcodegen.cpp'),
    (Join-Path $proj 'src\web_server.cpp')
)
$commonFlags = @(
    '-std=c++17', '-O2', '-finput-charset=UTF-8', '-fexec-charset=UTF-8',
    '-Wno-unknown-pragmas',
    "-I$(Join-Path $proj 'sdk\include')",
    "-I$(Join-Path $proj 'sdk\vicehook\inc')",
    "-I$(Join-Path $proj 'src')"
)
$winLibs = @(
    '-luser32', '-lshell32', '-lole32', '-loleaut32', '-luuid',
    '-lwinhttp', '-lws2_32', '-lmfplay', '-lwindowscodecs'
)

# 1. Build standalone NetEaseRadio.asi (ViceHook only, zero Kerosene dependency)
$outAsi = Join-Path $outDir 'NetEaseRadio.asi'
$asiArgs = @('-shared') + $commonFlags + @((Join-Path $proj 'src\standalone_asi.cpp')) + $commonSrc + @('-o', $outAsi, '-static', $vhLib) + $winLibs
& $clang @asiArgs
if ($LASTEXITCODE -ne 0) { throw "NetEaseRadio.asi build failed ($LASTEXITCODE)" }
Write-Host "Built: $outAsi ($((Get-Item $outAsi).Length) bytes)"

# 2. Build standalone NetEaseRadioWeb.exe (pre-game QR login & web console)
$outExe = Join-Path $outDir 'NetEaseRadioWeb.exe'
$exeArgs = $commonFlags + @((Join-Path $proj 'src\standalone_web_main.cpp')) + $commonSrc + @('-o', $outExe, '-static') + $winLibs
& $clang @exeArgs
if ($LASTEXITCODE -ne 0) { throw "NetEaseRadioWeb.exe build failed ($LASTEXITCODE)" }
Write-Host "Built: $outExe ($((Get-Item $outExe).Length) bytes)"

Remove-Item -LiteralPath $vhLib -Force -ErrorAction SilentlyContinue
