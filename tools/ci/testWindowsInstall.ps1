# Run in a disposable Windows profile. Only remove products installed by this test.
param(
    [Parameter(Mandatory)][string]$Msi,
    [Parameter(Mandatory)][string]$Payload,
    [string]$PreviousMsi,
    [switch]$RunTray
)

$ErrorActionPreference = 'Stop'
$msiPath = (Resolve-Path -LiteralPath $Msi).Path
if ($PreviousMsi) { $PreviousMsi = (Resolve-Path -LiteralPath $PreviousMsi).Path }
if ($RunTray -and (!$PreviousMsi -or (Get-Process procglass -ErrorAction SilentlyContinue))) {
    throw 'The running upgrade check requires an older installer and no ProcGlass session'
}
$installer = New-Object -ComObject WindowsInstaller.Installer
$upgradeCode = '{54AFBBAC-86DA-40E9-9677-DA4AD0F91576}'
$folder = Join-Path $env:LOCALAPPDATA 'Programs/ProcGlass'
$exe = Join-Path $folder 'procglass.exe'
$menu = Join-Path ([Environment]::GetFolderPath('Programs')) 'ProcGlass.lnk'
$startup = Join-Path ([Environment]::GetFolderPath('Startup')) 'ProcGlass.lnk'
$registry = 'HKCU:\Software\ProcGlass\Installer'
$owned = @($folder, $menu, $startup, $registry)
$settingsDir = Join-Path $env:LOCALAPPDATA 'ProcGlass'
$settings = Join-Path $settingsDir 'settings.ini'
$fixture = "[Desktop]`nStartMinimizedInTray=true`n[Graphs]`nPeakLabels=2`n"
if ($PreviousMsi -and (Test-Path -LiteralPath $settingsDir)) { throw "Expected an unused path at $settingsDir" }

function Assert-CleanProfile {
    if ($installer.RelatedProducts($upgradeCode).Count() -ne 0) { throw 'ProcGlass is already registered' }
    foreach ($path in $owned) {
        if (Test-Path -LiteralPath $path) { throw "Expected an unused path at $path" }
    }
}

function Invoke-Installer([string]$operation, [string]$package, [string]$options, [switch]$downgrade) {
    $log = Join-Path ([IO.Path]::GetTempPath()) "ProcGlass-$([guid]::NewGuid()).log"
    $arguments = "$operation ""$package"" /qn /norestart /l*v ""$log"" $options"
    $child = Start-Process msiexec.exe -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
    if ($downgrade) {
        if ($child.ExitCode -ne 1603 -or !(Select-String -LiteralPath $log -SimpleMatch 'A newer version of ProcGlass is already installed.')) {
            throw "Expected downgrade rejection. See $log"
        }
    } elseif ($child.ExitCode -ne 0) {
        throw "msiexec $operation returned $($child.ExitCode). See $log"
    }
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
    $root = (Resolve-Path -LiteralPath $Payload).Path
    $files = Get-ChildItem -LiteralPath $root -File -Recurse
    if ((Get-ChildItem -LiteralPath $folder -File -Recurse).Count -ne $files.Count) {
        throw 'Unexpected installed file count'
    }
    foreach ($file in $files) {
        $path = [IO.Path]::GetRelativePath($root, $file.FullName)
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

function Test-InstallCycle([bool]$autostart, [bool]$upgrade) {
    Assert-CleanProfile
    $options = if ($autostart) { 'ADDLOCAL=Monitor,Startup' } else { '' }
    $initial = if ($upgrade) { $PreviousMsi } else { $msiPath }
    Invoke-Installer '/i' $initial $options
    try {
        if ($upgrade) {
            if ($RunTray) {
                $tray = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru
                if (!$tray.WaitForInputIdle(10000) -or $tray.WaitForExit(1500)) {
                    throw 'The installed tray did not start'
                }
            }
            Invoke-Installer '/i' $msiPath
            if ($RunTray -and (!$tray.WaitForExit(5000) -or $tray.ExitCode -ne 0)) {
                throw 'Expected a clean tray exit during upgrade'
            }
            if ((Get-Content -LiteralPath $settings -Raw) -cne $fixture) { throw 'Upgrade changed preferences' }
            Assert-Installation $autostart
            Invoke-Installer '/i' $PreviousMsi -downgrade
        }
        Assert-Installation $autostart
    } finally {
        $products = $installer.RelatedProducts($upgradeCode)
        if ($products.Count() -eq 1) { Invoke-Installer '/x' $products.Item(0) }
    }
    Assert-CleanProfile
    Write-Output "Verified per-user installation and removal (startup=$autostart, upgrade=$upgrade)"
}

Test-InstallCycle $false $false
Test-InstallCycle $true $false
if ($PreviousMsi) {
    $null = New-Item -ItemType Directory -Path $settingsDir
    try {
        $null = New-Item -ItemType File -Path $settings -Value $fixture
        foreach ($autostart in @($false, $true)) {
            Test-InstallCycle $autostart $true
            if ((Get-Content -LiteralPath $settings -Raw) -cne $fixture) { throw 'Preferences changed' }
        }
    } finally {
        if ((Test-Path -LiteralPath $settings) -and (Get-Content -LiteralPath $settings -Raw) -ceq $fixture) {
            Remove-Item -LiteralPath $settings
        }
        [IO.Directory]::Delete($settingsDir, $false)
    }
}
