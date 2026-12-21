# Copie le correctif dans le dossier du jeu. Les reglages deja presents (correctif.ini) sont gardes.
# Usage : powershell -ExecutionPolicy Bypass -File installer.ps1 [-Jeu "C:\Jeux\Graines de Genie CE2"]
param([string]$Jeu = 'C:\Jeux\Graines de Genie CE2')
$ErrorActionPreference = 'Stop'
$source = Join-Path $PSScriptRoot 'jeu'
$exe = Join-Path $Jeu 'Gdg.exe'

if (-not (Test-Path -LiteralPath $exe)) { Write-Host "Gdg.exe introuvable dans : $Jeu"; exit 1 }
if (Get-Process Gdg -ErrorAction SilentlyContinue) { Write-Host 'Le jeu est ouvert : ferme-le, puis relance ce script.'; exit 1 }

Copy-Item -LiteralPath "$source\ddraw.dll" -Destination "$Jeu\ddraw.dll" -Force
Write-Host 'ddraw.dll installee'

if (Test-Path -LiteralPath "$Jeu\correctif.ini") { Write-Host 'correctif.ini garde tel quel' }
else { Copy-Item -LiteralPath "$source\correctif.ini" -Destination $Jeu; Write-Host 'correctif.ini cree' }

# Sans swflash.ocx, le manifeste designerait un fichier absent : on ne l'installe qu'avec lui.
if (-not (Test-Path -LiteralPath "$Jeu\swflash.ocx")) {
    Write-Host 'swflash.ocx absent : les fiches Flash ne marcheront pas (voir README.md, "Flash").'
} else {
    $manifeste = "$Jeu\Gdg.exe.manifest"
    $avant = if (Test-Path -LiteralPath $manifeste) { (Get-FileHash -LiteralPath $manifeste).Hash }
    if ($avant -ne (Get-FileHash -LiteralPath "$source\Gdg.exe.manifest").Hash) {
        Copy-Item -LiteralPath "$source\Gdg.exe.manifest" -Destination $manifeste -Force
        # Windows garde en memoire l'ancien manifeste tant que la date de l'executable ne change pas.
        (Get-Item -LiteralPath $exe).LastWriteTime = Get-Date
        Write-Host 'Gdg.exe.manifest installe'
    } else { Write-Host 'Gdg.exe.manifest deja a jour' }
}
Write-Host 'Termine. Le jeu se lance avec : Gdg.exe /s=FR_FMCE2'
