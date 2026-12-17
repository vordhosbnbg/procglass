param(
    [Parameter(Mandatory)][string]$DistDir,
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [switch]$TestInstall,
    [string]$UpgradeBuildDir
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'windowsSigning.ps1')
$package = "procglass-$Version-windows-x64"
$archive = Join-Path $DistDir "$package.zip"
$msi = (Resolve-Path -LiteralPath (Join-Path $DistDir "$package.msi")).Path
$manifest = @(Get-Content -LiteralPath (Join-Path $DistDir 'SHA256SUMS.windows'))
if ($manifest.Count -ne 2) { throw 'Expected MSI and ZIP checksums' }
foreach ($file in @($msi, $archive)) {
    $digest = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($manifest -cnotcontains "$digest  $([IO.Path]::GetFileName($file))") {
        throw "Windows checksum or release name does not match the manifest for $file"
    }
}
Assert-ProcGlassSignature $msi
$installer = New-Object -ComObject WindowsInstaller.Installer
$database = $installer.OpenDatabase($msi, 0)
$view = $database.OpenView("SELECT ``Value`` FROM ``Property`` WHERE ``Property`` = 'ProductVersion'")
$view.Execute()
if ($view.Fetch().StringData(1) -cne $Version -or $database.SummaryInformation(0).Property(7) -notlike 'x64;*') {
    throw 'Incorrect MSI version or architecture'
}
$view.Close()
$view = $database.OpenView("SELECT ``Value`` FROM ``Property`` WHERE ``Property`` = 'ALLUSERS'")
$view.Execute()
if ($view.Fetch().StringData(1) -ne '1') { throw 'Expected a per-machine installer' }
$view.Close()
$view = $database.OpenView("SELECT ``Directory_Parent`` FROM ``Directory`` WHERE ``Directory`` = 'ProcGlassFolder'")
$view.Execute()
if ($view.Fetch().StringData(1) -ne 'ProgramFiles64Folder') { throw 'Expected Program Files installation' }
$view.Close()
foreach ($key in @('Monitor', 'Sampler')) {
    $view = $database.OpenView("SELECT ``Directory_`` FROM ``Component`` WHERE ``KeyPath`` = '$key'")
    $view.Execute()
    if ($view.Fetch().StringData(1) -ne 'ProcGlassFolder') { throw "Wrong MSI destination for $key" }
    $view.Close()
}
$tempRoot = [System.IO.Path]::GetFullPath([System.IO.Path]::GetTempPath())
$fixture = Join-Path $tempRoot "ProcGlass package $([guid]::NewGuid())"
try {
    Expand-Archive -LiteralPath $archive -DestinationPath $fixture
    $tree = Join-Path $fixture $package
    $exe = Join-Path $tree 'procglass.exe'
    $helper = Start-Process -FilePath (Join-Path $tree 'procglass-nvidia-sampler.exe') -ArgumentList '--invalid' -WindowStyle Hidden -PassThru -Wait
    if ($helper.ExitCode -ne 2) { throw 'The scheduled sampler must reject arguments' }
    foreach ($binary in @($exe, (Join-Path $tree 'procglass-nvidia-sampler.exe'))) {
        Assert-ProcGlassSignature $binary
        if ((Get-Item -LiteralPath $binary).VersionInfo.ProductVersion -ne $Version) {
            throw "Archived executable version does not match the ZIP for $binary"
        }
        if (Get-Command dumpbin.exe -ErrorAction SilentlyContinue) {
            $imports = & dumpbin.exe /DEPENDENTS $binary
            if ($LASTEXITCODE -or $imports -match '(?i)\b(?:VCRUNTIME|MSVCP|vulkan-1|SDL3|nvml|nvcuda|cupti|nvperf)[^ ]*\.dll') {
                throw "Unexpected runtime import in $binary"
            }
        }
    }
    foreach ($file in @('Readme.md', 'licenses/LICENSE', 'licenses/inter.txt', 'licenses/hack.txt',
                        'licenses/SDL.txt', 'licenses/imgui.txt', 'licenses/volk.md', 'licenses/zstd.txt')) {
        if (!(Test-Path -LiteralPath (Join-Path $tree $file) -PathType Leaf)) {
            throw "ZIP is missing $file"
        }
    }
    $expected = @{
        '--version' = "^ProcGlass $([regex]::Escape($Version)) "
        '--replay' = '50\.0%.*3000 / 4000 ms'
        '--check-nvidia' = '^NVIDIA Ampere compatible layouts \d+'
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
    if ($TestInstall -or $UpgradeBuildDir) {
        $previous = @{}
        if ($UpgradeBuildDir) {
            & (Join-Path $PSScriptRoot 'buildWindowsMsi.ps1') -Payload $tree -BuildDir $UpgradeBuildDir `
                -DistDir $fixture -UpgradeFixture
            $previous.PreviousMsi = Join-Path $fixture 'upgrade-fixture.msi'
        }
        & (Join-Path $PSScriptRoot 'testWindowsInstall.ps1') -Msi $msi -Payload $tree @previous
    }
} finally {
    $resolved = [System.IO.Path]::GetFullPath($fixture)
    if ($resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase) -and $resolved -ne $tempRoot -and
        (Test-Path -LiteralPath $resolved)) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
