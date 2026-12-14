# Builds the zip players extract into their GameData folder:
#   dsound.dll
#   gct\gct.dll
#   gct\scripts\*.lua
#
#   powershell -ExecutionPolicy Bypass -File tools\package.ps1
#
# Output: dist\swbf2-online-gc-<version>.zip

param(
   [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build\$Config"

foreach ($f in "dsound.dll", "gct.dll") {
   if (-not (Test-Path (Join-Path $build $f))) { throw "$f not found in $build. Build first." }
}

$versionLine = Select-String -Path (Join-Path $root "src\gct\version.hpp") -Pattern '#define GCT_VERSION "(.+)"'
$version = $versionLine.Matches[0].Groups[1].Value

$stage = Join-Path $root "dist\stage"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path (Join-Path $stage "gct\scripts") | Out-Null

Copy-Item (Join-Path $build "dsound.dll") $stage
Copy-Item (Join-Path $build "gct.dll") (Join-Path $stage "gct")
Copy-Item (Join-Path $root "scripts\*.lua") (Join-Path $stage "gct\scripts")

$zip = Join-Path $root "dist\swbf2-online-gc-$version.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $zip
Remove-Item $stage -Recurse -Force

Write-Host "Created $zip"
Write-Host "Extract it into the game's GameData folder."
