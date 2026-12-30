function Get-AndroidDigest
{
    param([string]$Path, [ValidateSet('SHA256', 'SHA1')][string]$Algorithm = 'SHA256')

    # Google publishes SHA-1 for SDK archives. Project artifacts always use SHA-256.
    if ($Algorithm -eq 'SHA1')
    {
        $digest = [Security.Cryptography.SHA1]::Create()
    }
    else
    {
        $digest = [Security.Cryptography.SHA256]::Create()
    }
    try
    {
        $stream = [IO.File]::OpenRead($Path)
        try
        {
            return [BitConverter]::ToString($digest.ComputeHash($stream)).Replace('-', '').ToLowerInvariant()
        }
        finally
        {
            $stream.Dispose()
        }
    }
    finally
    {
        $digest.Dispose()
    }
}

function Publish-AndroidArtifact
{
    param([string]$Source, [string]$Directory)

    [void][IO.Directory]::CreateDirectory($Directory)
    $name = Split-Path -Leaf $Source
    $target = Join-Path $Directory $name
    $hash = Get-AndroidDigest $Source
    if (!(Test-Path -LiteralPath $target -PathType Leaf) -or (Get-AndroidDigest $target) -ne $hash)
    {
        Copy-Item -LiteralPath $Source -Destination $target -Force
        if ((Get-AndroidDigest $target) -ne $hash)
        {
            throw "Copy failed checksum verification: $target"
        }
    }
    Set-Content -LiteralPath "$target.sha256" -Encoding ASCII -Value "$hash  $name"
    Write-Output "File: $target"
    Write-Output "SHA-256: $hash"
}
