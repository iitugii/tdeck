# "Setup Cortana.bat" does all of this and more. This is the by-hand version. Run from this folder in PowerShell:
#   powershell -ExecutionPolicy Bypass -File .\setup_windows.ps1
# It only touches this folder: makes a Python venv, installs the packages in
# requirements.txt, downloads one Piper voice and writes .env with a random token.
$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

if (-not (Get-Command py -ErrorAction SilentlyContinue)) {
    Write-Host "Install Python 3.12 from python.org first (tick 'Add python.exe to PATH')."; exit 1
}
if (-not (Test-Path .venv)) { py -3.12 -m venv .venv }
.\.venv\Scripts\python.exe -m pip install --upgrade pip
.\.venv\Scripts\python.exe -m pip install -r requirements.txt

New-Item -ItemType Directory -Force voices | Out-Null
if (-not (Test-Path voices\en_US-amy-medium.onnx)) {
    .\.venv\Scripts\python.exe -m piper.download_voices en_US-amy-medium --download-dir voices
}

if (-not (Test-Path .env)) {
    $bytes = New-Object byte[] 32
    [System.Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
    $token = [Convert]::ToBase64String($bytes).TrimEnd('=').Replace('+','-').Replace('/','_')
    (Get-Content .env.example) -replace 'paste-a-long-random-string-here', $token | Set-Content .env
    Write-Host "`nWrote .env. Put this same token in cortana_secrets.h on the T-Deck:`n$token`n"
}
Write-Host "Done. Start the bridge with start_bridge.bat"
