# Rebuild the Windows runtime from this source tree. No private checkout or game data needed.
[CmdletBinding()]
param(
    [string]$MsysRoot = 'C:\msys64',
    [string]$BuildDir = (Join-Path $PSScriptRoot 'build-native'),
    [ValidateRange(1,64)][int]$Jobs = 4
)
$ErrorActionPreference = 'Stop'
$BuildDir = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildDir)
$gpu = Join-Path $PSScriptRoot 'gow3_pc\gpu'
$bins = Join-Path (Resolve-Path -LiteralPath $MsysRoot).Path 'clang64\bin'
$previousPath = $env:PATH
$previousSystem = $env:MSYSTEM
try {
    $env:MSYSTEM = 'CLANG64'
    $env:PATH = "$bins;$MsysRoot\usr\bin;$previousPath"
    & "$bins\cmake.exe" -S $gpu -B $BuildDir -G Ninja '-DCMAKE_C_COMPILER=clang' '-DCMAKE_CXX_COMPILER=clang++' '-DCMAKE_BUILD_TYPE=RelWithDebInfo' '-DGOW3_LTO=OFF' '-DGOW3_PGO=off'
    if ($LASTEXITCODE -ne 0) { throw 'Native configure failed.' }
    & "$bins\cmake.exe" --build $BuildDir --target gow3-probe --parallel $Jobs
    if ($LASTEXITCODE -ne 0) { throw 'Native build failed.' }
    $runtime = Join-Path $BuildDir 'gow3-probe.exe'
    & "$bins\llvm-strip.exe" $runtime
    if ($LASTEXITCODE -ne 0) { throw 'Strip failed.' }
    Write-Host "Built $runtime"
} finally {
    $env:PATH = $previousPath
    $env:MSYSTEM = $previousSystem
}
