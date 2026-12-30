# Fetch and verify the pinned LZMA SDK 26.07 + specification archive.
# Windows counterpart of scripts/fetch-sdk.sh. Public domain SDK (Igor Pavlov).
$ErrorActionPreference = "Stop"
Set-Location (Join-Path $PSScriptRoot "..")
New-Item -ItemType Directory -Force vendor/original | Out-Null

function Fetch-Verified($Url, $File, $Sha) {
    if (-not (Test-Path $File)) { Invoke-WebRequest -Uri $Url -OutFile $File }
    $actual = (Get-FileHash $File -Algorithm SHA256).Hash.ToLower()
    if ($actual -ne $Sha) { throw "SHA-256 mismatch for $File : $actual" }
}
function Extract-7z($Archive, $Dest) {
    if (Test-Path $Dest) { return }
    New-Item -ItemType Directory -Force $Dest | Out-Null
    $seven = Get-Command 7z.exe -ErrorAction SilentlyContinue
    if ($seven) { & $seven.Source x -y "-o$Dest" $Archive | Out-Null; return }
    $tar = Get-Command tar.exe -ErrorAction SilentlyContinue
    if ($tar) { & $tar.Source -xf $Archive -C $Dest; return }  # Windows 10/11 bsdtar reads .7z
    throw "Need 7-Zip (7z.exe) or Windows tar.exe to extract $Archive - install 7-Zip first"
}
Fetch-Verified "https://github.com/ip7z/7zip/releases/download/26.07/lzma2607.7z" `
    "vendor/original/lzma2607.7z" "bdea43c68b8b9aabe38b7c7f4ceac5a837ff3bfffa0fa69cdf71f17e3334b609"
Extract-7z "vendor/original/lzma2607.7z" "vendor/lzma-sdk-26.07"
Fetch-Verified "https://www.7-zip.org/a/lzma-specification.7z" `
    "vendor/original/lzma-specification.7z" "4529aca392d6b9598f72086e7d136b1e05d2863bf7a757836d3fd4f49e623b58"
Extract-7z "vendor/original/lzma-specification.7z" "vendor/lzma-specification"
Write-Host "OK: SDK 26.07 + specification verified and extracted under vendor/"
