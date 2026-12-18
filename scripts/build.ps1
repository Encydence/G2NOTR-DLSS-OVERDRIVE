param(
    [ValidateSet("Debug", "Release", "RelWithDebInfo")]
    [string]$Configuration = "Release",
    [switch]$UseOfficialStreamlineSdk
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Build32  = Join-Path $RepoRoot "build\win32"
$Build64  = Join-Path $RepoRoot "build\x64"
$DistDir  = Join-Path $RepoRoot "dist"

$slFlag = if ($UseOfficialStreamlineSdk) { "ON" } else { "OFF" }

Write-Host "=== [1/2] Building 32-bit G2_DLSS_Bridge32.dll (Win32) ===" -ForegroundColor Cyan
cmake -S $RepoRoot -B $Build32 -A Win32
cmake --build $Build32 --config $Configuration --parallel

Write-Host "=== [2/2] Building 64-bit G2_DLSS_Host64.exe (x64, OfficialSL=$slFlag) ===" -ForegroundColor Cyan
cmake -S $RepoRoot -B $Build64 -A x64 "-DUSE_OFFICIAL_STREAMLINE_SDK=$slFlag"
cmake --build $Build64 --config $Configuration --parallel

Write-Host "=== Staging distribution package in $DistDir ===" -ForegroundColor Green
New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $DistDir "streamline") | Out-Null

Copy-Item -Force (Join-Path $Build32 "$Configuration\G2_DLSS_Bridge32.dll") $DistDir
Copy-Item -Force (Join-Path $Build32 "$Configuration\G2_DLSS_Bridge32.lib") $DistDir
Copy-Item -Force (Join-Path $Build64 "$Configuration\G2_DLSS_Host64.exe")   $DistDir
Copy-Item -Force (Join-Path $RepoRoot "config\G2NOTR_DLSS_OVERDRIVE.ini")  $DistDir

Write-Host "Done! Copy contents of dist\ into <Gothic II>\System\ (or your local Steam Workshop mod folder) and place NVIDIA Streamline DLLs into streamline\." -ForegroundColor Green
