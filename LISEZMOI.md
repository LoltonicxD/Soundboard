# Soundboard + plugin AmpliGame D6

Deux parties :

- **Soundboard** (C++17, sans dépendance) : tu y ajoutes tes sons, il les joue vers le périphérique audio de ton choix (un câble audio virtuel qui sert de micro). Interface = page web locale.
- **Plugin D6** (`com.multitonic.soundboard.sdPlugin`) : une touche du D6 = un son. Actions « Jouer un son » et « Tout arrêter ».

## 1. Compiler le Soundboard (Windows)

Prérequis : CMake et un compilateur C++17 (Visual Studio 2019+ ou MinGW-w64).

    cmake -B build
    cmake --build build --config Release

L'exécutable est dans `build/Release/soundboard.exe` (ou `build/soundboard.exe` avec MinGW) et le dossier `web/` est copié à côté.
Lance-le depuis un dossier où tu peux écrire (pas `Program Files`) : il crée `sounds/` et `soundboard.cfg` à côté de l'exécutable.
Il ouvre la page http://127.0.0.1:8765 ; `--port N` change le port, `--no-browser` n'ouvre pas la page.

> Le code a été testé sous Linux (sortie audio vers fichier). Seule la partie qui parle à la carte son Windows (`src/audio_win.cpp`, waveOut) n'a pas pu être exécutée avant livraison.

## 2. Envoyer les sons dans le micro

Windows ne permet pas de « jouer dans le micro » sans câble virtuel :

1. Installe **VB-CABLE** (vb-audio.com/Cable), gratuit.
2. Dans le Soundboard, **Sortie vers le micro** = « CABLE Input (VB-Audio Virtual Cable) ». **Retour casque** = tes écouteurs (pour t'entendre).
3. Dans Discord / OBS / ton jeu, choisis **« CABLE Output »** comme micro.
4. Pour que ta voix passe aussi : Paramètres de son > Enregistrement > ton vrai micro > Propriétés > onglet **Écouter** > « Écouter ce périphérique » > lecture via **CABLE Input**.

## 3. Ajouter des sons

Bouton « Ajouter des sons » ou glisser-déposer (WAV, MP3, OGG, M4A, FLAC…). Le navigateur décode et convertit en WAV, le programme enregistre dans `sounds/`. Chaque son a son propre volume.

## 4. Plugin D6

Copie `com.multitonic.soundboard.sdPlugin` dans le dossier des plugins du logiciel Fifine et redémarre-le. Node.js 22+ doit être installé si le logiciel n'en embarque pas. Le Soundboard doit tourner.
Touche > « Jouer un son » > choisis le son dans la liste (bouton « Actualiser » si tu viens d'en ajouter) et le comportement si on réappuie : relancer, arrêter (play/stop) ou superposer.

## Sécurité

Le serveur n'écoute que sur 127.0.0.1 et refuse les requêtes d'autres sites web (contrôle des en-têtes Host et Origin).
