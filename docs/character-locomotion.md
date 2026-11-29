# ENDURANCE — déplacement et animation hybride

`Terrain.scene` active le personnage, le contrôleur et les collisions du terrain.
`CharacterPreview.scene` permet de voir le personnage et ses mouvements secondaires
sans déplacement. Le corps est normalisé à 1,70 m à partir du FBX livré.

## Commandes

| Action | Commande |
| --- | --- |
| Avancer / direction | ZQSD ou WASD, relativement à la caméra |
| Freiner | Direction opposée à la vitesse acquise |
| Reculer à faible vitesse | S, après le freinage si le personnage courait |
| Regarder autour du personnage | Maintenir le bouton droit et déplacer la souris |
| Distance de caméra | Molette |
| Sauter / quitter une prise vers le haut | Espace |
| Chercher / conserver une prise de rebord | Maintenir E |
| Lâcher une prise | Ctrl gauche |

Le grappin, son impulsion, ses entrées et son réticule ont été retirés. Le bouton
droit commande uniquement la caméra. Les clips de suspension restent disponibles
pour les prochaines étapes du gameplay.

## Bibliothèque d'animations

Le fichier `ENDURANCE/Ressources/Model/Character/Endurance.fbx` contient 13 actions.
Les noms sont reconnus indépendamment du préfixe FBX `Armature|`, de leur casse et
des suffixes de préparation comme `_inplace`.

| Action exportée | Utilisation |
| --- | --- |
| `Idle_6`, `Idle_7` | Sélection aléatoire aux changements de cycle au repos |
| `Long_Breathe_and_Look_Around` | Variation après un repos prolongé |
| `Walk_Backward_inplace` | Recul lent |
| `Quick_Walk` | Début de déplacement |
| `Running` | Course intermédiaire |
| `Lean_Forward_Sprint_inplace` | Sprint, puis appuis accélérés à grande vitesse |
| `Run_to_Walk_Transition_inplace` | Ralentissement modéré |
| `slide_stop` | Freinage à grande vitesse, maintien puis redressement |
| `Bar_Hang_Idle` | Pose de suspension pour les prises existantes |
| `Rope_Hang_Idle` | Conservée pour une future suspension au grappin, sans activation actuelle |
| `Arise`, `T-Pose` | Non utilisées par la locomotion |

Dans cet export, `Walk_Backward_inplace` est une pose figée : ses courbes de
translation, rotation et échelle sont constantes sur les 53 échantillons. Le
contrôleur sélectionne bien cette action en recul, mais les jambes ne pourront
marcher qu'après correction/réexport du clip dans Blender. Le test d'import
signale cette limite de l'asset.

La bibliothèque fournie ne comporte pas de clip de saut ou de chute. Dans ces
états, la dernière pose issue d'un clip est conservée; aucun mouvement aérien
synthétique ne remplace l'animation manquante. La gravité, les collisions et le
contrôle aérien limité restent actifs.

Le FBX actuel contient des échantillons à 60 Hz. Le sprint dure 35 échantillons
(indices 0–34). Les repères de contact confirmés sont **13–24 à gauche** et
**33–35 puis 0–5 à droite** : le contact droit traverse la frontière de boucle.
Le début 33 et la fin 5 décrivent explicitement cet intervalle circulaire.
L'accélération de lecture reste continue lors du passage de la fin au début du
clip. Les réglages du Character Manager permettent de modifier les quatre bornes,
le FPS de référence et la première frame de référence; la configuration livrée
utilise une origine 0 et le FPS exporté. Si un prochain export rend un intervalle
invalide, la mesure des contacts depuis les pieds peut servir de repli et les
diagnostics indiquent alors le décalage.

Le clip de glissade contient 91 échantillons. Les repères de maintien à 45 et de
fin de redressement à 91 sont exprimés en frames d'animation à partir de 1, avec
conversion vers le temps du clip. Ils sont configurables. Le maintien empêche de
jouer prématurément le redressement; la sortie revient ensuite à la locomotion
sans poursuivre une éventuelle portion de course ajoutée après le redressement.

## Déplacement et transitions

La propulsion sur sol plat atteint 40 m/s après environ 15 secondes. Le départ
réagit davantage qu'auparavant; l'accélération diminue progressivement à mesure
que la vitesse monte. Le freinage opposé conserve la direction du corps pendant
la perte de vitesse, puis autorise le recul à environ 2,3 m/s. Relâcher les
commandes ralentit aussi le personnage, sans le laisser dériver longuement.

Les seuils de base sont 4,5 m/s pour la course, 13 m/s pour le sprint et 14 m/s
pour le freinage glissé. Les changements entre clips sont fondus en poses locales
avec interpolation des rotations. Un changement de direction ou de caméra ne
réinitialise pas le cycle de marche/course. Au-delà de 25 m/s, le sprint peut
accélérer progressivement ses phases de contact, avec un coefficient maximal de
2,8, tout en préservant davantage la phase de retour des jambes.

