# Graines de Génie CE2 sous Windows 11

Correctif de compatibilité pour *Graines de Génie CE2* (TLC-Edusoft, 2000), un jeu prévu pour Windows 98.
Il s'agit d'une `ddraw.dll` écrite pour ce jeu et placée dans son dossier. Les fichiers d'origine ne sont pas modifiés.

**Le jeu n'est pas fourni** : il faut ton propre CD pour l'installer. Ensuite, il n'est plus nécessaire pour jouer.

## Installation

1. **Copier le jeu en entier.** L'installation « medium » laisse une partie des données sur le CD.
   Copie le dossier installé, puis complète avec le contenu du dossier `Gdg2M` du CD, dans un dossier hors de `Program Files`
   (par exemple `C:\Jeux\Graines de Genie CE2`).
2. **Flash.** Extrais `SWFLASH.OCX` de `Extras\Flash4\InstallAXFlash.exe` (sur le CD) avec 7-Zip et mets-le dans le dossier du jeu
   sous le nom `swflash.ocx`. Rien n'est installé dans Windows : `Gdg.exe.manifest` le réserve au jeu.
3. **Le correctif.** Jeu fermé et CD dans le lecteur (seulement la première fois), depuis ce dossier :

   ```powershell
   powershell -ExecutionPolicy Bypass -File installer.ps1 -Jeu "C:\Jeux\Graines de Genie CE2"
   ```

   Le script copie aussi les fichiers qui manqueraient, puis règle le jeu pour qu'il se passe du CD.

4. **Lancer** `Gdg.exe /s=FR_FMCE2` (l'option est obligatoire, sinon : « FR_FMCE2 not installed »). Le plus simple est un raccourci.

Ne pas activer le mode de compatibilité Windows 98 sur `Gdg.exe`, et laisser `config.ini` en 800×600 :
une résolution plus grande fait planter le jeu dans le jardin.

## Jouer sans le CD

Le jeu a un mode « installation complète » : `type_inst=3` dans `pack00\pack.cfg`. Il ne demande alors plus le disque et n'y cherche
plus rien. L'installeur d'origine met `2`, d'où le message « Insérez le disque ». `installer.ps1` ne fait ce changement
qu'après avoir vérifié que tous les fichiers du CD sont dans le dossier du jeu ; l'ancien réglage est gardé dans `pack.cfg.bak`.

## Réglages : `correctif.ini`

| Réglage | Effet |
|---|---|
| `ecran` | `petit` : fenêtre sur le plus petit écran ; `principal` : sur l'écran principal |
| `souris_retenue` | `1` : la souris reste dans la fenêtre. Ctrl+Tab la libère, un clic dans le jeu la reprend |
| `journal` | `1` : écrit `correctif.log` dans le dossier du jeu |
| `pause`, `un_coeur` | à laisser à `1`, sinon la vidéo d'introduction se fige |

## Ce qui est corrigé

| Symptôme | Cause | Correction dans `src/ddraw.cpp` |
|---|---|---|
| Vidéo d'introduction figée | le jeu tourne à vide sans rendre la main | `My_PeekMessageA`, un seul cœur |
| Scintillement, barre du bas noire | la barre est en GDI, pas en DirectDraw : la recouvrir la fait clignoter | seule la zone du jardin est copiée à l'écran |
| Éléments superposés, fond absent | images de fond 16 bits refusées par un écran 32 bits | `My_CreateBitmapIndirect` |
| Blocs hors de la fenêtre | positions calculées depuis le coin de l'écran | `My_CreateWindowExA`, `My_SetWindowPos`, `My_MoveWindow` |
| Pointeur invisible dans le jardin | le jardin dessine son pointeur à la position brute de l'écran | `Ptf_GetCursorPos` et voisines |
| Souris qui sort de la fenêtre | le jeu se croit en plein écran | `UpdateMouseHold` |
| Petits blocages de la souris | une pause au premier `PeekMessage` vide fait sauter des images | pause au deuxième seulement, `timeBeginPeriod(1)` |
| Avertissements sur les polices | polices du jeu non chargées | `LoadGameFonts` |
| Héros absent de l'écran du joueur | l'animation attend un son qui a calé, puis une relance la cache | `Lib_SmackWait`, `Wel_Timeout` |

Sur l'écran du joueur, les deux petits carrés de la liste sont les flèches de défilement désactivées d'origine, pas un défaut.
La démonstration (clic sur le visage) dure 94 secondes et ne peut pas être passée : c'est aussi d'origine.

## Compiler

Il faut [w64devkit](https://github.com/skeeto/w64devkit) en version **x86** (le jeu est en 32 bits). Depuis Git Bash :

```sh
W64=/chemin/vers/w64devkit/bin sh compiler.sh
```

Le résultat remplace `jeu/ddraw.dll`. Relance ensuite `installer.ps1`.

## Chercher un nouveau défaut

Mets `journal=1`, reproduis le problème, puis lis `correctif.log` :

- `NON GERE` : appel DirectDraw que la DLL ne connaît pas ;
- `images=…` : une ligne par seconde dans le jardin (normal : environ 100 images, écart maximal d'environ 12 ms) ;
- `son cale` : animation relancée parce que son son n'avançait plus ;
- `relance ignoree` : le héros parlait encore quand la relance est arrivée.

Les adresses internes utilisées (`GdgWel+0x2560`, `GdgWel+0xB1DC`, `GdgPtf+0xB000`…) valent pour les DLL datées du 12 juillet 2000.
Une autre édition du jeu peut demander de les adapter.

## Limites connues

- La cause exacte du son qui cale n'a pas été trouvée. La correction a été vérifiée en simulant la panne (`TEST_BLOCAGE`).
- Pas encore testés : Alt+Tab, déplacement d'objets dans le jardin, activités de maths, atlas, impression, longues parties.
