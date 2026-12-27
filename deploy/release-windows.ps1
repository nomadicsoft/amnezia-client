#requires -Version 5.1
[CmdletBinding(DefaultParameterSetName = 'Build')]
param(
    [Parameter(ParameterSetName = 'Build')][string]$Ref = 'origin/dev',
    [Parameter(ParameterSetName = 'Build')][string]$Version,
    [Parameter(ParameterSetName = 'Build')][string]$Notes,
    [Parameter(ParameterSetName = 'Build')][switch]$Publish,
    [Parameter(ParameterSetName = 'Build')][switch]$SkipTests,
    [Parameter(Mandatory, ParameterSetName = 'Prepared')][string]$PreparedRelease,
    [string]$Config,
    [switch]$Manual
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'windows-release-functions.ps1')
. (Join-Path $PSScriptRoot 'windows-release-settings.ps1')

if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    throw 'Build and publish releases from the Windows build machine.'
}
if ($SkipTests -and -not $Manual) {
    throw '-SkipTests is only available for manual preview releases.'
}
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$Config = Get-ReleaseConfigPath $repo $Config
if (-not (Test-Path -LiteralPath $Config)) {
    throw 'Run deploy/setup-windows-release.ps1 once on this Windows account before publishing releases.'
}
$settings = Get-Content -LiteralPath $Config -Raw -Encoding UTF8 | ConvertFrom-Json
$publicBaseUrl = 'https://atmoscompute.com/vpn/windows'
$channel = if ($Manual) { 'manual' } else { 'stable' }
$folder = if ($Manual) { 'manual' } else { 'releases' }
if ($Manual -and (-not $settings.PSObject.Properties['transport'] -or $settings.transport -cne 'ssh')) {
    throw 'Manual preview publishing requires the existing SSH hosting configuration.'
}
if (-not $Manual -and ($settings.certificateThumbprint -notmatch '^[a-fA-F0-9]{40}$' -or
    [string]::IsNullOrWhiteSpace($settings.certificateSubject))) {
    throw 'Run setup-windows-release.ps1 -ConfigureSigning before building or publishing a signed release.'
}
$work = [Environment]::ExpandEnvironmentVariables($settings.workDirectory)
if (-not [IO.Path]::IsPathRooted($work)) { throw 'workDirectory must be an absolute path.' }
$null = New-Item -ItemType Directory -Force -Path $work
$lock = [IO.File]::Open((Join-Path $work 'release.lock'), [IO.FileMode]::OpenOrCreate,
                       [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
$checkout = $null
$previousEnvironment = @{}
try {
    if ($PSCmdlet.ParameterSetName -eq 'Prepared') {
        Publish-ConfiguredRelease $settings (Resolve-Path $PreparedRelease).Path $publicBaseUrl -Manual:$Manual
        return
    }
    Invoke-ReleaseCommand 'git' @('-C', $repo, 'fetch', '--prune', '--tags', 'origin')
    if ($Ref -eq 'latest-windows-tag') {
        $tags = @(Invoke-ReleaseCommand 'git' @('-C', $repo, 'tag', '--list', 'windows/v*'))
        $tags = @($tags | Where-Object { $_ -match '^windows/v[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$' } |
            Sort-Object { [version]($_ -replace '^windows/v', '') } -Descending)
        if ($tags.Count -eq 0) { throw 'No windows/vX.Y.Z.W release tag was found.' }
        $Ref = $tags[0]
    }
    if ($Ref -match '^windows/v(.+)$') {
        $tagVersion = $Matches[1]
        if ([string]::IsNullOrWhiteSpace($Version)) { $Version = $tagVersion }
        elseif ($Version -cne $tagVersion) { throw 'The requested version must match the Windows release tag.' }
    }
    Assert-ReleaseVersion $Version
    $commit = (Invoke-ReleaseCommand 'git' @('-C', $repo, 'rev-parse', '--verify', '--end-of-options', "$Ref^{commit}")).Trim()
    if ($commit -cnotmatch '^[a-f0-9]{40}$') { throw 'Git did not resolve a full commit ID.' }
    if ($Publish) {
        $published = Read-PublicRelease $publicBaseUrl $channel
        if ($published -and [version]$published.version -ge [version]$Version) {
            if ($published.version -ceq $Version -and $published.commit -ceq $commit) {
                Write-Host "Version $Version from $commit is already published."
                return
            }
            throw 'Choose a version newer than the current public release.'
        }
    }

    $run = Join-Path $work ("$Version-$($commit.Substring(0, 7))-" + [guid]::NewGuid().ToString('N'))
    $checkout = Join-Path $run 'source'
    $artifactDirectory = Join-Path $run 'release'
    $null = New-Item -ItemType Directory -Force -Path $artifactDirectory
    Invoke-ReleaseCommand 'git' @('-C', $repo, 'worktree', 'add', '--detach', $checkout, $commit)
    Invoke-ReleaseCommand 'git' @('-C', $checkout, 'submodule', 'update', '--init', '--recursive')
    if (-not (Test-Path -LiteralPath (Join-Path $checkout 'client/core/network/appUpdateClient.cpp'))) {
        throw 'The selected commit predates the AtmosVPN update workflow.'
    }
    foreach ($name in @('AMNEZIAVPN_VERSION', 'AMNEZIA_BUILD_TESTS', 'AMNEZIA_RUN_TESTS',
                         'SIGNTOOL_SUBJECT_NAME', 'SIGNTOOL_CERT_HAS_UI')) {
        $previousEnvironment[$name] = [Environment]::GetEnvironmentVariable($name, 'Process')
    }
    $env:AMNEZIAVPN_VERSION = $Version
    $env:AMNEZIA_BUILD_TESTS = if ($SkipTests) { 'OFF' } else { 'ON' }
    $env:AMNEZIA_RUN_TESTS = $env:AMNEZIA_BUILD_TESTS
    if ($SkipTests) {
        Write-Host 'Manual preview: C++ tests are skipped. Release-script checks and publication verification still run.'
    }
    $env:SIGNTOOL_SUBJECT_NAME = if ($Manual) { '' } else { $settings.certificateSubject }
    $env:SIGNTOOL_CERT_HAS_UI = if (-not $Manual -and $settings.certificateRequiresUi) { 'true' } else { '' }
    Push-Location $checkout
    try {
        & (Join-Path $checkout 'deploy/tests/windows-release.tests.ps1')
        & (Join-Path $PSScriptRoot 'tests/windows-setup.tests.ps1')
        & (Join-Path $PSScriptRoot 'tests/windows-manual-release.tests.ps1')
        & (Join-Path $checkout 'deploy/build.bat') -arch x64 -i ifw
        if ($LASTEXITCODE -ne 0) { throw "Windows build, tests or packaging failed (exit $LASTEXITCODE)." }
    } finally {
        Pop-Location
    }
    $build = Join-Path $checkout 'deploy/build'
    $cache = Get-Content -LiteralPath (Join-Path $build 'CMakeCache.txt') -Raw
    if ($cache -notmatch "(?m)^AMNEZIAVPN_VERSION:STRING=$([regex]::Escape($Version))\r?$") {
        throw 'The configured build version differs from the release version.'
    }
    $name = "AtmosVPN_${Version}_windows_x64.exe"
    $installer = Join-Path $artifactDirectory $name
    Copy-Item -LiteralPath (Join-Path $build $name) -Destination $installer
    if (-not $Manual) { Assert-ReleaseSignature $installer $settings.certificateThumbprint }
    $changes = @()
    if ($Notes) { $changes = @(Get-Content -LiteralPath $Notes -Encoding UTF8 | Where-Object { -not [string]::IsNullOrWhiteSpace($_) }) }
    $manifest = [ordered]@{
        schema = 1
        product = 'AtmosVPN'
        platform = 'windows-x64'
        channel = $channel
        version = $Version
        commit = $commit
        releaseDate = [datetime]::UtcNow.ToString('yyyy-MM-dd')
        description = 'A new version of AtmosVPN is available.'
        changes = $changes
        installer = [ordered]@{
            url = "$publicBaseUrl/$folder/$Version/$name"
            size = (Get-Item -LiteralPath $installer).Length
            sha256 = (Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    }
    if ($Manual) { $manifest.downloadPage = "$publicBaseUrl/manual/$Version/index.html" }
    $manifestPath = Join-Path $artifactDirectory "$channel.json"
    [IO.File]::WriteAllText($manifestPath, ($manifest | ConvertTo-Json -Depth 6), [Text.UTF8Encoding]::new($false))
    Write-Host "Prepared release: $artifactDirectory"
    if ($Publish) {
        Publish-ConfiguredRelease $settings $artifactDirectory $publicBaseUrl -Manual:$Manual
    }
} finally {
    foreach ($name in $previousEnvironment.Keys) {
        [Environment]::SetEnvironmentVariable($name, $previousEnvironment[$name], 'Process')
    }
    if ($checkout -and (Test-Path -LiteralPath $checkout)) {
        & git -C $repo worktree remove --force $checkout
        if ($LASTEXITCODE -ne 0) { Write-Warning "Could not remove temporary checkout: $checkout" }
    }
    $lock.Dispose()
}
