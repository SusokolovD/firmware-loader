[CmdletBinding()]
param(
    [string]$JavaHome,
    [string]$AndroidSdk,
    [switch]$Prepare,
    [switch]$AcceptSdkLicense,
    [switch]$TestOnly
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'artifacts.ps1')
$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root 'build-android'
$output = Join-Path $root 'out\android'
$source = Join-Path $PSScriptRoot 'src\io\github\susokolovd\firmwareloader'
$minApi = 26
$targetApi = 36

function Invoke-AndroidTool
{
    param([string]$Program, [string[]]$Arguments)

    & $Program @Arguments
    if ($LASTEXITCODE -ne 0)
    {
        throw "$Program failed with exit code $LASTEXITCODE"
    }
}

if ($Prepare)
{
    if ($JavaHome -or $AndroidSdk)
    {
        throw 'Use -Prepare for local tools or specify external tool paths separately.'
    }
    & (Join-Path $PSScriptRoot 'prepare.ps1') -JdkOnly:$TestOnly -AcceptSdkLicense:$AcceptSdkLicense
}
if (!$JavaHome)
{
    $JavaHome = Join-Path $work 'jdk'
    if (!(Test-Path -LiteralPath "$JavaHome\bin\javac.exe") -and $env:JAVA_HOME)
    {
        $JavaHome = $env:JAVA_HOME
    }
}
if (!$AndroidSdk)
{
    $AndroidSdk = Join-Path $work 'sdk'
    if (!(Test-Path -LiteralPath $AndroidSdk))
    {
        $AndroidSdk = @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT, $AndroidSdk) | Where-Object { $_ } | Select-Object -First 1
    }
}

$JavaHome = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($JavaHome)
$AndroidSdk = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($AndroidSdk)
$java = Join-Path $JavaHome 'bin\java.exe'
$javac = Join-Path $JavaHome 'bin\javac.exe'
$jar = Join-Path $JavaHome 'bin\jar.exe'
$keytool = Join-Path $JavaHome 'bin\keytool.exe'
$platform = Join-Path $AndroidSdk "platforms\android-$targetApi\android.jar"
$tools = Join-Path $AndroidSdk 'build-tools\36.0.0'
$aapt = Join-Path $tools 'aapt2.exe'
$align = Join-Path $tools 'zipalign.exe'
$d8 = Join-Path $tools 'lib\d8.jar'
$signer = Join-Path $tools 'lib\apksigner.jar'

$required = @($java, $javac)
if (!$TestOnly)
{
    $required += @($jar, $keytool, $platform, $aapt, $align, $d8, $signer, "$tools\core-lambda-stubs.jar")
}
foreach ($file in $required)
{
    if (!(Test-Path -LiteralPath $file -PathType Leaf))
    {
        throw "Missing $file. Run build-android.cmd -Prepare or specify -JavaHome and -AndroidSdk. See android/README.md."
    }
}

$version = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()
if ($version -notmatch '^(\d{1,4})\.(\d{1,3})\.(\d{1,3})$')
{
    throw 'Expected VERSION in X.Y.Z format.'
}
$code = [long]$Matches[1] * 1000000 + [long]$Matches[2] * 1000 + [long]$Matches[3]
if ($code -lt 1 -or $code -gt 2100000000)
{
    throw 'VERSION is outside the Android versionCode range.'
}

