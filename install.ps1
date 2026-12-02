# ScreenPad Controller installer
# usage (in PowerShell):  irm https://raw.githubusercontent.com/Quiiks/ScreenPadController/main/install.ps1 | iex
$ErrorActionPreference = 'Stop'
$dir = Join-Path $env:LOCALAPPDATA 'Programs\ScreenPadController'
$zip = Join-Path $env:TEMP 'ScreenPadController-win-x64.zip'

Write-Host 'Downloading the latest ScreenPad Controller...'
Invoke-WebRequest 'https://github.com/Quiiks/ScreenPadController/releases/latest/download/ScreenPadController-win-x64.zip' -OutFile $zip -UseBasicParsing

# close the running bar so the files can be replaced (the helper service runs in session 0 and is updated below)
Get-Process ScreenPadController -ErrorAction SilentlyContinue | Where-Object { $_.SessionId -ne 0 } | Stop-Process -Force
Start-Sleep -Seconds 1

New-Item -ItemType Directory -Force $dir | Out-Null
Expand-Archive $zip -DestinationPath $dir -Force
Remove-Item $zip -Force

$exe = Join-Path $dir 'ScreenPadController.exe'
$installed = Join-Path $env:ProgramFiles 'ScreenPadController\ScreenPadController.exe'
if (Test-Path $installed) {
    # the helper service is already installed: update the Program Files copy too (one UAC prompt)
    Write-Host 'Updating the helper service (admin prompt)...'
    try {
        Start-Process $exe -ArgumentList '--install' -WorkingDirectory $dir -Verb RunAs -Wait
    } catch {
        Write-Host 'Admin prompt cancelled: the helper service was not updated.' -ForegroundColor Yellow
    }
    Start-Process $installed
} else {
    # first launch adds it to Windows startup and offers to install the helper + turn off ScreenXpert
    Start-Process $exe
}
Write-Host "ScreenPad Controller installed in $dir" -ForegroundColor Green
