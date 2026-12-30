[CmdletBinding()]
param([switch]$PersonalBackup)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'artifacts.ps1')
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$root = Split-Path -Parent $PSScriptRoot
$work = Join-Path $root 'build-android'
$output = Join-Path $root 'out\android'
$version = (Get-Content -LiteralPath (Join-Path $root 'VERSION') -Raw).Trim()
if ($version -notmatch '^\d{1,4}\.\d{1,3}\.\d{1,3}$')
{
    throw 'Expected VERSION in X.Y.Z format.'
}

# Only these files and trees are part of the Android project. Never copy the whole workspace.
$files = @(
    'VERSION', 'build-android.cmd', 'assets\firmware.png', 'config\catalog.json',
    'android\AndroidManifest.xml', 'android\README.md', 'android\DEBUG.md', 'android\guide.template.html',
    'android\artifacts.ps1',
    'android\build.ps1', 'android\prepare.ps1', 'android\package.ps1'
)
$screens = @('flash', 'project', 'memory', 'debug', 'about')
foreach ($screen in $screens)
{
    $files += "android\guide\$screen.png"
}
$directories = @('android\res', 'android\src', 'android\tests')
$variant = 'source'
if ($PersonalBackup)
{
    $variant = 'win64-personal-backup'
    $directories += @('build-android\jdk', 'build-android\sdk\platforms\android-36', 'build-android\sdk\build-tools\36.0.0')
    foreach ($tool in @('jdk\bin\javac.exe', 'sdk\platforms\android-36\android.jar', 'sdk\build-tools\36.0.0\aapt2.exe'))
    {
        if (!(Test-Path -LiteralPath (Join-Path $work $tool) -PathType Leaf))
        {
            throw 'The local tool set is incomplete. Prepare it with build-android.cmd -Prepare first.'
        }
    }
    Write-Output 'Personal backup only. Do not distribute this archive with the Android SDK.'
}

# Embed local resources so the guide also works as one file on a disconnected PC or phone.
function New-AndroidGuide
{
    param([string]$Destination)

    $source = [IO.File]::ReadAllText("$PSScriptRoot\README.md")
    $source += [Environment]::NewLine + [Environment]::NewLine + [IO.File]::ReadAllText("$PSScriptRoot\DEBUG.md")
    $body = (ConvertFrom-Markdown -InputObject $source).Html
    $links = [Text.StringBuilder]::new()
    $chapters = 0
    foreach ($heading in [regex]::Matches($body, '<h([123]) id="([^"]+)">(.+?)</h[123]>'))
    {
        $level = $heading.Groups[1].Value
        $id = $heading.Groups[2].Value
        $label = $heading.Groups[3].Value
        $style = if ($level -eq '1') { 'chapter' } elseif ($level -eq '3') { 'sub' } else { 'heading' }
        if ($level -eq '1' -and ++$chapters -eq 2)
        {
            $body = $body.Replace('href="DEBUG.md"', ('href="#' + $id + '"'))
        }
        [void]$links.AppendLine(('<a class="{0}" href="#{1}">{2}</a>' -f $style, $id, $label))
    }
    if ($chapters -ne 2)
    {
        throw 'Missing Android documentation or heading IDs.'
    }
    foreach ($screen in $screens)
    {
        $data = [Convert]::ToBase64String([IO.File]::ReadAllBytes("$PSScriptRoot\guide\$screen.png"))
        $body = $body.Replace("guide/$screen.png", "data:image/png;base64,$data")
    }
    $icon = [Convert]::ToBase64String([IO.File]::ReadAllBytes("$root\assets\firmware.png"))
    $html = [IO.File]::ReadAllText("$PSScriptRoot\guide.template.html")
    $html = $html.Replace('{{version}}', $version).Replace('{{nav}}', $links.ToString()).Replace('{{icon}}', $icon).Replace('{{content}}', $body)
    [IO.File]::WriteAllText($Destination, $html, [Text.UTF8Encoding]::new($false))
}

function Add-AndroidEntry
{
    param([string]$Path, [string]$RelativeName)

    if ($RelativeName -match '\.(p12|pfx|jks|keystore|key)$' -or $RelativeName -match '(^|[\\/])\.git([\\/]|$)')
    {
        throw "Refusing to include private file $RelativeName"
    }
    $name = 'FirmwareLoader-Android/' + $RelativeName.Replace('\', '/')
    $entry = $archive.CreateEntry($name, [IO.Compression.CompressionLevel]::Optimal)
    $entry.LastWriteTime = [DateTimeOffset]::new(2000, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
    $inputFile = [IO.File]::OpenRead($Path)
    try
    {
        $stream = $entry.Open()
        try
        {
            $inputFile.CopyTo($stream)
        }
        finally
        {
            $stream.Dispose()
        }
    }
    finally
    {
        $inputFile.Dispose()
    }
}

function Add-AndroidTree
{
    param([IO.DirectoryInfo]$Directory, [bool]$SourceOnly)

    if (!$Directory.Exists -or ($Directory.Attributes -band [IO.FileAttributes]::ReparsePoint))
    {
        throw "Missing or linked directory $Directory"
    }
    foreach ($item in $Directory.EnumerateFileSystemInfos())
    {
        if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)
        {
            throw "Unexpected link $item"
        }
        if ($item -is [IO.DirectoryInfo])
        {
            Add-AndroidTree $item $SourceOnly
        }
        elseif (!$SourceOnly -or $item.Extension -in @('.xml', '.java'))
        {
            Add-AndroidEntry $item.FullName $item.FullName.Substring($root.Length + 1)
        }
    }
}

$stage = Join-Path $work ('pack-' + [Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($stage)
$zip = Join-Path $stage "FirmwareLoader-$version-android-$variant.zip"
try
{
    $guide = Join-Path $stage 'FirmwareLoader-Android.html'
    if (Get-Command ConvertFrom-Markdown -CommandType Cmdlet -ErrorAction SilentlyContinue)
    {
        New-AndroidGuide $guide
        Publish-AndroidArtifact $guide $output
    }
    $archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
    try
    {
        Add-AndroidEntry "$PSScriptRoot\README.md" 'README-Android.txt'
        if (Test-Path -LiteralPath $guide -PathType Leaf)
        {
            Add-AndroidEntry $guide 'README-Android.html'
        }
        foreach ($file in $files)
        {
            Add-AndroidEntry (Join-Path $root $file) $file
        }
        foreach ($directory in $directories)
        {
            Write-Output "Packing $directory"
            Add-AndroidTree ([IO.DirectoryInfo]::new((Join-Path $root $directory))) ($directory.StartsWith('android\'))
        }
    }
    finally
    {
        $archive.Dispose()
    }
    Publish-AndroidArtifact $zip $output
}
finally
{
    $resolved = (Resolve-Path -LiteralPath $stage).Path
    if ((Split-Path -Parent $resolved) -eq $work -and (Split-Path -Leaf $resolved) -match '^pack-[a-f0-9]{32}$')
    {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
