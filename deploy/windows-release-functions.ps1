Set-StrictMode -Version Latest

function Invoke-ReleaseCommand {
    param([string]$Command, [string[]]$Arguments)
    & $Command @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Command failed with exit code $LASTEXITCODE."
    }
}

function Assert-ReleaseVersion {
    param([string]$Version)
    if ($Version -notmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){3}$') {
        throw 'Use a four-part numeric version, for example 5.1.1.12.'
    }
    foreach ($part in $Version.Split('.')) {
        if ([int]$part -gt 65535) { throw 'Version components cannot exceed 65535.' }
    }
}

function Assert-ReleaseManifest {
    param($Manifest, [string]$PublicBaseUrl, [ValidateSet('stable', 'manual')][string]$Channel = 'stable')
    Assert-ReleaseVersion $Manifest.version
    $name = "AtmosVPN_$($Manifest.version)_windows_x64.exe"
    $folder = if ($Channel -eq 'manual') { 'manual' } else { 'releases' }
    $expected = "$($PublicBaseUrl.TrimEnd('/'))/$folder/$($Manifest.version)/$name"
    if ($Manifest.schema -ne 1 -or $Manifest.product -cne 'AtmosVPN' -or
        $Manifest.platform -cne 'windows-x64' -or $Manifest.channel -cne $Channel -or
        $Manifest.commit -cnotmatch '^[a-f0-9]{40}$' -or
        $Manifest.installer.url -cne $expected -or
        $Manifest.installer.sha256 -cnotmatch '^[a-f0-9]{64}$' -or
        $Manifest.installer.size -lt 1 -or $Manifest.installer.size -gt 2147483648 -or
        [long]$Manifest.installer.size -ne $Manifest.installer.size) {
        throw 'Invalid release manifest.'
    }
    if ($Channel -eq 'manual' -and
        $Manifest.downloadPage -cne "$($PublicBaseUrl.TrimEnd('/'))/manual/$($Manifest.version)/index.html") {
        throw 'Invalid manual download page.'
    }
    $null = [datetime]::ParseExact($Manifest.releaseDate, 'yyyy-MM-dd', [cultureinfo]::InvariantCulture)
}

function Assert-ReleaseFile {
    param([string]$Path, $Manifest)
    if ((Get-Item -LiteralPath $Path).Length -ne $Manifest.installer.size -or
        (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() -cne $Manifest.installer.sha256) {
        throw 'Installer size or SHA-256 does not match the release manifest.'
    }
}

function Assert-ReleaseSignature {
    param([string]$Path, [string]$Thumbprint)
    $signature = Get-AuthenticodeSignature -LiteralPath $Path
    if ($signature.Status -ne 'Valid' -or $null -eq $signature.SignerCertificate -or
        $signature.SignerCertificate.Thumbprint -ne $Thumbprint) {
        throw 'The installer must have a valid signature from the configured release certificate.'
    }
}

function Read-PublicRelease {
    param([string]$PublicBaseUrl, [ValidateSet('stable', 'manual')][string]$Channel = 'stable')
    try {
        $response = Invoke-WebRequest -UseBasicParsing -Uri "$($PublicBaseUrl.TrimEnd('/'))/$Channel.json" `
            -Headers @{ 'Cache-Control' = 'no-cache' } -MaximumRedirection 0 -TimeoutSec 30
    } catch {
        if ($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 404) { return $null }
        throw
    }
    if ($response.RawContentLength -gt 65536) { throw 'The public manifest is too large.' }
    $manifest = $response.Content | ConvertFrom-Json
    Assert-ReleaseManifest $manifest $PublicBaseUrl $Channel
    return $manifest
}

function Test-ReleaseAlreadyPublished {
    param($Candidate, $Published)
    if ($null -eq $Published) { return $false }
    if ([version]$Published.version -gt [version]$Candidate.version) {
        throw 'Refusing to replace a newer public release.'
    }
    if ([version]$Published.version -eq [version]$Candidate.version) {
        if ($Published.commit -cne $Candidate.commit -or
            $Published.installer.sha256 -cne $Candidate.installer.sha256 -or
            $Published.installer.size -ne $Candidate.installer.size) {
            throw 'This version is already published with different contents. Choose a higher version.'
        }
        return $true
    }
    return $false
}

function Publish-WindowsRelease {
    param([string]$Directory, [string]$Remote, [string]$PublicBaseUrl, [string]$Thumbprint)
    $manifestPath = Join-Path $Directory 'stable.json'
    $json = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8
    if ([Text.Encoding]::UTF8.GetByteCount($json) -gt 65536) { throw 'The release manifest exceeds the app limit of 64 KiB.' }
    $manifest = $json | ConvertFrom-Json
    Assert-ReleaseManifest $manifest $PublicBaseUrl
    $name = "AtmosVPN_$($manifest.version)_windows_x64.exe"
    $installer = Join-Path $Directory $name
    Assert-ReleaseFile $installer $manifest
    Assert-ReleaseSignature $installer $Thumbprint
    $published = Read-PublicRelease $PublicBaseUrl
    if (Test-ReleaseAlreadyPublished $manifest $published) {
        Write-Host "Version $($manifest.version) is already published."
        return
    }
    $prefix = "$($Remote.TrimEnd('/'))/releases/$($manifest.version)"
    Invoke-ReleaseCommand 'rclone' @('copyto', $installer, "$prefix/$name", '--immutable', '--metadata',
        '--metadata-set', 'cache-control=public, max-age=31536000, immutable')

    $verification = Join-Path $Directory 'public-installer-verification.tmp'
    try {
        Invoke-WebRequest -UseBasicParsing -Uri $manifest.installer.url -OutFile $verification `
            -Headers @{ 'Cache-Control' = 'no-cache' } -MaximumRedirection 0 -TimeoutSec 900
        Assert-ReleaseFile $verification $manifest
    } finally {
        Remove-Item -LiteralPath $verification -ErrorAction SilentlyContinue
    }

    Invoke-ReleaseCommand 'rclone' @('copyto', $manifestPath, "$prefix/manifest.json", '--immutable', '--metadata',
        '--metadata-set', 'cache-control=public, max-age=31536000, immutable')
    $published = Read-PublicRelease $PublicBaseUrl
    if (Test-ReleaseAlreadyPublished $manifest $published) { return }
    Invoke-ReleaseCommand 'rclone' @('copyto', $manifestPath, "$($Remote.TrimEnd('/'))/stable.json", '--metadata',
        '--metadata-set', 'cache-control=no-store')
    $published = Read-PublicRelease $PublicBaseUrl
    if ($null -eq $published -or -not (Test-ReleaseAlreadyPublished $manifest $published)) {
        throw 'Manifest upload completed, but public verification failed. Check hosting and caching before retrying.'
    }
    Write-Host "Published AtmosVPN $($manifest.version): $($manifest.installer.url)"
}
