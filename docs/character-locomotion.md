# ENDURANCE — déplacement et animation hybride

`Terrain.scene` active le personnage, le contrôleur et les collisions du terrain.
`CharacterPreview.scene` permet de voir le personnage et ses mouvements secondaires
sans déplacement. Le corps est normalisé à 1,70 m à partir du FBX livré.

## Commandes

| Action | Commande |
| --- | --- |
| Avancer / direction | ZQSD ou WASD, relativement à la caméra |
| Freiner | Direction opposée à la vitesse acquise |
| Reculer à faible vitesse | Depuis le repos, nouvelle pression dans la direction arrière du personnage |
| Regarder autour du personnage | Maintenir le bouton droit et déplacer la souris |
| Distance de caméra | Molette |
| Sauter / quitter une prise vers le haut | Espace |
| Chercher / conserver une prise de rebord | Maintenir E |
| Lâcher une prise | Ctrl gauche |

Le grappin, son impulsion, ses entrées et son réticule ont été retirés. Le bouton
droit commande uniquement la caméra. Les clips de suspension restent disponibles
pour les prochaines étapes du gameplay.

## Bibliothèque d'animations

Les 17 actions proviennent de `ENDURANCE/Ressources/Model/Character/Endurance.fbx`.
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
| `Leap_of_Faith` | Décollage, acrobatie si la durée de vol le permet, chute à plat et regroupement |
| `Dive_Down_and_Land_0` | Chute accroupie puis transition vers le piqué |
| `Dive_Down_and_Land_1` | Boucle de chute tête en bas avec raccord de pose |
| `Arise`, `T-Pose`, `Run_and_Leap_inplace` | Non utilisées par la locomotion actuelle |

Dans le réexport livré, `Walk_Backward_inplace` reste une pose figée : ses 2 073
courbes brutes ont des valeurs constantes, comme les 53 échantillons importés.
Cette pose étant inclinée comme une pose aérienne, le contrôleur utilise
temporairement un idle debout pendant le recul, tout en conservant le déplacement
arrière. Un export dont les courbes sont réellement animées réactive automatiquement
la marche arrière. Le test d'import et l'inspecteur signalent cette limite de
l'asset; les jambes attendent sa correction pour marcher en recul.

Le contrôleur choisit des segments des actions aériennes selon la vitesse
verticale, le déroulement du vol et la proximité prévue du sol.
La physique garde l'autorité sur le décollage et le contact; elle n'attend jamais
la fin d'une acrobatie. Un saut court peut donc revenir vers une réception avant
de terminer le retournement. Une perte de contact sans saut amorce un fondu de
0,5 seconde de la locomotion vers la chute. Le cycle de course continue pendant
le fondu; un bref passage au-dessus d'un creux peut donc retrouver le sol et
reprendre la foulée sans jouer une réception accroupie. Une chute depuis un rebord
ne joue pas le début de course du saut.

Les repères aériens sont exprimés à partir de la frame 0 :

| Action | Frames | Fragment |
| --- | --- | --- |
| `Leap_of_Faith` | 3–25 | Décollage à pieds joints |
| `Leap_of_Faith` | 25–79 | Retournement arrière |
| `Leap_of_Faith` | 79–128 | Chute à plat |
| `Leap_of_Faith` | 128–160 | Regroupement |
| `Leap_of_Faith` | 160–187 | Chute accroupie |
| `Dive_Down_and_Land_0` | 0–32 | Chute accroupie |
| `Dive_Down_and_Land_0` | 32–97 | Transition vers le piqué |

Les nouvelles actions sont importées à 60 Hz; la référence des repères aériens
reste réglable indépendamment de cette fréquence d'échantillonnage. L'export de
`Dive_Down_and_Land_0` contient 97 échantillons, indices 0–96 : son repère de fin
97 est borné au dernier échantillon disponible.

La boucle `Dive_Down_and_Land_1` raccorde sa fin à son début. À l'approche du sol,
le personnage revient vers une pose orientée pour la réception. Si le personnage
se déplace encore au contact, la marche ou la course reprend dès cette mise à jour,
avec un fondu de pose de 0,06 seconde (`landingMoveBlendSeconds`). La réception
accroupie et son redressement de 0,32 seconde sont conservés à l'arrêt. L'export
ne fournit pas de clip de réception dédié : cette étape réemploie les poses
existantes. Les animations ne déplacent pas une seconde fois la capsule.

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
la perte de vitesse. Il dépend de la direction demandée dans le monde, après
conversion depuis la caméra, et non du nom de la touche. Avec la caméra retournée,
S peut donc prolonger la course s'il indique la direction de l'élan.

