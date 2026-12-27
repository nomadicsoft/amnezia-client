#requires -Version 5.1
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot '../windows-release-functions.ps1')

$directory = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString('N'))
$deploy = Join-Path $directory 'repo/deploy'
$work = Join-Path $directory 'releases'
$previousSigner = $env:SIGNTOOL_SUBJECT_NAME
$previousSignUi = $env:SIGNTOOL_CERT_HAS_UI
$previousBuildTests = $env:AMNEZIA_BUILD_TESTS
$previousRunTests = $env:AMNEZIA_RUN_TESTS
$expectedTestFlag = 'ON'
$failBuild = $false
function Assert-True {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
}
function Get-AuthenticodeSignature { throw 'A manual build must not inspect a signing certificate.' }
function ssh { throw 'A build without -Publish must not contact the release host.' }
function scp { throw 'A build without -Publish must not upload anything.' }
function git {
    $global:LASTEXITCODE = 0
    if ($args[2] -eq 'rev-parse') { return ('a' * 40) }
    if ($args[2] -eq 'worktree' -and $args[3] -eq 'add') {
        $checkout = $args[5]
        foreach ($name in @('deploy/tests', 'client/core/network')) {
            $null = New-Item -ItemType Directory -Force (Join-Path $checkout $name)
        }
        [IO.File]::WriteAllText((Join-Path $checkout 'client/core/network/appUpdateClient.cpp'), '')
        [IO.File]::WriteAllText((Join-Path $checkout 'deploy/tests/windows-release.tests.ps1'), '')
        $fixture = @'
if ($env:SIGNTOOL_SUBJECT_NAME -or $env:SIGNTOOL_CERT_HAS_UI) { throw 'Manual builds must clear signing settings.' }
if ($env:AMNEZIA_BUILD_TESTS -ne '__TEST_FLAG__' -or $env:AMNEZIA_RUN_TESTS -ne '__TEST_FLAG__') { throw 'Unexpected release test flags.' }
if (__FAIL_BUILD__) { $global:LASTEXITCODE = 1; return }
$build = Join-Path $PSScriptRoot 'build'
$null = New-Item -ItemType Directory -Force $build
[IO.File]::WriteAllText((Join-Path $build 'CMakeCache.txt'), "AMNEZIAVPN_VERSION:STRING=$env:AMNEZIAVPN_VERSION")
[IO.File]::WriteAllText((Join-Path $build "AtmosVPN_$($env:AMNEZIAVPN_VERSION)_windows_x64.exe"), 'test installer')
$global:LASTEXITCODE = 0
'@
        $fixture = $fixture.Replace('__TEST_FLAG__', $expectedTestFlag).Replace('__FAIL_BUILD__', ('$' + $failBuild.ToString().ToLowerInvariant()))
        [IO.File]::WriteAllText((Join-Path $checkout 'deploy/build-fixture.ps1'), $fixture)
    }
}
try {
    $null = New-Item -ItemType Directory -Force (Join-Path $deploy 'tests')
    foreach ($name in @('windows-release-functions.ps1', 'windows-release-settings.ps1')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot "../$name") -Destination $deploy
    }
    foreach ($name in @('windows-setup.tests.ps1', 'windows-manual-release.tests.ps1')) {
        [IO.File]::WriteAllText((Join-Path $deploy "tests/$name"), '')
    }
    $source = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../release-windows.ps1') -Raw
    if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
        $source = $source.Replace('if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {', 'if ($false) {')
    }
    $source = $source.Replace("'deploy/build.bat'", "'deploy/build-fixture.ps1'")
    $releaseScript = Join-Path $deploy 'release-windows.ps1'
    [IO.File]::WriteAllText($releaseScript, $source)
    $config = Join-Path $directory 'settings.json'
    $settings = @{workDirectory=$work; transport='ssh'; sshTarget='test-host'; sshPort=0}
    [IO.File]::WriteAllText($config, ($settings | ConvertTo-Json))
    $env:SIGNTOOL_SUBJECT_NAME = 'unused test signer'
    $env:SIGNTOOL_CERT_HAS_UI = 'true'
    $env:AMNEZIA_BUILD_TESTS = 'caller-build-tests'
    $env:AMNEZIA_RUN_TESTS = 'caller-run-tests'
    & $releaseScript -Config $config -Manual -Version '5.1.1.12'
    Assert-True ($env:SIGNTOOL_SUBJECT_NAME -ceq 'unused test signer' -and $env:SIGNTOOL_CERT_HAS_UI -ceq 'true') 'Build must restore the caller signing environment.'
    $manifests = @(Get-ChildItem -LiteralPath $work -Recurse -Filter manual.json)
    Assert-True ($manifests.Count -eq 1) 'Manual build must generate one manual manifest.'
    Assert-True (@(Get-ChildItem -LiteralPath $work -Recurse -Filter stable.json).Count -eq 0) 'Manual build must not generate a stable manifest.'
    $manifest = Get-Content -LiteralPath $manifests[0].FullName -Raw | ConvertFrom-Json
    Assert-ReleaseManifest $manifest 'https://atmoscompute.com/vpn/windows' 'manual'
    Assert-ReleaseFile (Join-Path $manifests[0].DirectoryName 'AtmosVPN_5.1.1.12_windows_x64.exe') $manifest
    Assert-True ($manifest.version -ceq '5.1.1.12' -and $manifest.commit -ceq ('a' * 40)) 'Build metadata must match the requested version and resolved commit.'
    $expectedTestFlag = 'OFF'
    & $releaseScript -Config $config -Manual -SkipTests -Version '5.1.1.13'
    Assert-True ($env:AMNEZIA_BUILD_TESTS -ceq 'caller-build-tests' -and $env:AMNEZIA_RUN_TESTS -ceq 'caller-run-tests') 'Build must restore the caller test environment.'
    $manifests = @(Get-ChildItem -LiteralPath $work -Recurse -Filter manual.json)
    Assert-True ($manifests.Count -eq 2) 'Skipping C++ tests must still prepare a manual release.'
    $skipped = @($manifests | Where-Object { (Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json).version -ceq '5.1.1.13' })
    Assert-True ($skipped.Count -eq 1) 'The skipped-test build must use the requested version.'
    $manifest = Get-Content -LiteralPath $skipped[0].FullName -Raw | ConvertFrom-Json
    Assert-ReleaseManifest $manifest 'https://atmoscompute.com/vpn/windows' 'manual'
    Assert-ReleaseFile (Join-Path $skipped[0].DirectoryName 'AtmosVPN_5.1.1.13_windows_x64.exe') $manifest
    $failure = $null
    try { & $releaseScript -Config $config -SkipTests -Version '5.1.1.14' } catch { $failure = $_.Exception.Message }
    Assert-True ($failure -like '*only available for manual preview*') 'Signed releases must reject -SkipTests.'
    $failBuild = $true
    $failure = $null
    try { & $releaseScript -Config $config -Manual -SkipTests -Version '5.1.1.14' } catch { $failure = $_.Exception.Message }
    Assert-True ($failure -like '*packaging failed*') 'Skipping tests must not ignore a build or packaging failure.'
    Assert-True (@(Get-ChildItem -LiteralPath $work -Recurse -Filter manual.json).Count -eq 2) 'A failed build must not generate a release manifest.'
    Assert-True ($env:AMNEZIA_BUILD_TESTS -ceq 'caller-build-tests' -and $env:AMNEZIA_RUN_TESTS -ceq 'caller-run-tests') 'A failed build must restore test flags.'
    Write-Host 'PASS: manual release metadata, default and skipped tests, build failures, signing isolation and environment restoration (mocked build).'
} finally {
    $env:SIGNTOOL_SUBJECT_NAME = $previousSigner
    $env:SIGNTOOL_CERT_HAS_UI = $previousSignUi
    $env:AMNEZIA_BUILD_TESTS = $previousBuildTests
    $env:AMNEZIA_RUN_TESTS = $previousRunTests
    Remove-Item -LiteralPath $directory -Recurse -Force -ErrorAction SilentlyContinue
}
