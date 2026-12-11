# Run in a disposable Windows profile. Only remove products installed by this test.
param(
    [Parameter(Mandatory)][string]$Msi,
    [Parameter(Mandatory)][string]$Payload
)

$ErrorActionPreference = 'Stop'
$msiPath = (Resolve-Path -LiteralPath $Msi).Path
$installer = New-Object -ComObject WindowsInstaller.Installer
$upgradeCode = '{54AFBBAC-86DA-40E9-9677-DA4AD0F91576}'
$folder = Join-Path $env:LOCALAPPDATA 'Programs/ProcGlass'
$exe = Join-Path $folder 'procglass.exe'
$menu = Join-Path ([Environment]::GetFolderPath('Programs')) 'ProcGlass.lnk'
$startup = Join-Path ([Environment]::GetFolderPath('Startup')) 'ProcGlass.lnk'
$registry = 'HKCU:\Software\ProcGlass\Installer'
$owned = @($folder, $menu, $startup, $registry)

function Assert-CleanProfile {
    if ($installer.RelatedProducts($upgradeCode).Count() -ne 0) { throw 'ProcGlass is already registered' }
    foreach ($path in $owned) {
        if (Test-Path -LiteralPath $path) { throw "Expected an unused path at $path" }
    }
}

function Invoke-Installer([string]$operation, [string]$options) {
    $log = Join-Path ([IO.Path]::GetTempPath()) "ProcGlass-$([guid]::NewGuid()).log"
    $arguments = "$operation ""$msiPath"" /qn /norestart /l*v ""$log"" $options"
    $child = Start-Process msiexec.exe -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
    if ($child.ExitCode -ne 0) { throw "msiexec $operation returned $($child.ExitCode). See $log" }
    Remove-Item -LiteralPath $log
}

function Assert-Installation([bool]$autostart) {
    $products = $installer.RelatedProducts($upgradeCode)
    if ($products.Count() -ne 1) { throw 'Expected one installed ProcGlass product' }
    $code = $products.Item(0)
    if ($installer.ProductInfo($code, 'AssignmentType') -ne '0' -or
        $installer.ProductInfo($code, 'InstalledProductName') -ne 'ProcGlass' -or
        $installer.ProductInfo($code, 'VersionString') -ne (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion) {
        throw 'Incorrect per-user registration or version'
    }
    foreach ($file in Get-ChildItem -LiteralPath $Payload -File -Recurse) {
        $path = [IO.Path]::GetRelativePath((Resolve-Path -LiteralPath $Payload).Path, $file.FullName)
        if ((Get-FileHash -LiteralPath (Join-Path $folder $path)).Hash -ne (Get-FileHash -LiteralPath $file.FullName).Hash) {
            throw "Installed $path differs from the portable package"
        }
    }
    $shell = New-Object -ComObject WScript.Shell
    if ($shell.CreateShortcut($menu).TargetPath -ne $exe) { throw 'Incorrect Start menu shortcut' }
    if ((Test-Path -LiteralPath $startup) -ne $autostart -or
        ($autostart -and $shell.CreateShortcut($startup).TargetPath -ne $exe)) {
        throw 'Incorrect sign-in shortcut'
    }
}

Assert-CleanProfile
foreach ($autostart in @($false, $true)) {
    $options = if ($autostart) { 'ADDLOCAL=Monitor,Startup' } else { '' }
    Invoke-Installer '/i' $options
    try {
        Assert-Installation $autostart
    } finally {
        Invoke-Installer '/x' ''
    }
    Assert-CleanProfile
    Write-Output "Verified per-user installation and removal (startup=$autostart)"
}
