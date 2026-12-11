# Run once before offline packaging. Nothing is installed into the user profile.
param([string]$WixDir = 'build/tools/wix-5.0.2')

$ErrorActionPreference = 'Stop'
$null = New-Item -ItemType Directory -Force -Path $WixDir
function Expand-WixToolPackage([string]$name, [string]$folder, [string]$digest) {
    $archive = Join-Path $WixDir "$folder.nupkg"
    $uri = "https://api.nuget.org/v3-flatcontainer/$name/5.0.2/$name.5.0.2.nupkg"
    Invoke-WebRequest -Uri $uri -OutFile $archive
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $digest) {
        throw "$name package checksum mismatch"
    }
    Expand-Archive -LiteralPath $archive -DestinationPath (Join-Path $WixDir $folder) -Force
}
Expand-WixToolPackage wix cli 'f30ef0c74e2a986126539c5780be93ac24e8136eaf723b1937b26272703ae173'
Expand-WixToolPackage wixtoolset.ui.wixext ui '5ef2c707614b9f70b6bbadd2d4abcb4124efee215e9b16bfbc80113079a604c7'
