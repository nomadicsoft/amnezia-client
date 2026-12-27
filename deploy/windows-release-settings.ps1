Set-StrictMode -Version Latest

function Get-ReleaseConfigPath {
    param([string]$Repository, [string]$Config, [string]$ProfileDirectory = $env:LOCALAPPDATA)
    if ($Config) { return [IO.Path]::GetFullPath($Config) }
    $profileConfig = Join-Path $ProfileDirectory 'AtmosVPN/windows-release.json'
    $legacyConfig = Join-Path $Repository 'deploy/windows-release.local.json'
    if (Test-Path -LiteralPath $profileConfig) { return $profileConfig }
    if (Test-Path -LiteralPath $legacyConfig) { return $legacyConfig }
    return $profileConfig
}

function Get-ReleaseSshArguments {
    param($Settings, [switch]$Scp)
    if ($Settings.sshTarget -cnotmatch '^[A-Za-z0-9][A-Za-z0-9_.@-]{0,253}$' -or
        $Settings.sshPort -lt 0 -or $Settings.sshPort -gt 65535) {
        throw 'Configure an SSH hostname or alias and a valid port with setup-windows-release.ps1.'
    }
    $portFlag = if ($Scp) { '-P' } else { '-p' }
    $arguments = @('-o', 'BatchMode=yes', '-o', 'StrictHostKeyChecking=yes')
    if ($Settings.sshPort -gt 0) { $arguments += @($portFlag, [string]$Settings.sshPort) }
    return $arguments
}

function Invoke-ReleaseSsh {
    param($Settings, [string]$Command)
    $arguments = @(Get-ReleaseSshArguments $Settings) + @($Settings.sshTarget, $Command)
    return Invoke-ReleaseCommand 'ssh' $arguments
}

function Invoke-ReleaseHost {
    param($Settings, [string]$Action, [string[]]$Values = @())
    foreach ($value in @($Action) + $Values) {
        if ($value -cnotmatch '^[a-zA-Z0-9_.-]+$') { throw 'Invalid release host argument.' }
    }
    $command = ('python3 /usr/local/lib/atmosvpn-release-host.py ' + ((@($Action) + $Values) -join ' '))
    $output = Invoke-ReleaseSsh $Settings $command
    return ($output -join "`n") | ConvertFrom-Json
}

function Test-ReleaseStorage {
    param($Settings, [string]$PublicBaseUrl)
    $probeId = [guid]::NewGuid().ToString('N')
    $null = Invoke-ReleaseHost $Settings 'probe' @($probeId)
    try {
        $response = Invoke-WebRequest -UseBasicParsing -Uri "$PublicBaseUrl/_setup/$probeId.txt" `
            -MaximumRedirection 0 -TimeoutSec 30 -Headers @{ 'Cache-Control' = 'no-cache' }
        if ($response.StatusCode -ne 200 -or $response.Content -cne $probeId) {
            throw 'The public download path did not return the server probe.'
        }
    } finally {
        $null = Invoke-ReleaseHost $Settings 'remove-probe' @($probeId)
    }
}

function Publish-ConfiguredRelease {
    param($Settings, [string]$Directory, [string]$PublicBaseUrl, [switch]$Manual)
    $channel = if ($Manual) { 'manual' } else { 'stable' }
    if ($Manual -and (-not $Settings.PSObject.Properties['transport'] -or $Settings.transport -cne 'ssh')) {
        throw 'Manual preview publishing requires the existing SSH hosting configuration.'
    }
    if (-not $Settings.PSObject.Properties['transport'] -or $Settings.transport -eq 's3') {
        Publish-WindowsRelease $Directory $Settings.remote $PublicBaseUrl $Settings.certificateThumbprint
        return
    }
    if ($Settings.transport -cne 'ssh') { throw 'Unsupported release transport.' }
    $manifestPath = Join-Path $Directory "$channel.json"
    $json = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8
    if ([Text.Encoding]::UTF8.GetByteCount($json) -gt 65536) { throw 'The release manifest exceeds 64 KiB.' }
    $manifest = $json | ConvertFrom-Json
    Assert-ReleaseManifest $manifest $PublicBaseUrl $channel
    $installer = Join-Path $Directory "AtmosVPN_$($manifest.version)_windows_x64.exe"
    Assert-ReleaseFile $installer $manifest
    if (-not $Manual) { Assert-ReleaseSignature $installer $Settings.certificateThumbprint }
    $published = Read-PublicRelease $PublicBaseUrl $channel
    if (Test-ReleaseAlreadyPublished $manifest $published) {
        Write-Host "Version $($manifest.version) is already published."
        return
    }
    $session = Invoke-ReleaseHost $Settings 'prepare'
    if ($session.session -cnotmatch '^[a-f0-9]{32}$' -or
        $session.directory -cne "/srv/atmosvpn-releases/.incoming/$($session.session)") {
        throw 'The SSH server returned an invalid upload destination.'
    }
    try {
        $arguments = @(Get-ReleaseSshArguments $Settings -Scp) +
            @($installer, $manifestPath, "$($Settings.sshTarget):$($session.directory)/")
        Invoke-ReleaseCommand 'scp' $arguments
        $stageValues = @($session.session)
        if ($Manual) { $stageValues += $channel }
        $staged = Invoke-ReleaseHost $Settings 'stage' $stageValues
        if ($staged.version -cne $manifest.version -or $staged.sha256 -cne $manifest.installer.sha256) {
            throw 'The server staged a different release.'
        }
        $verification = Join-Path $Directory 'public-installer-verification.tmp'
        try {
            Invoke-WebRequest -UseBasicParsing -Uri $manifest.installer.url -OutFile $verification `
                -MaximumRedirection 0 -TimeoutSec 900 -Headers @{ 'Cache-Control' = 'no-cache' }
            Assert-ReleaseFile $verification $manifest
        } finally {
            Remove-Item -LiteralPath $verification -ErrorAction SilentlyContinue
        }
        if ($Manual) {
            $page = Invoke-WebRequest -UseBasicParsing -Uri $manifest.downloadPage -MaximumRedirection 0 `
                -TimeoutSec 30 -Headers @{ 'Cache-Control' = 'no-cache' }
            $link = 'href="AtmosVPN_' + $manifest.version + '_windows_x64.exe"'
            if ($page.StatusCode -ne 200 -or -not $page.Content.Contains($manifest.commit) -or
                -not $page.Content.Contains($manifest.installer.sha256) -or -not $page.Content.Contains($link)) {
                throw 'The public download page does not match the release.'
            }
        }
        $publishValues = @($manifest.version, $manifest.installer.sha256)
        if ($Manual) { $publishValues += $channel }
        $result = Invoke-ReleaseHost $Settings 'publish' $publishValues
        if (-not $result.published -or $result.version -cne $manifest.version) {
            throw 'The server did not confirm manifest publication.'
        }
        $published = Read-PublicRelease $PublicBaseUrl $channel
        if ($null -eq $published -or -not (Test-ReleaseAlreadyPublished $manifest $published)) {
            throw 'Publication completed, but public manifest verification failed. Check hosting and caching before retrying.'
        }
        $downloadUrl = if ($Manual) { $manifest.downloadPage } else { $manifest.installer.url }
        Write-Host "Published AtmosVPN $($manifest.version): $downloadUrl"
    } finally {
        $null = Invoke-ReleaseHost $Settings 'discard' @($session.session)
    }
}
