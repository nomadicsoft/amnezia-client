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
    param([string]$PublicBaseUrl)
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
        'stage' { return [pscustomobject]@{version=$script:manifest.version; sha256=$script:manifest.installer.sha256} }
        'publish' {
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
    Write-Host 'PASS: SSH publication order and failures, setup probe cleanup, private configuration, SSH arguments and script syntax.'
} finally {
    Remove-Item -LiteralPath $directory -Recurse -Force
}
