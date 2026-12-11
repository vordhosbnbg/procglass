param(
    [Parameter(Mandatory)][string]$Payload,
    [Parameter(Mandatory)][string]$BuildDir,
    [Parameter(Mandatory)][string]$DistDir,
    [string]$WixDir = 'build/tools/wix-5.0.2',
    [switch]$UpgradeFixture
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'windowsSigning.ps1')
$payloadPath = (Resolve-Path -LiteralPath $Payload).Path
$icon = (Resolve-Path -LiteralPath (Join-Path $BuildDir 'generated/icons/ProcGlass.ico')).Path
$exe = Join-Path $payloadPath 'procglass.exe'
$version = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Expected a versioned ProcGlass executable' }
$wix = Join-Path $WixDir 'cli/tools/net6.0/any/wix.exe'
$ui = Join-Path $WixDir 'ui/wixext5/WixToolset.UI.wixext.dll'
$source = Join-Path $PSScriptRoot '../../packaging/windows/ProcGlass.wxs'
$msi = Join-Path $DistDir "procglass-$version-windows-x64.msi"
if ($UpgradeFixture) {
    # Exercise major upgrades without downloading or installing an arbitrary older release.
    $version = '0.0.0'
    $msi = Join-Path $DistDir 'upgrade-fixture.msi'
} else {
    Set-ProcGlassSignature $exe
}
$license = Get-Content -LiteralPath (Join-Path $payloadPath 'licenses/LICENSE') -Raw
$rtf = $license.Replace('\', '\\').Replace('{', '\{').Replace('}', '\}') -replace '\r?\n', '\par '
$licensePath = Join-Path ([System.IO.Path]::GetTempPath()) "ProcGlass-$([guid]::NewGuid()).rtf"
try {
    "{\rtf1\ansi\deff0{\fonttbl{\f0 Segoe UI;}}\f0\fs18 $rtf}" | Set-Content -LiteralPath $licensePath -Encoding ascii
    & $wix build $source -arch x64 -ext $ui -d "Version=$version" -d "Payload=$payloadPath" `
        -d "Icon=$icon" -d "License=$licensePath" -pdbtype none -wx -o $msi
    if ($LASTEXITCODE) { throw "WiX build failed with exit code $LASTEXITCODE" }
    if (!$UpgradeFixture) { Set-ProcGlassSignature $msi }
} finally {
    Remove-Item -LiteralPath $licensePath -ErrorAction SilentlyContinue
}