$stage = Join-Path $work ('run-' + [Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($stage)
Push-Location -LiteralPath $stage
try
{
    $tests = Join-Path $stage 'tests'
    [void][IO.Directory]::CreateDirectory($tests)
    $testFiles = @(Get-ChildItem -LiteralPath "$PSScriptRoot\tests" -Filter '*.java' -Recurse -File)
    $testSources = @($testFiles | Select-Object -ExpandProperty FullName)
    $core = @(Get-ChildItem -LiteralPath $source -Filter '*.java' -File | Where-Object {
        [IO.File]::ReadAllText($_.FullName) -notmatch '(?m)^import (android\.|org\.json\.|org\.xmlpull\.)'
    } | Select-Object -ExpandProperty FullName)
    Invoke-AndroidTool $javac (@('--release', '8', '-encoding', 'UTF-8', '-d', $tests) + $core + $testSources)
    $suites = @($testFiles | Where-Object { $_.BaseName -like '*Test' })
    if (!$suites.Count)
    {
        throw 'Missing Android unit tests.'
    }
    foreach ($suite in $suites)
    {
        Invoke-AndroidTool $java @('-classpath', $tests, "io.github.susokolovd.firmwareloader.$($suite.BaseName)")
    }
    if ($TestOnly)
    {
        return
    }

    foreach ($directory in @('icon\drawable-nodpi', 'gen', 'classes', 'dex', 'assets'))
    {
        [void][IO.Directory]::CreateDirectory((Join-Path $stage $directory))
    }
    Copy-Item -LiteralPath "$root\assets\firmware.png" -Destination "$stage\icon\drawable-nodpi\firmware.png"
    Copy-Item -LiteralPath "$root\config\catalog.json" -Destination "$stage\assets\catalog.json"
    # Native Build Tools on Windows can misinterpret Unicode paths. Pass relative, ASCII-only names.
    $aaptPlatform = $platform
    if ($AndroidSdk -eq "$work\sdk")
    {
        $aaptPlatform = "..\sdk\platforms\android-$targetApi\android.jar"
    }
    elseif ($platform -match '[^\x00-\x7F]')
    {
        Copy-Item -LiteralPath $platform -Destination "$stage\android.jar"
        $aaptPlatform = 'android.jar'
    }
    Invoke-AndroidTool $aapt @('compile', '--dir', '..\..\android\res', '-o', 'resources.zip')
    Invoke-AndroidTool $aapt @('compile', '--dir', 'icon', '-o', 'icon.zip')
    Invoke-AndroidTool $aapt @('link', '-I', $aaptPlatform, '--manifest', '..\..\android\AndroidManifest.xml',
        '--min-sdk-version', $minApi, '--target-sdk-version', $targetApi, '--version-name', $version, '--version-code', $code,
        '--java', 'gen', '-A', 'assets', '-o', 'unsigned.apk', 'resources.zip', 'icon.zip')

    $files = @(Get-ChildItem -LiteralPath "$PSScriptRoot\src", "$stage\gen" -Filter '*.java' -Recurse -File | Select-Object -ExpandProperty FullName)
    Invoke-AndroidTool $javac (@('-encoding', 'UTF-8', '-Xlint:deprecation', '-source', '8', '-target', '8',
        '-bootclasspath', "$platform;$tools\core-lambda-stubs.jar", '-d', "$stage\classes") + $files)
    Invoke-AndroidTool $jar @('--create', '--file', "$stage\classes.jar", '-C', "$stage\classes", '.')
    Invoke-AndroidTool $java @('-cp', $d8, 'com.android.tools.r8.D8', '--lib', $platform,
        '--min-api', $minApi, '--output', "$stage\dex", "$stage\classes.jar")

    # Use one ZIP implementation and a fixed timestamp in both Windows PowerShell and PowerShell 7.
    Invoke-AndroidTool $jar @('-J-Duser.timezone=UTC', '--update', '--file', "$stage\unsigned.apk", '--no-manifest',
        '--date=1980-01-01T00:00:02Z', '-C', "$stage\dex", 'classes.dex')
    Invoke-AndroidTool $align @('-f', '4', 'unsigned.apk', 'aligned.apk')

    # Local development key only. Keep the same key for subsequent prototype updates.
    $key = Join-Path $work 'prototype.p12'
    if (!(Test-Path -LiteralPath $key -PathType Leaf))
    {
        Invoke-AndroidTool $keytool @('-genkeypair', '-keystore', $key, '-alias', 'prototype', '-storetype', 'PKCS12',
            '-storepass', 'android', '-keyalg', 'RSA', '-keysize', '3072', '-validity', '10000', '-dname', 'CN=Firmware Loader Local Prototype')
    }
    $apk = "FirmwareLoader-$version-android.apk"
    Invoke-AndroidTool $java @('-jar', $signer, 'sign', '--ks', $key, '--ks-key-alias', 'prototype',
        '--ks-pass', 'pass:android', '--v4-signing-enabled', 'false', '--out', "$stage\$apk", "$stage\aligned.apk")
    Invoke-AndroidTool $java @('-jar', $signer, 'verify', '--verbose', '--min-sdk-version', $minApi, '--max-sdk-version', $targetApi, "$stage\$apk")
    Invoke-AndroidTool $align @('-c', '4', $apk)
    $manifest = Invoke-AndroidTool $aapt @('dump', 'badging', $apk)
    if (!($manifest -like '*android.hardware.usb.host*') -or ($manifest -like '*uses-permission*'))
    {
        throw 'Expected USB Host without additional app permissions.'
    }

    Publish-AndroidArtifact "$stage\$apk" $output
}
finally
{
    Pop-Location
    # Only remove the unique scratch directory created for this invocation.
    $resolved = (Resolve-Path -LiteralPath $stage).Path
    $parent = (Resolve-Path -LiteralPath $work).Path
    if ((Split-Path -Parent $resolved) -eq $parent -and (Split-Path -Leaf $resolved) -match '^run-[a-f0-9]{32}$')
    {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
