# Removes the mod from the game folder, returning the game to normal.
#
#   powershell -ExecutionPolicy Bypass -File tools\undeploy.ps1

param(
   [string]$GameData = "C:\Program Files (x86)\Steam\steamapps\common\Star Wars Battlefront II Classic\GameData"
)

# winmm.dll is from the first loader attempt; removed here too so it never lingers.
foreach ($f in "dsound.dll", "winmm.dll") {
   $path = Join-Path $GameData $f
   if (Test-Path $path) { Remove-Item $path -Force; Write-Host "Removed $f" }
}

$gct = Join-Path $GameData "gct"
if (Test-Path $gct) { Remove-Item $gct -Recurse -Force; Write-Host "Removed the gct folder" }
