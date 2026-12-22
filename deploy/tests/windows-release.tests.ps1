#requires -Version 5.1
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot '../windows-release-functions.ps1')

function Assert-True {
    param([bool]$Condition, [string]$Message)
    if (-not $Condition) { throw $Message }
}

function Assert-Throws {
    param([scriptblock]$Action)
    $threw = $false
    try { & $Action } catch { $threw = $true }
    Assert-True $threw 'Expected the operation to fail.'
}

$script:events = [Collections.Generic.List[string]]::new()
$script:published = $null
$script:failure = ''
$script:candidate = $null
$directory = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $directory
$script:installerPath = Join-Path $directory 'AtmosVPN_5.1.1.12_windows_x64.exe'
$baseUrl = 'https://atmoscompute.com/vpn/windows'

function Assert-ReleaseSignature {
    param([string]$Path, [string]$Thumbprint)
    $script:events.Add('signature')
    if ($script:failure -eq 'signature') { throw 'Signature rejected.' }
}

function Read-PublicRelease {
    param([string]$PublicBaseUrl)
    $script:events.Add('read')
    return $script:published
}

function Invoke-ReleaseCommand {
    param([string]$Command, [string[]]$Arguments)
    Assert-True ($Command -eq 'rclone' -and $Arguments[0] -eq 'copyto') 'Unexpected publishing command.'
    $destination = $Arguments[2]
    if ($destination.EndsWith('.exe')) {
        $script:events.Add('installer')
        Assert-True ($Arguments -contains '--immutable') 'Installer must be immutable.'
        if ($script:failure -eq 'installer') { throw 'Installer upload failed.' }
    } elseif ($destination.EndsWith('/manifest.json')) {
        $script:events.Add('archive')
        if ($script:failure -eq 'archive') { throw 'Archive upload failed.' }
    } elseif ($destination.EndsWith('/stable.json')) {
        $script:events.Add('manifest')
        Assert-True ($Arguments -contains 'cache-control=no-store') 'The stable manifest must not be cached.'
        if ($script:failure -eq 'manifest') { throw 'Manifest upload failed.' }
        if ($script:failure -ne 'public-manifest') { $script:published = $script:candidate }
    } else {
        throw 'Unexpected upload destination.'
    }
}

function Invoke-WebRequest {
    param([switch]$UseBasicParsing, $Uri, $OutFile, $Headers, $MaximumRedirection, $TimeoutSec)
    $script:events.Add('verify-installer')
    Assert-True ($Uri -ceq $script:candidate.installer.url) 'Verification must use the public installer URL.'
    if ($script:failure -eq 'public-installer') { throw 'Public installer unavailable.' }
    Copy-Item -LiteralPath $script:installerPath -Destination $OutFile
    if ($script:failure -eq 'checksum') { [IO.File]::WriteAllText($OutFile, 'corrupted') }
}

function Reset-PublishTest {
    $script:events.Clear()
    $script:published = $null
    $script:failure = ''
}

