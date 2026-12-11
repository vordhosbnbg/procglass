# Signing is opt-in. The key stays with the current user's certificate provider.
function Assert-ProcGlassSignature([string]$path) {
    if (!$env:PROCGLASS_SIGNING_THUMBPRINT) { return }
    $signature = Get-AuthenticodeSignature -LiteralPath $path
    if ($signature.Status -ne 'Valid' -or
        $signature.SignerCertificate.Thumbprint -ne $env:PROCGLASS_SIGNING_THUMBPRINT -or
        !$signature.TimeStamperCertificate) {
        throw "Expected a trusted, timestamped signature from the configured signer on $path"
    }
}

function Set-ProcGlassSignature([string]$path) {
    $thumbprint = $env:PROCGLASS_SIGNING_THUMBPRINT
    $timestamp = $env:PROCGLASS_TIMESTAMP_URL
    if (!$thumbprint -and !$timestamp) { return }
    if ($thumbprint -notmatch '^[a-fA-F0-9]{40}$' -or $timestamp -notmatch '^https?://\S+$') {
        throw 'Set both PROCGLASS_SIGNING_THUMBPRINT and PROCGLASS_TIMESTAMP_URL to sign packages'
    }
    & signtool.exe sign /sha1 $thumbprint /fd SHA256 /tr $timestamp /td SHA256 $path
    if ($LASTEXITCODE) { throw "SignTool failed for $path" }
    Assert-ProcGlassSignature $path
}
