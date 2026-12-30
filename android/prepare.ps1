[CmdletBinding()]
param(
    [switch]$JdkOnly,
    [switch]$AcceptSdkLicense
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'artifacts.ps1')
$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root 'build-android'
$cache = Join-Path $work 'downloads'

# Official archive names, byte counts and checksums from Adoptium and Google's repository2-3.xml.
$packages = @(
    @{
        Name = 'Temurin JDK 17.0.21.1+2'
        Site = 'https://github.com/adoptium/temurin17-binaries/releases/download/jdk-17.0.21.1%2B2/'
        File = 'OpenJDK17U-jdk_x64_windows_hotspot_17.0.21.1_2.zip'
        Size = 191150540
        Algorithm = 'SHA256'
        Hash = 'eafba0944f777abdc74d5aad16049c9b5a1275b6ce99e2939ba9f7f3e6f08c87'
        Folder = 'jdk-17.0.21.1+2'
        Destination = 'jdk'
        Required = @('bin\javac.exe', 'bin\java.exe', 'bin\keytool.exe', 'bin\jar.exe')
    },
    @{
        Name = 'Android SDK Platform 36 r2'
        Site = 'https://dl.google.com/android/repository/'
        File = 'platform-36_r02.zip'
        Size = 65878410
        Algorithm = 'SHA1'
        Hash = '2c1a80dd4d9f7d0e6dd336ec603d9b5c55a6f576'
        Folder = 'android-36'
        Destination = 'sdk\platforms\android-36'
        Required = @('android.jar', 'source.properties')
    },
    @{
        Name = 'Android SDK Build Tools 36.0.0'
        Site = 'https://dl.google.com/android/repository/'
        File = 'build-tools_r36_windows.zip'
        Size = 58699878
        Algorithm = 'SHA1'
        Hash = 'f16ccffd34de8790dede813a6c7d8e2c11a27b50'
        Folder = 'android-16'
        Destination = 'sdk\build-tools\36.0.0'
        Required = @('aapt2.exe', 'zipalign.exe', 'lib\d8.jar', 'lib\apksigner.jar', 'core-lambda-stubs.jar')
    }
)

function Assert-AndroidPackage
{
    param([string]$Directory, [hashtable]$Package)

    foreach ($item in $Package.Required)
    {
        $path = Join-Path $Directory $item
        if (!(Test-Path -LiteralPath $path -PathType Leaf))
        {
            throw "Incomplete package. Missing $path. Move the incomplete folder aside and retry -Prepare."
        }
    }
}

function Install-AndroidPackage
{
    param([hashtable]$Package)

    $archive = Join-Path $cache $Package.File
    $provided = Test-Path -LiteralPath $archive -PathType Leaf
    $target = [IO.Path]::GetFullPath((Join-Path $work $Package.Destination))
    $url = $Package.Site + $Package.File
    Write-Output ("Preparing {0} ({1:N1} MB)" -f $Package.Name, ($Package.Size / 1000000))
    if (!$provided -or (Get-Item -LiteralPath $archive).Length -lt $Package.Size)
    {
        $curl = Join-Path $env:SystemRoot 'System32\curl.exe'
        if (!(Test-Path -LiteralPath $curl -PathType Leaf))
        {
            throw "Windows curl.exe is missing. Place the original $url in $cache and retry."
        }
        $options = @('--fail', '--location', '--show-error', '--progress-bar', '--proto', '=https', '--proto-redir', '=https')
        & $curl @options --connect-timeout 30 --continue-at - --output $archive $url
        if ($LASTEXITCODE -ne 0)
        {
            throw "Download failed for $url. Check the connection and repeat -Prepare to resume."
        }
    }
    if ((Get-Item -LiteralPath $archive).Length -ne $Package.Size -or
        (Get-AndroidDigest $archive $Package.Algorithm) -ne $Package.Hash)
    {
        throw "Unexpected size or checksum. Move $archive aside and retry with an unmodified official archive."
    }

    $scratch = Join-Path $work ('unpack-' + [Guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory($scratch)
    try
    {
        [IO.Compression.ZipFile]::ExtractToDirectory($archive, $scratch)
        $from = (Resolve-Path -LiteralPath (Join-Path $scratch $Package.Folder)).Path
        Assert-AndroidPackage $from $Package
        $parent = Split-Path -Parent $target
        [void][IO.Directory]::CreateDirectory($parent)
        $base = (Resolve-Path -LiteralPath $work).Path + '\'
        if ((Split-Path -Parent $from) -ne $scratch -or !$target.StartsWith($base, [StringComparison]::OrdinalIgnoreCase) -or
            (Resolve-Path -LiteralPath $parent).Path -ne $parent -or (Test-Path -LiteralPath $target))
        {
            throw "Unexpected extraction path or existing destination $target."
        }
        Move-Item -LiteralPath $from -Destination $target
    }
    finally
    {
        $resolved = (Resolve-Path -LiteralPath $scratch).Path
        if ((Split-Path -Parent $resolved) -eq $work -and (Split-Path -Leaf $resolved) -match '^unpack-[a-f0-9]{32}$')
        {
            Remove-Item -LiteralPath $resolved -Force -Recurse
        }
    }
    if (!$provided)
    {
        Remove-Item -LiteralPath $archive
    }
    Write-Output "Ready: $target"
}

$missing = @()
foreach ($package in $packages)
{
    if ($JdkOnly -and $package.Destination -ne 'jdk')
    {
        continue
    }
    $destination = Join-Path $work $package.Destination
    if (Test-Path -LiteralPath $destination)
    {
        Assert-AndroidPackage $destination $package
    }
    else
    {
        $missing += $package
    }
}

if (!$missing.Count)
{
    Write-Output 'Local tools are present. No downloads required.'
    return
}
if (!$AcceptSdkLicense -and ($missing | Where-Object { $_.Destination -ne 'jdk' }))
{
    Write-Host 'Read the Android SDK License Agreement at https://developer.android.com/studio/terms'
    $answer = Read-Host 'If you accept the Android SDK License Agreement, type YES'
    if ($answer -cne 'YES')
    {
        throw 'Setup cancelled. No tools downloaded.'
    }
}

Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
[void][IO.Directory]::CreateDirectory($cache)
foreach ($package in $missing)
{
    Install-AndroidPackage $package
}
