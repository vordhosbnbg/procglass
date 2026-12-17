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
$wix = $env:PROCGLASS_WIX_EXECUTABLE
$ui = $env:PROCGLASS_WIX_UI_EXTENSION
if (!$wix -and !$ui) {
    $wix = Join-Path $WixDir 'cli/tools/net6.0/any/wix.exe'
    $ui = Join-Path $WixDir 'ui/wixext5/WixToolset.UI.wixext.dll'
} elseif (!$wix -or !$ui -or ![IO.Path]::IsPathFullyQualified($wix) -or ![IO.Path]::IsPathFullyQualified($ui)) {
    throw 'Set both PROCGLASS_WIX_EXECUTABLE and PROCGLASS_WIX_UI_EXTENSION to absolute paths'
}
if (!(Test-Path -LiteralPath $wix -PathType Leaf) -or !(Test-Path -LiteralPath $ui -PathType Leaf)) {
    throw 'Missing WiX tools. Run tools/ci/stageWix.ps1 or provision the CLI and matching UI extension.'
}
$source = Join-Path $PSScriptRoot '../../packaging/windows/ProcGlass.wxs'
$msi = Join-Path $DistDir "procglass-$version-windows-x64.msi"
if ($UpgradeFixture) {
    # Exercise major upgrades without downloading or installing an arbitrary older release.
    $version = '0.0.0'
    $msi = Join-Path $DistDir 'upgrade-fixture.msi'
} else {
    Set-ProcGlassSignature $exe
    Set-ProcGlassSignature (Join-Path $payloadPath 'procglass-nvidia-sampler.exe')
}
$license = Get-Content -LiteralPath (Join-Path $payloadPath 'licenses/LICENSE') -Raw
$rtf = $license.Replace('\', '\\').Replace('{', '\{').Replace('}', '\}') -replace '\r?\n', '\par '
$licensePath = Join-Path ([System.IO.Path]::GetTempPath()) "ProcGlass-$([guid]::NewGuid()).rtf"
$banner = [IO.Path]::ChangeExtension($licensePath, 'banner.bmp')
$dialog = [IO.Path]::ChangeExtension($licensePath, 'dialog.bmp')

function Write-WizardBitmap([string]$path, [int]$height) {
    # WixUI reserves a white background for its text and places the navigation buttons below the image.
    $bitmap = [Drawing.Bitmap]::new(493, $height, [Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $canvas = $panel = $null
    try {
        $canvas = [Drawing.Graphics]::FromImage($bitmap)
        $canvas.Clear([Drawing.Color]::White)
        $canvas.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
        if ($height -eq 58) {
            $canvas.DrawImage($logo, 439, 7, 44, 44)
        } else {
            $panel = [Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(12, 40, 45))
            $canvas.FillRectangle($panel, 0, 0, 158, $height)
            $canvas.DrawImage($logo, 23, 48, 112, 112)
        }
        $bitmap.Save($path, [Drawing.Imaging.ImageFormat]::Bmp)
    } finally {
        if ($panel) { $panel.Dispose() }
        if ($canvas) { $canvas.Dispose() }
        $bitmap.Dispose()
    }
}

$logo = [Drawing.Image]::FromFile((Join-Path $BuildDir 'generated/icons/icon-256.png'))
try {
    Write-WizardBitmap $banner 58
    Write-WizardBitmap $dialog 312
    "{\rtf1\ansi\deff0{\fonttbl{\f0 Segoe UI;}}\f0\fs18 $rtf}" | Set-Content -LiteralPath $licensePath -Encoding ascii
    & $wix build $source -arch x64 -ext $ui -d "Version=$version" -d "Payload=$payloadPath" `
        -d "Icon=$icon" -d "License=$licensePath" -d "Banner=$banner" -d "Dialog=$dialog" -pdbtype none -wx -o $msi
    if ($LASTEXITCODE) { throw "WiX build failed with exit code $LASTEXITCODE" }
    if (!$UpgradeFixture) { Set-ProcGlassSignature $msi }
} finally {
    $logo.Dispose()
    Remove-Item -LiteralPath $licensePath, $banner, $dialog -ErrorAction SilentlyContinue
}
