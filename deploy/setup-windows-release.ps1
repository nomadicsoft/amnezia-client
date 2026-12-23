#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$SshTarget,
    [ValidateRange(0, 65535)][int]$SshPort = 0,
    [string]$NginxSite,
    [string]$Config,
    [string]$CertificateThumbprint,
    [switch]$CertificateRequiresUi,
    [switch]$ConfigureSigning
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'windows-release-functions.ps1')
. (Join-Path $PSScriptRoot 'windows-release-settings.ps1')
if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    throw 'Run this setup on the Windows build machine under the account that will publish releases.'
}
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Config = Get-ReleaseConfigPath $repo $Config
if ($Config.StartsWith($repo + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase) -and
    $Config -ne (Join-Path $repo 'deploy/windows-release.local.json')) {
    throw 'Keep machine-specific release settings outside the public repository.'
}
$settings = if (Test-Path -LiteralPath $Config) {
    Get-Content -LiteralPath $Config -Raw -Encoding UTF8 | ConvertFrom-Json
} else {
    [pscustomobject]@{
        workDirectory = '%LOCALAPPDATA%\AtmosVPN\releases'
        transport = 'ssh'
        sshTarget = ''
        sshPort = 0
        certificateSubject = ''
        certificateThumbprint = ''
        certificateRequiresUi = $false
    }
}
if (-not $settings.PSObject.Properties['transport'] -or $settings.transport -cne 'ssh') {
    throw 'The existing configuration uses another upload method. Use -Config with a new filename to set up SSH.'
}
if ($SshTarget) { $settings.sshTarget = $SshTarget }
if ($PSBoundParameters.ContainsKey('SshPort')) { $settings.sshPort = $SshPort }
if (-not $settings.sshTarget) {
    $settings.sshTarget = Read-Host 'Existing SSH alias or user@hostname for the atmoscompute.com web server'
}
$null = Get-ReleaseSshArguments $settings
foreach ($tool in @('ssh', 'scp')) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw 'Enable the Windows OpenSSH Client optional feature, then rerun setup.'
    }
}
if ($NginxSite -and $NginxSite -cnotmatch '^/[A-Za-z0-9_./-]+$') { throw 'Invalid nginx site path.' }
$uid = (Invoke-ReleaseSsh $settings 'id -u').Trim()
if ($uid -notmatch '^[0-9]+$') { throw 'SSH login did not return a user ID.' }
$sudo = if ($uid -eq '0') { '' } else { 'sudo -n ' }
$temporary = (Invoke-ReleaseSsh $settings 'mktemp -d /tmp/atmosvpn-setup-XXXXXXXXXX').Trim()
if ($temporary -cnotmatch '^/tmp/atmosvpn-setup-[a-zA-Z0-9]{10}$') { throw 'SSH returned an unexpected temporary directory.' }
try {
    $arguments = @(Get-ReleaseSshArguments $settings -Scp) + @(
        (Join-Path $PSScriptRoot 'setup-release-server.py'),
        (Join-Path $PSScriptRoot 'windows-release-host.py'),
        "$($settings.sshTarget):$temporary/"
    )
    Invoke-ReleaseCommand 'scp' $arguments
    $command = "${sudo}python3 $temporary/setup-release-server.py --helper $temporary/windows-release-host.py"
    if ($NginxSite) { $command += " --nginx-site $NginxSite" }
    $result = ((Invoke-ReleaseSsh $settings $command) -join "`n") | ConvertFrom-Json
    if (-not $result.configured) { throw 'The web server did not confirm setup.' }
} finally {
    $null = Invoke-ReleaseSsh $settings "rm -rf -- $temporary"
}
Test-ReleaseStorage $settings 'https://atmoscompute.com/vpn/windows'
Write-Host 'SSH access, web-server configuration and the public download path are verified.'

$signingIssue = $null
if ($ConfigureSigning -or $PSBoundParameters.ContainsKey('CertificateThumbprint') -or
    $PSBoundParameters.ContainsKey('CertificateRequiresUi')) {
    if (-not $CertificateThumbprint) { $CertificateThumbprint = $settings.certificateThumbprint }
    $certificates = @(Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert | Where-Object {
        $_.HasPrivateKey -and $_.NotBefore -le (Get-Date) -and $_.NotAfter -gt (Get-Date)
    })
    $certificate = $null
    if ($CertificateThumbprint) {
        $certificate = $certificates | Where-Object { $_.Thumbprint -eq $CertificateThumbprint } | Select-Object -First 1
    } elseif ($certificates.Count -eq 1) {
        $certificate = $certificates[0]
    } elseif ($certificates.Count -gt 1) {
        for ($i = 0; $i -lt $certificates.Count; $i++) {
            Write-Host "$($i + 1): $($certificates[$i].Subject) (expires $($certificates[$i].NotAfter.ToShortDateString()))"
        }
        $choice = Read-Host 'Select the signing certificate number, or press Enter to configure it later'
        $index = 0
        if ([int]::TryParse($choice, [ref]$index) -and $index -ge 1 -and $index -le $certificates.Count) {
            $certificate = $certificates[$index - 1]
        }
    }
    if ($certificate) {
        $settings.certificateSubject = $certificate.GetNameInfo([Security.Cryptography.X509Certificates.X509NameType]::SimpleName, $false)
        $settings.certificateThumbprint = $certificate.Thumbprint
    } else {
        $signingIssue = 'Hosting settings were saved, but no matching code-signing certificate is available for this Windows account.'
    }
    if ($PSBoundParameters.ContainsKey('CertificateRequiresUi')) {
        $settings.certificateRequiresUi = [bool]$CertificateRequiresUi
    }
}
$null = New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Config)
[IO.File]::WriteAllText($Config, ($settings | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
Write-Host "Saved release settings: $Config"
if ($signingIssue) { throw $signingIssue }
Write-Host 'Download hosting setup complete. Builds are manual; signing can be configured later with -ConfigureSigning.'
