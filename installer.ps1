# Copie le correctif dans le dossier du jeu. Les reglages deja presents (correctif.ini) sont gardes.
# Si le CD est dans le lecteur, les fichiers qui manquent sont copies, puis le jeu est regle pour s'en passer.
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

# ---- jouer sans le CD
# pack.cfg indique ou sont les donnees : type_inst=3 = installation complete, le jeu ne demande plus le disque
# et n'y cherche plus rien. L'installeur d'origine met 2 et laisse une partie des donnees sur le CD.
$cfg = "$Jeu\pack00\pack.cfg"
$ansi = [Text.Encoding]::GetEncoding(1252)
if (-not (Test-Path -LiteralPath $cfg)) { Write-Host "pack.cfg introuvable : $cfg"; exit 1 }
$texte = [IO.File]::ReadAllText($cfg, $ansi)
if ($texte -match '(?m)^type_inst=3\s*$') { Write-Host 'Le jeu se passe deja du CD' }
else {
    # Emplacement note par le jeu, sinon tout lecteur de CD qui contient le dossier Gdg2M.
    $lieux = @(if ($texte -match '(?m)^path_inst="?([^"\r\n]+)') { $Matches[1].TrimEnd('\') })
    $lieux += [IO.DriveInfo]::GetDrives() | Where-Object { $_.DriveType -eq 'CDRom' -and $_.IsReady } | ForEach-Object { "$($_.Name)Gdg2M" }
    $cd = $lieux | Where-Object { Test-Path -LiteralPath "$_\Rsc" } | Select-Object -First 1
    if (-not $cd) {
        Write-Host 'CD absent : mets-le dans le lecteur et relance ce script une fois, pour verifier que la copie est complete.'
        exit 1
    }
    $manquants = @(Get-ChildItem -LiteralPath $cd -Recurse -File | Where-Object {
        $copie = Get-Item -LiteralPath ($Jeu + $_.FullName.Substring($cd.Length)) -ErrorAction SilentlyContinue
        -not $copie -or ($copie.Length -ne $_.Length -and $_.Name -notin 'config.ini', 'pack.cfg')
    })
    foreach ($f in $manquants) {
        $copie = $Jeu + $f.FullName.Substring($cd.Length)
        New-Item -ItemType Directory -Force -Path (Split-Path $copie) | Out-Null
        Copy-Item -LiteralPath $f.FullName -Destination $copie -Force
        (Get-Item -LiteralPath $copie).IsReadOnly = $false
    }
    Write-Host "$($manquants.Count) fichier(s) copie(s) depuis le CD"
    if ($texte -notmatch '(?m)^type_inst=\d+') { Write-Host 'type_inst absent de pack.cfg : reglage impossible'; exit 1 }
    if (-not (Test-Path -LiteralPath "$cfg.bak")) { Copy-Item -LiteralPath $cfg -Destination "$cfg.bak" }
    [IO.File]::WriteAllText($cfg, ($texte -replace '(?m)^type_inst=\d+', 'type_inst=3'), $ansi)
    Write-Host 'Le jeu se passe maintenant du CD'
}
Write-Host 'Termine. Le jeu se lance avec : Gdg.exe /s=FR_FMCE2'
