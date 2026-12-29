param(
  [string]$Release = "latest"
)
$ErrorActionPreference = "Stop"
$owner = "Mxyzptlk-Z"
$repository = "clawd-on-esp"
$rawArchitecture = if ($env:PROCESSOR_ARCHITEW6432) { $env:PROCESSOR_ARCHITEW6432 } else { $env:PROCESSOR_ARCHITECTURE }
$architecture = switch ($rawArchitecture.ToUpperInvariant()) {
  "ARM64" { "arm64"; break }
  "AMD64" { "x64"; break }
  "X86_64" { "x64"; break }
  default { throw "Unsupported Windows architecture: $rawArchitecture" }
}
$releaseUrl = if ($Release -eq "latest") {
  "https://api.github.com/repos/$owner/$repository/releases/latest"
} else {
  $encodedRelease = [uri]::EscapeDataString($Release)
  "https://api.github.com/repos/$owner/$repository/releases/tags/$encodedRelease"
}
$releaseInfo = Invoke-RestMethod -Headers @{ "User-Agent" = "clawd-on-esp-installer" } -Uri $releaseUrl
$asset = $releaseInfo.assets |
  Where-Object { $_.name -like "Clawd-on-Desk-Setup-*-$architecture.exe" } |
  Select-Object -First 1
if (-not $asset) {
  throw "No original Clawd on Desk Windows/$architecture installer was found in release $Release"
}
$downloadDir = Join-Path $PSScriptRoot "build\releases"
New-Item -ItemType Directory -Force -Path $downloadDir | Out-Null
$installer = Join-Path $downloadDir $asset.name
Write-Host "Downloading the original Clawd on Desk artifact for Windows/$architecture"
Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $installer
Start-Process -FilePath $installer -Wait
Write-Host "Clawd on Desk installed with the ESP32 mirror integration."
Write-Host "The original Clawd source is not needed at runtime."
