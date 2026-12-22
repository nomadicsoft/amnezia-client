#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$SshTarget,
    [ValidateRange(0, 65535)][int]$SshPort = 0,
    [string]$NginxSite,
    [string]$Config,
    [string]$CertificateThumbprint,
    [switch]$CertificateRequiresUi,
    [switch]$EnableSchedule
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
$issues = [Collections.Generic.List[string]]::new()
foreach ($tool in @('git', 'cmake', 'conan')) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        $issues.Add("$tool is not on PATH. Use the same developer terminal as the working AtmosVPN build.")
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
    $issues.Add('Install a trusted code-signing certificate with its private key for this Windows account, then rerun setup.')
}
if ($PSBoundParameters.ContainsKey('CertificateRequiresUi')) {
    $settings.certificateRequiresUi = [bool]$CertificateRequiresUi
}
$null = New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Config)
[IO.File]::WriteAllText($Config, ($settings | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
Write-Host "Saved release settings: $Config"
if ($issues.Count) {
    foreach ($issue in $issues) { Write-Warning $issue }
    throw 'Available configuration was saved. Complete the listed local steps and rerun setup.'
}
if ($EnableSchedule) {
    if ($settings.certificateRequiresUi) { throw 'Interactive signing cannot run unattended. Keep manual publication.' }
    $script = Join-Path $PSScriptRoot 'release-windows.ps1'
    $arguments = '-NoProfile -File "' + $script + '" -Ref latest-windows-tag -Publish -Config "' + $Config + '"'
    $action = New-ScheduledTaskAction -Execute 'powershell.exe' -Argument $arguments -WorkingDirectory $repo
    $trigger = New-ScheduledTaskTrigger -Once -At (Get-Date).AddMinutes(1) -RepetitionInterval (New-TimeSpan -Minutes 15)
    $principal = New-ScheduledTaskPrincipal -UserId ([Security.Principal.WindowsIdentity]::GetCurrent().Name) -LogonType Interactive
    $taskSettings = New-ScheduledTaskSettingsSet -MultipleInstances IgnoreNew -StartWhenAvailable -ExecutionTimeLimit (New-TimeSpan -Hours 12)
    $null = Register-ScheduledTask -TaskName 'AtmosVPN Windows releases' -Action $action -Trigger $trigger `
        -Principal $principal -Settings $taskSettings -Force
    Write-Host 'Scheduled release-tag checks every 15 minutes while this account is logged on.'
}
Write-Host 'Setup complete. Build the first release with deploy/release-windows.ps1 and an unused four-part version.'
