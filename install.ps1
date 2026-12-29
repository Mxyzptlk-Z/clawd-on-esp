param(
  [string]$Release = "latest"
)
$ErrorActionPreference = "Stop"
$owner = "Mxyzptlk-Z"
$repository = "clawd-on-esp"
$architecture = if ([Environment]::Is64BitOperatingSystem) { "x64" } else { throw "Unsupported Windows architecture" }
$asset = "clawd-on-esp-desktop-windows-$architecture.exe"
if ($Release -eq "latest") {
  $url = "https://github.com/$owner/$repository/releases/latest/download/$asset"
} else {
  $url = "https://github.com/$owner/$repository/releases/download/$Release/$asset"
}
$downloadDir = Join-Path $PSScriptRoot "build\releases"
New-Item -ItemType Directory -Force -Path $downloadDir | Out-Null
$installer = Join-Path $downloadDir $asset
Write-Host "Downloading integrated Clawd on Desk for Windows/$architecture"
Invoke-WebRequest -Uri $url -OutFile $installer
Start-Process -FilePath $installer -Wait
Write-Host "Integrated Clawd on Desk installed."
Write-Host "The original Clawd source is not needed at runtime."
