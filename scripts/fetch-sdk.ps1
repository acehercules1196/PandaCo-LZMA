# Fetch and verify the pinned LZMA SDK 26.07 + specification archive.
# Windows counterpart of scripts/fetch-sdk.sh. Public domain SDK (Igor Pavlov).
$ErrorActionPreference = "Stop"
$prevProgress = $ProgressPreference
$ProgressPreference = "SilentlyContinue"
Push-Location (Join-Path $PSScriptRoot "..")
try {
    New-Item -ItemType Directory -Force vendor/original | Out-Null

    function Fetch-Verified($Url, $File, $Sha) {
        if (-not (Test-Path $File)) { Invoke-WebRequest -Uri $Url -OutFile $File }
        $actual = (Get-FileHash $File -Algorithm SHA256).Hash.ToLower()
        if ($actual -ne $Sha) { throw "SHA-256 mismatch for $File : $actual" }
    }
    function Find-7zExtractor() {
        $seven = Get-Command 7z.exe -ErrorAction SilentlyContinue
        if ($seven) { return @{ Kind = "7z"; Path = $seven.Source } }
        foreach ($candidate in @(
            "$env:ProgramFiles\7-Zip\7z.exe",
            "${env:ProgramFiles(x86)}\7-Zip\7z.exe"
        )) {
            if ($candidate -and (Test-Path $candidate)) { return @{ Kind = "7z"; Path = $candidate } }
        }
        $tar = Get-Command tar.exe -ErrorAction SilentlyContinue
        if ($tar) { return @{ Kind = "tar"; Path = $tar.Source } }  # Windows 10/11 bsdtar reads .7z
        return $null
    }
    function Extract-7z($Archive, $Dest, $Sentinel) {
        $sentinelPath = Join-Path $Dest $Sentinel
        if (Test-Path $sentinelPath) { return }
        $extractor = Find-7zExtractor
        if (-not $extractor) {
            throw "Need 7-Zip (7z.exe) or Windows tar.exe to extract $Archive - install 7-Zip first"
        }
        if (Test-Path $Dest) { Remove-Item -Recurse -Force $Dest }
        New-Item -ItemType Directory -Force $Dest | Out-Null
        try {
            if ($extractor.Kind -eq "7z") {
                & $extractor.Path x -y "-o$Dest" $Archive | Out-Null
            } else {
                & $extractor.Path -xf $Archive -C $Dest
            }
            if ($LASTEXITCODE -ne 0) {
                throw "$($extractor.Path) exited with code $LASTEXITCODE while extracting $Archive"
            }
            if (-not (Test-Path $sentinelPath)) {
                throw "Extraction of $Archive completed but expected file $sentinelPath was not found"
            }
        } catch {
            if (Test-Path $Dest) { Remove-Item -Recurse -Force $Dest }
            throw
        }
    }
    Fetch-Verified "https://github.com/ip7z/7zip/releases/download/26.07/lzma2607.7z" `
        "vendor/original/lzma2607.7z" "bdea43c68b8b9aabe38b7c7f4ceac5a837ff3bfffa0fa69cdf71f17e3334b609"
    Extract-7z "vendor/original/lzma2607.7z" "vendor/lzma-sdk-26.07" "C\LzmaEnc.c"
    Fetch-Verified "https://www.7-zip.org/a/lzma-specification.7z" `
        "vendor/original/lzma-specification.7z" "4529aca392d6b9598f72086e7d136b1e05d2863bf7a757836d3fd4f49e623b58"
    Extract-7z "vendor/original/lzma-specification.7z" "vendor/lzma-specification" "examples\a.lzma"
    Write-Host "OK: SDK 26.07 + specification verified and extracted under vendor/"
} finally {
    Pop-Location
    $ProgressPreference = $prevProgress
}