La capsule physique reste l'autorité pour la position monde. Le mouvement de
racine des clips est neutralisé pour éviter un second déplacement du personnage;
les mouvements locaux du bassin sont conservés autant que possible. Les collisions
par balayage enlèvent la vitesse entrante et gardent la composante tangentielle.
Les descentes peuvent dépasser le plafond de propulsion, les montées ralentissent
l'élan. L'immobilité reste possible sur une pente praticable.

## Pose, caméra et mouvements secondaires

L'ordre de composition est : état physique, animation enregistrée, ajustements
légers des pieds et du regard, cheveux, puis ceinture. L'ancienne génération
complète de foulées, de gestes des bras et de réactions aériennes a été retirée.
Les jambes gardent leurs longueurs; l'IK de sol est bornée et amortie pour ne pas
écraser une jambe en phase de retour. Au repos, les appuis peuvent conserver une
ancre locale au support mobile. Le regard se raccorde progressivement à la
direction de caméra.

La caméra possède un pivot indépendant de l'orientation du corps. Les commandes
d'orbite, les rotations visuelles et le suivi utilisent des interpolations
indépendantes de la fréquence d'affichage. Le recul est protégé par une requête
de collision, avec rapprochement immédiat et retour progressif. Le champ de
vision varie doucement avec la vitesse; regarder autour de soi ne déclenche plus
le zoom de visée du grappin.

La robe suit uniquement le squelette. Aucune simulation ni aucun proxy de tissu
n'est créé pour elle. Les cheveux et les extrémités pendantes de la ceinture
continuent de simuler sur le pool CPU existant. Leur repère suit le personnage;
la translation/rotation globale ne devient pas une brusque vitesse des particules.
Le vent relatif au déplacement est exprimé dans ce repère. La simulation n'est
pas progressivement coupée lorsque la vitesse augmente. Une téléportation réelle
réinitialise explicitement les mouvements secondaires.

## Exécution et réglages

`EnduranceLocomotion` avance par sous-pas de 1/120 s dans la tâche physique
existante. Les instantanés publiés sont interpolés pour le rendu. Le terrain
reçoit le trajet anticipé de la capsule, et l'avancement attend une couverture de
collision valide. Les demandes et résultats des simulations secondaires sont
copiés; les workers ne touchent pas OpenGL.

`EnduranceCharacterAnimation` évalue les clips sur CPU et produit une pose globale
source. `EnduranceLocomotionPose` ajoute seulement le sol et le regard. Les réglages
de vitesse, de fondu, de contact de sprint et de maintien de glissade se trouvent
dans `CharacterAnimationSettings`. `animationDiagnostics()` expose le clip actif,
sa frame, sa phase, ses poids de contact et l'utilisation éventuelle de contacts
mesurés. `frame` commence à 1; `sprintReferenceFrame` utilise les repères de sprint
configurés, donc commence à 0 dans la configuration livrée. `locomotionState()`
expose le freinage et le recul pour les tests/replays.

## Vérification

Depuis la racine du dépôt :

```sh
bash Tests/run-character-import.sh
bash Tests/run-character-animation-import.sh
bash Tests/run-character-animation.sh
bash Tests/run-character-asset.sh
bash Tests/run-character-locomotion.sh
bash Tests/run-character-locomotion-pose.sh
bash Tests/run-character-pose.sh
bash Tests/run-cloth-async.sh
bash Tests/run-character-cloth-presentation.sh
bash Tests/run-character-motion-query.sh build/character-debug/ThirdParty/Bullet3
EGL_PLATFORM=surfaceless python3 Tests/Character/check_shaders.py
EGL_PLATFORM=surfaceless python3 Tests/Character/check_cloth_presentation.py
python3 Tests/Character/run_engine_smoke.py --build-dir build/character-debug --output /tmp/endurance-hybrid --movement
python3 Tests/Character/run_engine_smoke.py --build-dir build/character-debug --output /tmp/endurance-hybrid-terrain --movement --terrain
```

Le parcours intégré utilise le vrai composant, le FBX, Bullet et les shaders du
moteur. Il vérifie notamment l'accélération, le freinage suivi du recul, la
sélection des clips, la glissade, les collisions de caméra, les pentes, les
supports mobiles, l'absence de simulation de robe et Stop/Start. Il produit un
rapport JSON, une trace de mouvement et des captures. Le rendu logiciel sert à
contrôler l'intégration; il ne mesure pas les performances de la carte du joueur.

Les résultats de `character-locomotion-validation.json` concernent l'ancien
contrôleur procédural et ne valident pas cette version hybride.
