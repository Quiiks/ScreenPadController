# ScreenPad Controller installer
# usage (dans PowerShell) :  irm https://raw.githubusercontent.com/Quiiks/ScreenPadController/main/install.ps1 | iex
$ErrorActionPreference = 'Stop'
$dir = Join-Path $env:LOCALAPPDATA 'Programs\ScreenPadController'
$zip = Join-Path $env:TEMP 'ScreenPadController-win-x64.zip'

Write-Host 'Downloading the latest ScreenPad Controller...'
Invoke-WebRequest 'https://github.com/Quiiks/ScreenPadController/releases/latest/download/ScreenPadController-win-x64.zip' -OutFile $zip -UseBasicParsing

# on ferme la barre pour pouvoir remplacer l'exe
# (le helper tourne en session 0, on le laisse, il est mis à jour plus bas)
Get-Process ScreenPadController -ErrorAction SilentlyContinue | Where-Object { $_.SessionId -ne 0 } | Stop-Process -Force
Start-Sleep -Seconds 1

New-Item -ItemType Directory -Force $dir | Out-Null
Expand-Archive $zip -DestinationPath $dir -Force
Remove-Item $zip -Force

$exe = Join-Path $dir 'ScreenPadController.exe'
$installed = Join-Path $env:ProgramFiles 'ScreenPadController\ScreenPadController.exe'
if (Test-Path $installed) {
    # le helper est déjà installé -> faut aussi update la copie dans Program Files (1 popup UAC)
    Write-Host 'Updating the helper service (admin prompt)...'
    try {
        Start-Process $exe -ArgumentList '--install' -WorkingDirectory $dir -Verb RunAs -Wait
    } catch {
        Write-Host 'Admin prompt cancelled: the helper service was not updated.' -ForegroundColor Yellow
    }
    Start-Process $installed
} else {
    # premier lancement : l'app s'ajoute au démarrage et propose d'installer le helper + couper ScreenXpert
    Start-Process $exe
}
Write-Host "ScreenPad Controller installed in $dir" -ForegroundColor Green
