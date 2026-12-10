# Soundboard + plugin AmpliGame D6

Un vrai logiciel Windows (C++ natif, aucune dépendance) qui joue tes sons dans ton micro, avec :

- une fenêtre native : liste des sons, volume par son, choix des sorties ;
- des **raccourcis clavier globaux** (un par son + un « Tout arrêter ») qui marchent même quand le jeu est au premier plan ;
- un **plugin pour le D6** (`Soundboard-D6.streamDeckPlugin`) qui joue un son depuis une touche.

## 1. Lancer le Soundboard

Dézippe `Soundboard-Windows.zip` où tu veux et lance `soundboard.exe` (Windows peut afficher un avertissement SmartScreen : le programme n'est pas signé).
Tes sons et réglages sont enregistrés dans `%APPDATA%\Soundboard`.

Ajouter des sons : bouton « Ajouter des sons… » ou glisser-déposer dans la fenêtre. Formats : WAV, MP3, M4A/AAC, FLAC, WMA (l'OGG n'est pas géré par Windows). Double-clic sur un son = le jouer.

## 2. Envoyer les sons dans le micro

Windows ne permet pas de « jouer dans le micro » sans câble virtuel :

1. Installe **VB-CABLE** (vb-audio.com/Cable), gratuit.
2. Dans le Soundboard, **Sortie vers le micro** = « CABLE Input (VB-Audio Virtual Cable) ». **Retour casque** = tes écouteurs (pour t'entendre).
3. Dans Discord / OBS / ton jeu, choisis **« CABLE Output »** comme micro.
4. Pour que ta voix passe aussi : Paramètres de son > Enregistrement > ton vrai micro > Propriétés > onglet **Écouter** > « Écouter ce périphérique » > lecture via **CABLE Input**.

Si la sortie ne marche pas, le message d'erreur s'affiche en bas de la fenêtre.

## 3. Lancer un son depuis le D6

### Méthode A : le plugin
Double-clique `Soundboard-D6.streamDeckPlugin` (ou copie le dossier `com.multitonic.soundboard.sdPlugin` dans le dossier des plugins du logiciel Fifine) puis redémarre le logiciel du D6. Node.js 22+ doit être installé si le logiciel n'en embarque pas.
Touche > « Jouer un son » > choisis le son (bouton « Actualiser » si tu viens d'en ajouter) et le comportement si on réappuie : relancer, arrêter ou superposer. Le Soundboard doit tourner.

### Méthode B : un raccourci clavier (marche sans plugin)
1. Dans le Soundboard, sélectionne un son, clique dans la case du raccourci, appuie sur une combinaison (ex. Ctrl+Alt+1) puis « Définir ».
2. Dans le logiciel du D6, mets sur la touche l'action « raccourci clavier / hotkey » avec la même combinaison.
Une touche seule devient automatiquement Ctrl+Alt+touche pour ne pas gêner la frappe.

## Compiler soi-même

    cmake -B build -A x64
    cmake --build build --config Release

(Visual Studio 2019+ avec CMake.) Le dépôt contient aussi un workflow GitHub Actions qui compile, teste (décodage de plusieurs formats, API) et publie la release « latest ».

## Sécurité

L'API du plugin n'écoute que sur 127.0.0.1:8765 (`--port N` pour changer) et refuse les requêtes venant d'autres sites web.
