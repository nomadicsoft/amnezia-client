#requires -Version 5.1
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot '../windows-release-functions.ps1')
. (Join-Path $PSScriptRoot '../windows-release-settings.ps1')

function Assert-True {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
}
function Assert-Throws {
    param([scriptblock]$Action)
    $threw = $false
    try { & $Action } catch { $threw = $true }
    Assert-True $threw 'Expected failure.'
}
$directory = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $directory
$script:events = [Collections.Generic.List[string]]::new()
$script:failure = ''
$script:published = $null
$script:manifest = $null
$script:probe = ''
$settings = [pscustomobject]@{ transport='ssh'; sshTarget='test-host'; sshPort=0; certificateThumbprint=('b' * 40) }
function Assert-ReleaseSignature {
    param([string]$Path, [string]$Thumbprint)
    $script:events.Add('signature')
    if ($script:failure -eq 'signature') { throw 'Signature rejected' }
}
function Read-PublicRelease {
    param([string]$PublicBaseUrl, [string]$Channel = 'stable')
    Assert-True ($Channel -ceq $script:manifest.channel) 'Read the wrong update channel.'
    $script:events.Add('read')
    return $script:published
}
function Invoke-ReleaseCommand {
    param([string]$Command, [string[]]$Arguments)
    Assert-True ($Command -eq 'scp') 'Unexpected upload command.'
    Assert-True ($Arguments -contains 'StrictHostKeyChecking=yes' -and $Arguments -contains 'BatchMode=yes') 'SSH must use verified unattended authentication.'
    $script:events.Add('upload')
    if ($script:failure -eq 'upload') { throw 'Upload failed' }
}
function Invoke-ReleaseHost {
    param($Settings, [string]$Action, [string[]]$Values = @())
    $script:events.Add($Action)
    if ($script:failure -eq $Action) { throw "Failed $Action" }
    switch ($Action) {
        'prepare' { return [pscustomobject]@{session=('c' * 32); directory=('/srv/atmosvpn-releases/.incoming/' + ('c' * 32))} }
        'stage' {
            $channel = if ($Values.Count -gt 1) { $Values[1] } else { 'stable' }
            Assert-True ($channel -ceq $script:manifest.channel) 'Staged the wrong channel.'
            return [pscustomobject]@{version=$script:manifest.version; sha256=$script:manifest.installer.sha256} }
        'publish' {
            $channel = if ($Values.Count -gt 2) { $Values[2] } else { 'stable' }
            Assert-True ($channel -ceq $script:manifest.channel) 'Published the wrong channel.'
            if ($script:failure -ne 'public-manifest') { $script:published = $script:manifest }
            return [pscustomobject]@{published=$true; version=$script:manifest.version}
        }
        'probe' { $script:probe=$Values[0] }
    }
}
function Invoke-WebRequest {
    param([switch]$UseBasicParsing, $Uri, $OutFile, $MaximumRedirection, $TimeoutSec, $Headers)
    if ($Uri -match '/_setup/') {
        $script:events.Add('probe-download')
        if ($script:failure -eq 'probe-download') { throw 'Probe unavailable' }
        return [pscustomobject]@{StatusCode=200; Content=$script:probe}
    }
    if ($Uri -like '*/index.html') {
        $script:events.Add('verify-page')
        if ($script:failure -eq 'verify-page') { throw 'Download page unavailable' }
        $body = $script:manifest.commit + $script:manifest.installer.sha256 +
            'href="AtmosVPN_' + $script:manifest.version + '_windows_x64.exe"'
        if ($script:failure -eq 'wrong-page') { $body = 'wrong release' }
        return [pscustomobject]@{StatusCode=200; Content=$body}
    }
    $script:events.Add('verify-installer')
    if ($script:failure -eq 'verify-installer') { throw 'Installer unavailable' }
    [IO.File]::WriteAllText($OutFile, $(if ($script:failure -eq 'checksum') {'bad'} else {'installer-test-data'}))
}
try {
    $testProfileDirectory = Join-Path $directory 'profile'
    $config = Get-ReleaseConfigPath $directory '' $testProfileDirectory
    Assert-True ($config -eq (Join-Path $testProfileDirectory 'AtmosVPN/windows-release.json')) 'Default settings must live in the Windows profile.'
    $legacy = Join-Path $directory 'deploy/windows-release.local.json'
    $null = New-Item -ItemType Directory (Split-Path -Parent $legacy)
    [IO.File]::WriteAllText($legacy, '{}')
    Assert-True ((Get-ReleaseConfigPath $directory '' $testProfileDirectory) -eq $legacy) 'Legacy configuration was ignored.'
    $null = New-Item -ItemType Directory -Force (Split-Path -Parent $config)
    [IO.File]::WriteAllText($config, '{}')
    Assert-True ((Get-ReleaseConfigPath $directory '' $testProfileDirectory) -eq $config) 'Profile configuration should take precedence.'
    $arguments = @(Get-ReleaseSshArguments $settings)
    Assert-True (-not ($arguments -contains '-p')) 'An SSH alias must keep its configured port.'
    $settings.sshPort=2222
    Assert-True ((@(Get-ReleaseSshArguments $settings -Scp)) -contains '-P') 'SCP needs its own port argument.'
    $settings.sshPort=0
    foreach ($target in @('-oProxyCommand=bad', 'host;bad', 'user@host bad')) {
        Assert-Throws { Get-ReleaseSshArguments ([pscustomobject]@{sshTarget=$target;sshPort=22}) }
    }

    $installer = Join-Path $directory 'AtmosVPN_5.1.1.12_windows_x64.exe'
    [IO.File]::WriteAllText($installer, 'installer-test-data')
    $script:manifest = [pscustomobject]@{
        schema=1; product='AtmosVPN'; platform='windows-x64'; channel='stable'
        version='5.1.1.12'; commit=('a' * 40); releaseDate='2026-12-22'
        installer=[pscustomobject]@{
            url='https://atmoscompute.com/vpn/windows/releases/5.1.1.12/AtmosVPN_5.1.1.12_windows_x64.exe'
            size=(Get-Item $installer).Length
            sha256=(Get-FileHash $installer -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    }
    [IO.File]::WriteAllText((Join-Path $directory 'stable.json'), ($script:manifest | ConvertTo-Json -Depth 6))
    $url='https://atmoscompute.com/vpn/windows'
    Publish-ConfiguredRelease $settings $directory $url
    Assert-True (($script:events -join ',') -ceq 'signature,read,prepare,upload,stage,verify-installer,publish,read,discard') 'Incorrect SSH publication order.'
    foreach ($stage in @('signature', 'upload', 'stage', 'verify-installer', 'checksum', 'publish', 'public-manifest')) {
        $script:events.Clear(); $script:published=$null; $script:failure=$stage
        Assert-Throws { Publish-ConfiguredRelease $settings $directory $url }
        if ($stage -notin @('publish', 'public-manifest')) {
            Assert-True (-not $script:events.Contains('publish')) 'Published despite a failed preparation/verification step.'
        }
        if ($stage -ne 'signature') { Assert-True ($script:events.Contains('discard')) 'Failed uploads must clean their incoming session.' }
    }
    $script:failure=''; $script:published=$script:manifest; $script:events.Clear()
    Publish-ConfiguredRelease $settings $directory $url
    Assert-True (($script:events -join ',') -ceq 'signature,read') 'Repeat publication should not upload again.'
    $script:manifest.channel = 'manual'
    $script:manifest.installer.url = "$url/manual/5.1.1.12/AtmosVPN_5.1.1.12_windows_x64.exe"
    $script:manifest | Add-Member -NotePropertyName downloadPage -NotePropertyValue "$url/manual/5.1.1.12/index.html"
    [IO.File]::WriteAllText((Join-Path $directory 'manual.json'), ($script:manifest | ConvertTo-Json -Depth 6))
    $manualSettings = [pscustomobject]@{transport='ssh'; sshTarget='test-host'; sshPort=0}
    $script:failure=''; $script:published=$null; $script:events.Clear()
    Publish-ConfiguredRelease $manualSettings $directory $url -Manual
    Assert-True (($script:events -join ',') -ceq 'read,prepare,upload,stage,verify-installer,verify-page,publish,read,discard') 'Manual releases must verify installer and page before publishing metadata, without signing.'
    foreach ($stage in @('upload', 'stage', 'verify-installer', 'checksum', 'verify-page', 'wrong-page', 'publish', 'public-manifest')) {
        $script:events.Clear(); $script:published=$null; $script:failure=$stage
        Assert-Throws { Publish-ConfiguredRelease $manualSettings $directory $url -Manual }
        if ($stage -notin @('publish', 'public-manifest')) {
            Assert-True (-not $script:events.Contains('publish')) 'Published manual metadata after verification failed.'
        }
        Assert-True (-not $script:events.Contains('signature')) 'Manual publication must not require a certificate.'
        Assert-True ($script:events.Contains('discard')) 'Failed manual upload must clean its session.'
    }
    $script:failure=''; $script:published=$script:manifest; $script:events.Clear()
    Publish-ConfiguredRelease $manualSettings $directory $url -Manual
    Assert-True (($script:events -join ',') -ceq 'read') 'Identical manual release should not upload again.'
    Assert-Throws { Assert-ReleaseManifest $script:manifest $url }
    Assert-Throws { Publish-ConfiguredRelease ([pscustomobject]@{transport='s3'}) $directory $url -Manual }
    foreach ($failProbe in @('', 'probe-download')) {
        $script:failure=$failProbe; $script:events.Clear()
        if ($failProbe) { Assert-Throws { Test-ReleaseStorage $settings $url } }
        else { Test-ReleaseStorage $settings $url }
        Assert-True (($script:events -join ',') -ceq 'probe,probe-download,remove-probe') 'Setup probe must be cleaned after success and failure.'
    }
    foreach ($path in @('../setup-windows-release.ps1', '../windows-release-settings.ps1', '../release-windows.ps1')) {
        $tokens=$null; $errors=$null
        $null=[Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot $path), [ref]$tokens, [ref]$errors)
        Assert-True ($errors.Count -eq 0) "Syntax errors in $path"
    }
    $fixture = Join-Path $directory 'setup-fixture/deploy'
    $null = New-Item -ItemType Directory -Force $fixture
    foreach ($name in @('windows-release-functions.ps1', 'windows-release-settings.ps1')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot "../$name") -Destination $fixture
    }
    $setupSource = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../setup-windows-release.ps1') -Raw
    if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
        $setupSource = $setupSource.Replace('if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {', 'if ($false) {')
    }
    $setupScript = Join-Path $fixture 'setup-windows-release.ps1'
    [IO.File]::WriteAllText($setupScript, $setupSource)
    & {
        $global:AtmosVpnHostingSetupTest = @{ Events = [Collections.Generic.List[string]]::new(); Probe = '' }
        function ssh {
            $command = $args[-1]
            $global:LASTEXITCODE = 0
            if ($command -eq 'id -u') { return '0' }
            if ($command -like 'mktemp *') { return '/tmp/atmosvpn-setup-abcdefghij' }
            if ($command -like 'python3 */setup-release-server.py *') { return '{"configured":true}' }
            if ($command -like 'rm -rf -- /tmp/atmosvpn-setup-*') { return }
            if ($command -match 'release-host.py probe ([a-f0-9]+)$') {
                $global:AtmosVpnHostingSetupTest.Probe = $Matches[1]
                return '{"ok":true}'
            }
            if ($command -like '*release-host.py remove-probe *') { return '{"ok":true}' }
            throw 'Unexpected setup SSH command.'
        }
        function scp { $global:LASTEXITCODE = 0 }
        function Get-ChildItem {
            param($Path, [switch]$CodeSigningCert)
            $global:AtmosVpnHostingSetupTest.Events.Add('certificate-store')
        }
        function Invoke-WebRequest {
            param([switch]$UseBasicParsing, $Uri, $MaximumRedirection, $TimeoutSec, $Headers)
            return [pscustomobject]@{StatusCode=200; Content=$global:AtmosVpnHostingSetupTest.Probe}
        }
        function Register-ScheduledTask { throw 'Hosting setup must not create a release watcher.' }
        $hostingConfig = Join-Path $directory 'private-settings/windows-release.json'
        & $setupScript -SshTarget test-host -Config $hostingConfig
        $saved = Get-Content -LiteralPath $hostingConfig -Raw | ConvertFrom-Json
        Assert-True ($saved.transport -ceq 'ssh' -and $saved.certificateThumbprint -ceq '') 'Hosting must finish without a signing certificate.'
        Assert-True ($global:AtmosVpnHostingSetupTest.Events.Count -eq 0) 'Default hosting setup must not inspect the certificate store.'
        $saved.workDirectory = 'custom-build-directory'
        $saved.certificateThumbprint = 'b' * 40
        [IO.File]::WriteAllText($hostingConfig, ($saved | ConvertTo-Json))
        & $setupScript -Config $hostingConfig
        $savedAgain = Get-Content -LiteralPath $hostingConfig -Raw | ConvertFrom-Json
        Assert-True ($savedAgain.workDirectory -ceq $saved.workDirectory -and
            $savedAgain.certificateThumbprint -ceq $saved.certificateThumbprint) 'Rerunning hosting setup must preserve build and signing settings.'
        Assert-True ($global:AtmosVpnHostingSetupTest.Events.Count -eq 0) 'Existing signing settings must not require local certificate access during hosting setup.'
        $signingFailed = $false
        try { & $setupScript -Config $hostingConfig -ConfigureSigning }
        catch {
            if ($_.Exception.Message -notlike 'Hosting settings were saved, but no matching code-signing certificate*') { throw }
            $signingFailed = $true
        }
        Assert-True ($signingFailed -and $global:AtmosVpnHostingSetupTest.Events.Contains('certificate-store') -and
            (Test-Path -LiteralPath $hostingConfig)) 'Explicit signing failure must retain the successful hosting configuration.'
    }
    Write-Host 'PASS: SSH publication order and failures, setup probe cleanup, private configuration, SSH arguments, script syntax and hosting without signing or scheduling.'
} finally {
    Remove-Variable -Name AtmosVpnHostingSetupTest -Scope Global -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $directory -Recurse -Force
}