Maintenir la commande de frein après l'arrêt laisse le personnage au repos. Pour
reculer à environ 2,3 m/s, il faut revenir près de l'immobilité puis effectuer une
nouvelle pression vers l'arrière du personnage. Cela sépare le freinage du recul,
quelle que soit la touche utilisée. Relâcher les commandes ralentit aussi le
personnage, sans le laisser dériver longuement.

Les seuils de base sont 4,5 m/s pour la course, 13 m/s pour le sprint et 14 m/s
pour le freinage glissé. Les changements entre clips sont fondus en poses locales
avec interpolation des rotations. Un changement de direction ou de caméra ne
réinitialise pas le cycle de marche/course. Au-delà de 25 m/s, le sprint peut
accélérer progressivement ses phases de contact, avec un coefficient maximal de
2,8. Les portions sans appui gardent une vitesse de lecture de 1,0. Sur ce dernier
stade, le haut du torse se penche progressivement vers l'avant, jusqu'à 5° à
40 m/s; le bassin et les jambes gardent la pose animée. Les fondus entre variantes
de repos durent 2,5 fois plus longtemps; le départ vers la marche conserve son fondu court.

Le saut standard vise une hauteur de 20 m au-dessus du point de départ. Sa vitesse
verticale initiale est calculée depuis cette hauteur et la gravité (18 m/s² par
défaut), soit environ 27 m/s et 3 secondes de vol pour un retour à la même
hauteur. Les collisions peuvent interrompre ce trajet. Ce réglage physique
(`jumpHeight`) reste indépendant du rythme de lecture de l'animation.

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

Quand une pose de réception ou de repos déplace trop une empreinte, l'IK libère
son ancienne ancre et laisse sa correction décroître avant de reprendre un appui.
Elle ne remplace plus une ancre par une autre dans la même frame en prétendant
que le pied est resté planté; cela évite le saut d'empreinte au redressement.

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
Le vent relatif au déplacement est exprimé dans ce repère. L'influence du
déplacement sur le vent des cheveux est atténuée séparément à 25 % par défaut
(`hairMovementWindInfluence`), afin de préserver davantage la forme de la chevelure
à grande vitesse. Ce réglage ne diminue pas le vent ambiant ni le vent relatif
de la ceinture. La simulation n'est
pas progressivement coupée lorsque la vitesse augmente. Une téléportation réelle
réinitialise explicitement les mouvements secondaires.

## Exécution et réglages

`EnduranceLocomotion` avance par sous-pas de 1/120 s dans la tâche physique
existante. Les instantanés publiés sont interpolés pour le rendu. Le terrain
reçoit le trajet anticipé de la capsule, et l'avancement attend une couverture de
collision valide. Les demandes et résultats des simulations secondaires sont
copiés; les workers ne touchent pas OpenGL.

En vol, une prédiction balistique bornée recherche une surface praticable devant
la capsule. Ses résultats sont publiés avec l'état physique, invalidés lors d'une
téléportation ou d'une attente de terrain et consommés par l'animation pour préparer
la réception. Aucune requête Bullet n'est faite depuis le thread de rendu.

`EnduranceCharacterAnimation` évalue les clips sur CPU et produit une pose globale
source. `EnduranceLocomotionPose` ajoute seulement le sol et le regard. Les réglages
de vitesse, de fondu, de contact de sprint et de maintien de glissade se trouvent
dans `CharacterAnimationSettings`. `animationDiagnostics()` expose le clip actif,
sa frame, sa phase, ses poids de contact et l'utilisation éventuelle de contacts
mesurés. `frame` commence à 1; `sprintReferenceFrame` utilise les repères de sprint
configurés, donc commence à 0 dans la configuration livrée. `authoringFrame`
expose les repères aériens commençant à 0. `locomotionState()` expose le freinage,
le recul, le temps de vol et la prédiction d'atterrissage pour les tests/replays.
`offGroundBlendSeconds` règle le fondu lors d'une perte de contact sans saut.
Les diagnostics `offGroundTransition`, `offGroundBlendWeight` et `locomotionPhase`
permettent de vérifier le fondu et la continuité du cycle pendant un bref creux.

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
moteur. Il vérifie notamment l'accélération, le maintien du frein à l'arrêt,
la nouvelle pression pour reculer, les directions avec caméra retournée,
un saut mesuré à 20 ± 0,3 m et environ 3 secondes de vol, les clips de chute longue
avec anticipation du sol, la glissade, la reprise immédiate de la marche ou course
après un impact en mouvement, l'inclinaison du torse à 40 m/s,
les collisions de caméra, les pentes, les supports mobiles, l'absence de
simulation de robe et Stop/Start. Il produit un
rapport JSON, une trace de mouvement et des captures. Le rendu logiciel sert à
contrôler l'intégration; il ne mesure pas les performances de la carte du joueur.

Les résultats de `character-locomotion-validation.json` concernent l'ancien
contrôleur procédural et ne valident pas cette version hybride.
