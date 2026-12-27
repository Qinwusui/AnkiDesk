param($InputStream, [string]$Operation, [string]$SignTool, [string]$Thumbprint, [string]$TimestampUrl)
$ErrorActionPreference = 'Stop'
$tool = Get-Item -LiteralPath $SignTool
if ($tool.PSIsContainer -or $tool.Name -ine 'signtool.exe') { throw 'Expected Windows SDK signtool.exe' }

if ($Operation -ne 'verify') {
    $cert = Get-Item -LiteralPath "Cert:\CurrentUser\My\$Thumbprint"
    $now = Get-Date
    if (!$cert.HasPrivateKey -or $cert.NotBefore -gt $now -or $cert.NotAfter -lt $now -or
        $cert.EnhancedKeyUsageList.ObjectId -notcontains '1.3.6.1.5.5.7.3.3') {
        throw 'A current code signing identity with its private key is required'
    }
}
if ($Operation -eq 'preflight') { return }

$dir = Join-Path ([IO.Path]::GetTempPath()) ('ankidesk-sign-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -Path $dir -ItemType Directory
try {
    $file = Join-Path $dir 'AnkiDesk.exe'
    $stream = [IO.File]::Open($file, [IO.FileMode]::CreateNew)
    try { $InputStream.CopyTo($stream) } finally { $stream.Dispose() }
    if ($Operation -eq 'sign') {
        $result = & $tool.FullName sign /sha1 $Thumbprint /fd SHA256 /tr $TimestampUrl /td SHA256 /d AnkiDesk $file 2>&1
        if ($LASTEXITCODE -ne 0) { throw "SignTool sign failed ($LASTEXITCODE): $result" }
    }
    $result = & $tool.FullName verify /pa /all /tw $file 2>&1
    if ($LASTEXITCODE -ne 0) { throw "SignTool verify failed ($LASTEXITCODE): $result" }
    $signature = Get-AuthenticodeSignature -LiteralPath $file
    if ($signature.Status -ne 'Valid' -or $signature.SignatureType -ne 'Authenticode' -or
        $signature.SignerCertificate.Thumbprint -ine $Thumbprint -or !$signature.TimeStamperCertificate) {
        throw 'Expected an embedded, timestamped signature from the configured publisher'
    }
    if ($Operation -eq 'sign') {
        $signed = [IO.File]::OpenRead($file)
        try { $signed.CopyTo([Console]::OpenStandardOutput()) } finally { $signed.Dispose() }
    }
} finally {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
