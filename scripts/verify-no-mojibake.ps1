#!/usr/bin/env pwsh
<#
.SYNOPSIS
  Scans all text, source, JSON, XML/manifest, RC, and Markdown files in the expstrap repository
  for UTF-8-as-Windows-1252 mojibake byte sequences (0xC3 0xA2 / U+00E2 U+20AC, U+FFFD)
  and verifies valid UTF-8 encoding across the codebase. Fails with exit code 1 if any match is found.
#>
param(
    [string]$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
)

$ErrorActionPreference = "Stop"

$Extensions = @(
    ".cpp", ".hpp", ".h", ".c", ".rc", ".manifest", ".cmake",
    ".json", ".md", ".txt", ".yml", ".yaml", ".py", ".ps1"
)

$Utf8Strict = [System.Text.UTF8Encoding]::new($false, $true)
$MojibakePatterns = @(
    [string]([char]0x00E2 + [char]0x20AC),
    [string]([char]0x00C3 + [char]0x00A2),
    [string]([char]0x00EF + [char]0x00BB + [char]0x00BF),
    [string]([char]0xFFFD)
)

$Violations = [System.Collections.Generic.List[string]]::new()
$Scanned = 0

Get-ChildItem -Path $Root -Recurse -File | Where-Object {
    $rel = $_.FullName.Substring($Root.Length).TrimStart('\', '/')
    -not ($rel.StartsWith(".git") -or $rel.StartsWith("build") -or $rel.StartsWith("dist")) -and
    ($Extensions -contains $_.Extension.ToLowerInvariant() -or $_.Name -eq "CMakeLists.txt")
} | ForEach-Object {
    $Scanned++
    $bytes = [System.IO.File]::ReadAllBytes($_.FullName)
    $offset = 0
    if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) {
        $offset = 3
    }
    try {
        $text = $Utf8Strict.GetString($bytes, $offset, $bytes.Length - $offset)
    } catch {
        $Violations.Add("$($_.FullName): Invalid UTF-8 byte sequence")
        return
    }

    foreach ($pat in $MojibakePatterns) {
        if ($text.Contains($pat)) {
            # Exempt this verifier script's own comments if ever matched
            if ($_.Name -ne "verify-no-mojibake.ps1") {
                $Violations.Add("$($_.FullName): Contains mojibake sequence '$pat'")
            }
        }
    }
}

if ($Violations.Count -gt 0) {
    Write-Error ("Mojibake / encoding check FAILED ({0} violation(s)):`n - {1}" -f $Violations.Count, ($Violations -join "`n - "))
    exit 1
}

Write-Host "verify-no-mojibake: OK ($Scanned files verified clean UTF-8, 0 mojibake sequences)."
exit 0
