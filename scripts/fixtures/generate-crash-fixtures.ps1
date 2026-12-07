#!/usr/bin/env pwsh
<#
.SYNOPSIS
  Generates deterministic crash-and-codec stress test fixtures for expstrap v0.0.2-alpha:
  - .lrc files (1 KB, 100 KB, 5 MB, malformed UTF-16 LE with odd trailing byte + lone surrogate)
  - .mp4 ISO-BMFF synthetic containers (H.264 avc1, HEVC hvc1, AV1 av01, VP9 vp09, corrupt box header)
#>
param(
    [string]$OutDir = (Join-Path $PSScriptRoot "..\..\build\crash-fixtures")
)

$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

function Write-LrcFixture([string]$Name, [int]$TargetBytes) {
    $line = "[01:23.45] expstrap synchronized lyric stress line`n"
    $lineBytes = [System.Text.Encoding]::UTF8.GetBytes($line)
    $path = Join-Path $OutDir $Name
    $fs = [System.IO.File]::Open($path, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write)
    try {
        $written = 0
        while ($written -lt $TargetBytes) {
            $fs.Write($lineBytes, 0, $lineBytes.Length)
            $written += $lineBytes.Length
        }
    } finally {
        $fs.Dispose()
    }
}

Write-LrcFixture "lyrics_1kb.lrc"   1024
Write-LrcFixture "lyrics_100kb.lrc" (100 * 1024)
Write-LrcFixture "lyrics_5mb.lrc"   (5 * 1024 * 1024)

# Malformed UTF-16LE with odd trailing byte and unpaired high surrogate 0xD800
[byte[]]$badUtf16 = 0xFF,0xFE, 0x5B,0x00, 0x30,0x00, 0x30,0x00, 0x3A,0x00, 0x30,0x00, 0x35,0x00, 0x5D,0x00, 0x00,0xD8, 0x41,0x00, 0x7F
[System.IO.File]::WriteAllBytes((Join-Path $OutDir "lyrics_malformed_utf16.lrc"), $badUtf16)

function Write-Mp4Fixture([string]$Name, [string]$FourCC, [bool]$Corrupt) {
    $ms = [System.IO.MemoryStream]::new()
    $bw = [System.IO.BinaryWriter]::new($ms)
    function Push-BE32([uint32]$v) {
        $b = [BitConverter]::GetBytes($v)
        [Array]::Reverse($b)
        $bw.Write($b)
    }
    Push-BE32 20
    $bw.Write([System.Text.Encoding]::ASCII.GetBytes("ftypisom"))
    Push-BE32 512
    $bw.Write([System.Text.Encoding]::ASCII.GetBytes("isom"))
    if ($Corrupt) {
        Push-BE32 ([uint32]::MaxValue)
        $bw.Write([System.Text.Encoding]::ASCII.GetBytes("moov"))
    } else {
        Push-BE32 24
        $bw.Write([System.Text.Encoding]::ASCII.GetBytes("moov"))
        Push-BE32 16
        $bw.Write([System.Text.Encoding]::ASCII.GetBytes($FourCC))
        Push-BE32 0
        Push-BE32 0
    }
    $bw.Flush()
    [System.IO.File]::WriteAllBytes((Join-Path $OutDir $Name), $ms.ToArray())
}

Write-Mp4Fixture "video_h264.mp4"    "avc1" $false
Write-Mp4Fixture "video_hevc.mp4"    "hvc1" $false
Write-Mp4Fixture "video_av1.mp4"     "av01" $false
Write-Mp4Fixture "video_vp9.mp4"     "vp09" $false
Write-Mp4Fixture "video_corrupt.mp4" "zzzz" $true

Write-Host "Generated 9 crash/codec fixtures in $OutDir"
