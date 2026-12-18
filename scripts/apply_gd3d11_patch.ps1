param(
    [Parameter(Mandatory = $true)]
    [string]$GD3D11RepoPath
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$TargetEngineDir = Join-Path $GD3D11RepoPath "D3D11Engine"
$TargetShaderDir = Join-Path $TargetEngineDir "Shaders"

if (-not (Test-Path $TargetEngineDir)) {
    throw "Could not find D3D11Engine folder inside '$GD3D11RepoPath'. Pass the root directory of a SaiyansKing/GD3D11 clone."
}

Write-Host "Copying G2DLSSIntegration files into $TargetEngineDir..." -ForegroundColor Cyan
Copy-Item -Force (Join-Path $RepoRoot "include\g2_dlss_api.h") $TargetEngineDir
Copy-Item -Force (Join-Path $RepoRoot "gd3d11_integration\D3D11Engine\G2DLSSIntegration.h") $TargetEngineDir
Copy-Item -Force (Join-Path $RepoRoot "gd3d11_integration\D3D11Engine\G2DLSSIntegration.cpp") $TargetEngineDir

if (Test-Path $TargetShaderDir) {
    Copy-Item -Force (Join-Path $RepoRoot "gd3d11_integration\D3D11Engine\Shaders\VS_VelocityOverlay.hlsl") $TargetShaderDir
}

Write-Host ""
Write-Host "Integration files installed successfully!" -ForegroundColor Green
Write-Host "Next steps:"
Write-Host "  1. Add G2DLSSIntegration.h and G2DLSSIntegration.cpp to D3D11Engine.vcxproj"
Write-Host "  2. Wire the 6 hook calls documented in gd3d11_integration\GD3D11_PATCH_GUIDE.md"
Write-Host "  3. Build GD3D11 (Win32 Release) and drop G2_DLSS_Bridge32.dll + G2_DLSS_Host64.exe + G2NOTR_DLSS_OVERDRIVE.ini into <Gothic II>\System\ (or Workshop mod System\)"
