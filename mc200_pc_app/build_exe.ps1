# Budowanie aplikacji PySide6 (.exe) + instalatora NSIS (MercusysMC200_Setup.exe)
# Zalecany Python 3.12 lub 3.13 (z powodu gotowych wheeli PySide6/PyInstaller)
$ErrorActionPreference = "Stop"

$pyCmd = "python"
if (Get-Command py -ErrorAction SilentlyContinue) {
    $py313 = & py -3.13 --version 2>$null
    if ($LASTEXITCODE -eq 0) { $pyCmd = "py -3.13" }
    else {
        $py312 = & py -3.12 --version 2>$null
        if ($LASTEXITCODE -eq 0) { $pyCmd = "py -3.12" }
    }
}

if (!(Test-Path .\.venv_gui\Scripts\python.exe)) {
    Invoke-Expression "$pyCmd -m venv .venv_gui"
}

.\.venv_gui\Scripts\python.exe -m pip install --upgrade pip
.\.venv_gui\Scripts\python.exe -m pip install -r requirements-gui.txt

# Budowanie pojedynczego samowystarczalnego .exe przez PyInstaller
.\.venv_gui\Scripts\pyinstaller.exe `
    --noconfirm `
    --clean `
    --windowed `
    --onefile `
    --icon app.ico `
    --add-data "app.ico;." `
    --name MercusysMC200 `
    gui_main.py

# Dołącz ffmpeg.exe obok MercusysMC200.exe w dist\
$ffmpegPath = (Get-Command ffmpeg.exe -ErrorAction SilentlyContinue).Source
if (-not $ffmpegPath) {
    $wingetLink = Join-Path $env:LOCALAPPDATA "Microsoft\WinGet\Links\ffmpeg.exe"
    if (Test-Path $wingetLink) { $ffmpegPath = $wingetLink }
}
if ($ffmpegPath -and (Test-Path $ffmpegPath)) {
    Copy-Item $ffmpegPath "dist\ffmpeg.exe" -Force
    Write-Host "Skopiowano ffmpeg.exe do dist\"
} else {
    Write-Warning "Nie znaleziono ffmpeg.exe - podgląd wideo będzie szukał go w PATH."
}

# Budowanie instalatora NSIS
$makensis = (Get-Command makensis.exe -ErrorAction SilentlyContinue).Source
if (-not $makensis -and (Test-Path "C:\Program Files (x86)\NSIS\makensis.exe")) {
    $makensis = "C:\Program Files (x86)\NSIS\makensis.exe"
}
if ($makensis) {
    & $makensis installer.nsi
    Write-Host "Gotowe! Utworzono instalator: MercusysMC200_Setup.exe"
} else {
    Write-Warning "Nie znaleziono makensis.exe (NSIS). Zainstaluj NSIS (winget install NSIS.NSIS) i uruchom: makensis installer.nsi"
}
