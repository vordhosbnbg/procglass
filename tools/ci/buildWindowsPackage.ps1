param(
    [string]$BuildDir = 'build/windows-msvc-package',
    [string]$DistDir = 'build/windows-distribution',
    [string]$Configuration = 'Release'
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
$archive = Join-Path $distPath "$package.zip"
$tempRoot = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath())
$fixture = Join-Path $tempRoot "ProcGlass package $([guid]::NewGuid())"
try {
    Expand-Archive -LiteralPath $archive -DestinationPath $fixture
    $tree = Join-Path $fixture $package
    $exe = Join-Path $tree 'procglass.exe'
    if ((Get-Item -LiteralPath $exe).VersionInfo.ProductVersion -ne $version) {
        throw 'Archived executable version does not match the ZIP'
    }
    foreach ($file in @('Readme.md', 'licenses/LICENSE', 'licenses/inter.txt', 'licenses/hack.txt',
                        'licenses/SDL.txt', 'licenses/imgui.txt', 'licenses/volk.md', 'licenses/zstd.txt')) {
        if (!(Test-Path -LiteralPath (Join-Path $tree $file) -PathType Leaf)) {
            throw "ZIP is missing $file"
        }
    }
    if (Get-Command dumpbin.exe -ErrorAction SilentlyContinue) {
        $imports = & dumpbin.exe /DEPENDENTS $exe
        if ($LASTEXITCODE -or $imports -match '(?i)\b(?:VCRUNTIME|MSVCP|vulkan-1|SDL3)[^ ]*\.dll') {
            throw "Unexpected runtime import in the archived executable: $imports"
        }
    }
    $expected = @{
        '--version' = "^ProcGlass $([regex]::Escape($version)) "
        '--replay' = '50\.0%.*3000 / 4000 ms'
        '--sample' = '^System CPU \d+(\.\d+)?%'
    }
    foreach ($argument in $expected.Keys) {
        $stdout = Join-Path $fixture 'stdout.txt'
        $stderr = Join-Path $fixture 'stderr.txt'
        $child = Start-Process -FilePath $exe -ArgumentList $argument -WorkingDirectory $fixture -WindowStyle Hidden -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru -Wait
        $output = Get-Content -LiteralPath $stdout -Raw
        if ($child.ExitCode -ne 0 -or $output -notmatch $expected[$argument]) {
            throw "Packaged $argument failed with exit code $($child.ExitCode): $output $(Get-Content -LiteralPath $stderr -Raw)"
        }
        Write-Output $output.Trim()
    }
    $digest = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
    "$digest  $package.zip" | Set-Content -LiteralPath (Join-Path $distPath 'SHA256SUMS.windows') -Encoding ascii
} finally {
    $resolved = [System.IO.Path]::GetFullPath($fixture)
    if ($resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -and $resolved -ne $tempRoot -and
        (Test-Path -LiteralPath $resolved)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
