param(
    [string]$BuildDir = 'build/windows-msvc-package',
    [string]$DistDir = 'build/windows-distribution',
    [string]$Configuration = 'Release',
    [switch]$TestUpgrade
)

$ErrorActionPreference = 'Stop'
$buildPath = (Resolve-Path -LiteralPath $BuildDir).Path
$versionEntry = Select-String -LiteralPath (Join-Path $buildPath 'CMakeCache.txt') -Pattern '^CMAKE_PROJECT_VERSION:STATIC=(\d+\.\d+\.\d+)$'
if (!$versionEntry) { throw 'The build does not provide a CMake project version' }
$version = $versionEntry.Matches[0].Groups[1].Value
$package = "procglass-$version-windows-x64"
$null = New-Item -ItemType Directory -Force -Path $DistDir
$distPath = (Resolve-Path -LiteralPath $DistDir).Path
cpack --config (Join-Path $buildPath 'CPackConfig.cmake') -C $Configuration -B $distPath
if ($LASTEXITCODE) { throw "CPack failed with exit code $LASTEXITCODE" }
$manifest = foreach ($name in @("$package.msi", "$package.zip")) {
    $digest = (Get-FileHash -LiteralPath (Join-Path $distPath $name) -Algorithm SHA256).Hash.ToLowerInvariant()
    "$digest  $name"
}
$manifest | Set-Content -LiteralPath (Join-Path $distPath 'SHA256SUMS.windows') -Encoding ascii
$checks = @{}
if ($TestUpgrade) { $checks.UpgradeBuildDir = $buildPath }
& (Join-Path $PSScriptRoot 'testWindowsPackage.ps1') -Version $version -DistDir $distPath @checks
