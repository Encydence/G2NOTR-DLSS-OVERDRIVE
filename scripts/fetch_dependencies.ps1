param(
    [string]$StreamlineBranch = "main"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$ExternalDir = Join-Path $RepoRoot "external"
$StreamlineDir = Join-Path $ExternalDir "Streamline"

if (-not (Test-Path $ExternalDir)) {
    New-Item -ItemType Directory -Path $ExternalDir | Out-Null
}

if (-not (Test-Path (Join-Path $StreamlineDir "include\sl.h"))) {
    Write-Host "Cloning official NVIDIA-RTX/Streamline headers ($StreamlineBranch)..." -ForegroundColor Cyan
    git clone --depth 1 --branch $StreamlineBranch https://github.com/NVIDIA-RTX/Streamline.git $StreamlineDir
} else {
    Write-Host "NVIDIA-RTX/Streamline already present at $StreamlineDir" -ForegroundColor Green
}
