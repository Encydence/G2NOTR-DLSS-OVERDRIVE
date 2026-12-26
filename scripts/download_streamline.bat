@echo off
setlocal
title G2NOTR-DLSS-OVERDRIVE - NVIDIA Streamline Downloader
set "MOD_ROOT=%~dp0"

echo ====================================================================
echo  G2NOTR-DLSS-OVERDRIVE - Official NVIDIA Streamline SDK Downloader
echo ====================================================================
echo.
echo This script downloads the latest official NVIDIA Streamline
echo runtime binaries directly from:
echo   https://github.com/NVIDIA-RTX/Streamline/releases
echo and extracts the required DLLs into:
echo   %MOD_ROOT%streamline\
echo.

powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ErrorActionPreference = 'Stop';" ^
  "$ProgressPreference = 'SilentlyContinue';" ^
  "[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12;" ^
  "$targetDir = Join-Path $env:MOD_ROOT 'streamline';" ^
  "$tmpDir = Join-Path $env:TEMP ('G2NOTR_DLSS_SL_' + [guid]::NewGuid().ToString('N'));" ^
  "$zipPath = Join-Path $tmpDir 'streamline.zip';" ^
  "New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null;" ^
  "try {" ^
  "  Write-Host '[1/3] Querying latest NVIDIA-RTX/Streamline release...';" ^
  "  $headers = @{ 'User-Agent' = 'G2NOTR-DLSS-OVERDRIVE-Installer' };" ^
  "  $rel = Invoke-RestMethod -Uri 'https://api.github.com/repos/NVIDIA-RTX/Streamline/releases/latest' -Headers $headers;" ^
  "  $asset = $rel.assets | Where-Object { $_.name -match '^streamline-sdk-v[0-9.]+\.zip$' } | Select-Object -First 1;" ^
  "  if (-not $asset) { $asset = $rel.assets | Where-Object { $_.name -like '*.zip' -and $_.name -notmatch 'aarch64|arm64|linux|macos' } | Select-Object -First 1 };" ^
  "  if (-not $asset) { throw 'No Windows x64 .zip asset found in the latest NVIDIA-RTX/Streamline release.' };" ^
  "  Write-Host ('[2/3] Downloading ' + $asset.name + ' (' + $rel.tag_name + ')...');" ^
  "  Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zipPath -Headers $headers -UseBasicParsing;" ^
  "  Write-Host '[3/3] Extracting required Streamline DLLs to streamline\...';" ^
  "  Add-Type -AssemblyName System.IO.Compression.FileSystem;" ^
  "  $zip = [System.IO.Compression.ZipFile]::OpenRead($zipPath);" ^
  "  try {" ^
  "    New-Item -ItemType Directory -Force -Path $targetDir | Out-Null;" ^
  "    $required = @('sl.interposer.dll','sl.common.dll','sl.dlss.dll','sl.dlss_g.dll','sl.reflex.dll','sl.pcl.dll');" ^
  "    $optional = @('nvngx_dlss.dll','nvngx_dlssg.dll');" ^
  "    $prodOk = $true;" ^
  "    foreach ($name in $required) {" ^
  "      $m = $zip.Entries | Where-Object { ($_.FullName -replace '\\','/') -match ('(^|/)bin/x64/' + [regex]::Escape($name) + '$') } | Select-Object -First 1;" ^
  "      if (-not $m) { $prodOk = $false; break }" ^
  "    };" ^
  "    $prefix = if ($prodOk) { '(^|/)bin/x64/' } else { '(^|/)bin/x64/development/' };" ^
  "    $flavor = if ($prodOk) { 'production (bin/x64)' } else { 'development (bin/x64/development)' };" ^
  "    Write-Host ('      Using ' + $flavor + ' binaries.');" ^
  "    foreach ($name in ($required + $optional)) {" ^
  "      $entry = $zip.Entries | Where-Object { ($_.FullName -replace '\\','/') -match ($prefix + [regex]::Escape($name) + '$') } | Select-Object -First 1;" ^
  "      if (-not $entry -and ($required -contains $name)) {" ^
  "        $entry = $zip.Entries | Where-Object { $_.Name -ieq $name -and ($_.FullName -replace '\\','/') -match 'x64' } | Select-Object -First 1;" ^
  "      };" ^
  "      if ($entry) {" ^
  "        $dest = Join-Path $targetDir $name;" ^
  "        [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest, $true);" ^
  "        Write-Host ('      Extracted: ' + $name);" ^
  "      } elseif ($required -contains $name) {" ^
  "        throw ('Required file not found in archive: ' + $name);" ^
  "      }" ^
  "    }" ^
  "  } finally { $zip.Dispose() };" ^
  "  Write-Host '';" ^
  "  Write-Host ('Success! Streamline DLLs installed to: ' + $targetDir) -ForegroundColor Green;" ^
  "} finally {" ^
  "  Remove-Item -Recurse -Force $tmpDir -ErrorAction SilentlyContinue;" ^
  "}"

if errorlevel 1 (
  echo.
  echo Download failed. You can manually download the DLLs from:
  echo   https://github.com/NVIDIA-RTX/Streamline/releases
  echo and place them inside: %MOD_ROOT%streamline\
)

echo.
pause