try {
    [IO.File]::WriteAllText($script:installerPath, 'installer-test-data')
    $script:candidate = [pscustomobject]@{
        schema = 1; product = 'AtmosVPN'; platform = 'windows-x64'; channel = 'stable'
        version = '5.1.1.12'; commit = ('a' * 40); releaseDate = '2026-12-22'
        installer = [pscustomobject]@{
            url = "$baseUrl/releases/5.1.1.12/AtmosVPN_5.1.1.12_windows_x64.exe"
            size = (Get-Item -LiteralPath $script:installerPath).Length
            sha256 = (Get-FileHash -LiteralPath $script:installerPath -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    }
    [IO.File]::WriteAllText((Join-Path $directory 'stable.json'), ($script:candidate | ConvertTo-Json -Depth 6))
    Assert-ReleaseVersion '5.1.1.12'
    foreach ($invalid in @('5.1.1', '5.1.1.12-beta', '05.1.1.12', '5.1.1.65536', '5.1.1.-1')) {
        Assert-Throws { Assert-ReleaseVersion $invalid }
    }
    Assert-ReleaseManifest $script:candidate $baseUrl
    Publish-WindowsRelease $directory 'releases:bucket/vpn/windows' $baseUrl ('b' * 40)
    Assert-True (($script:events -join ',') -ceq 'signature,read,installer,verify-installer,archive,read,manifest,read') 'Incorrect release publication order.'

    foreach ($stage in @('signature', 'installer', 'public-installer', 'checksum', 'archive')) {
        Reset-PublishTest
        $script:failure = $stage
        Assert-Throws { Publish-WindowsRelease $directory 'releases:bucket/vpn/windows' $baseUrl ('b' * 40) }
        Assert-True (-not $script:events.Contains('manifest')) "Published a manifest after $stage failed."
    }
    foreach ($stage in @('manifest', 'public-manifest')) {
        Reset-PublishTest
        $script:failure = $stage
        Assert-Throws { Publish-WindowsRelease $directory 'releases:bucket/vpn/windows' $baseUrl ('b' * 40) }
        Assert-True ($script:events.Contains('verify-installer')) 'Installer must be verified before a manifest is attempted.'
    }

    Reset-PublishTest
    $script:published = $script:candidate
    Publish-WindowsRelease $directory 'releases:bucket/vpn/windows' $baseUrl ('b' * 40)
    Assert-True (($script:events -join ',') -ceq 'signature,read') 'An identical release should not be uploaded again.'

    foreach ($scenario in @('downgrade', 'rebuild')) {
        Reset-PublishTest
        $script:published = $script:candidate | ConvertTo-Json -Depth 6 | ConvertFrom-Json
        if ($scenario -eq 'downgrade') { $script:published.version = '5.1.1.13' }
        else { $script:published.installer.sha256 = 'c' * 64 }
        Assert-Throws { Publish-WindowsRelease $directory 'releases:bucket/vpn/windows' $baseUrl ('b' * 40) }
        Assert-True (-not $script:events.Contains('installer')) "Allowed $scenario publication."
    }

    foreach ($path in @('../release-windows.ps1', '../windows-release-functions.ps1')) {
        $tokens = $null
        $errors = $null
        $null = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot $path), [ref]$tokens, [ref]$errors)
        Assert-True ($errors.Count -eq 0) "PowerShell syntax errors in $path"
    }
    if ([Environment]::OSVersion.Platform -eq [PlatformID]::Win32NT) {
        $batch = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../build.bat') -Raw
        $parser = ($batch -split '(?m)^:done_args\r?$', 2)[0] + @'
:done_args
echo ARCH=%ARCH%
echo INSTALLERS=%ARG_BUILD_INSTALLERS%
echo SIGNER=%SIGNTOOL_SUBJECT_NAME%
echo SIGN_UI=%SIGNTOOL_CERT_HAS_UI%
exit /b 0
:fail
exit /b 1
'@
        $parserPath = Join-Path $directory 'build-arguments.bat'
        [IO.File]::WriteAllText($parserPath, $parser.Replace("`r`n", "`n").Replace("`n", "`r`n"))
        $parsed = (& $parserPath -arch x64 -i ifw --sign-phys 'Nomadic Soft') -join "`n"
        Assert-True ($LASTEXITCODE -eq 0 -and $parsed -match 'ARCH=x64' -and
            $parsed -match 'INSTALLERS= ifw' -and $parsed -match 'SIGNER=Nomadic Soft' -and
            $parsed -match 'SIGN_UI=true') 'Windows build arguments were not parsed correctly.'
        $parsed = (& $parserPath --installer ifw --architecture arm64 --sign-cloud 'Nomadic Soft') -join "`n"
        Assert-True ($LASTEXITCODE -eq 0 -and $parsed -match 'ARCH=arm64' -and
            $parsed -match 'INSTALLERS= ifw' -and $parsed -match 'SIGNER=Nomadic Soft') 'Windows long options failed.'
        $null = & $parserPath -i
        Assert-True ($LASTEXITCODE -ne 0) 'Missing option values must fail.'
        $null = & $parserPath --unknown value
        Assert-True ($LASTEXITCODE -ne 0) 'Unknown options must fail.'
    } else {
        Write-Host 'SKIP: native build.bat argument checks require Windows.'
    }
    Write-Host 'PASS: release ordering, failed stages, verification, repeat publication, version validation and script syntax.'
} finally {
    Remove-Item -LiteralPath $directory -Recurse -Force
}
