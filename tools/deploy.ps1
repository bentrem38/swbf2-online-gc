# Copies a build into the game folder for testing.
#
#   powershell -ExecutionPolicy Bypass -File tools\deploy.ps1
#
# If you get "access denied", run the terminal as administrator, since the
# game folder is under Program Files.

param(
   [string]$GameData = "C:\Program Files (x86)\Steam\steamapps\common\Star Wars Battlefront II Classic\GameData",
   [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build\$Config"

if (-not (Test-Path (Join-Path $GameData "BattlefrontII.exe"))) {
   throw "BattlefrontII.exe not found in $GameData. Pass -GameData with the right folder."
}
foreach ($f in "dsound.dll", "gct.dll") {
   if (-not (Test-Path (Join-Path $build $f))) { throw "$f not found in $build. Build first." }
}

$gct = Join-Path $GameData "gct"
New-Item -ItemType Directory -Force -Path $gct | Out-Null

Copy-Item (Join-Path $build "dsound.dll") $GameData -Force
Copy-Item (Join-Path $build "gct.dll") $gct -Force

$scripts = Join-Path $gct "scripts"
New-Item -ItemType Directory -Force -Path $scripts | Out-Null
Copy-Item (Join-Path $root "scripts\*.lua") $scripts -Force

Write-Host "Deployed $Config build to $GameData"
