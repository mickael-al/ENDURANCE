# Traînée de vitesse du personnage

Seize filaments verts fins et discrets partent de l'intérieur de la tête animée. Ils
suivent le trajet parcouru, y compris les virages et les vols rapides. Les
longueurs et les ondulations diffèrent entre les fils ; le cœur vert pâle et
le halo émeraude alimentent le bloom HDR déjà présent dans le moteur.

Les courbures évoluent aussi avec le temps, même à vitesse constante : une onde
parcourt chaque filament et une onde secondaire circule en sens inverse. Les
vitesses diffèrent légèrement entre les fils, avec des cycles d'environ 1,2 à
2,3 secondes. Ces ondes ne déplacent pas les racines et l'amplitude reste
discrète ; la longueur, la transparence et le nombre de points sont inchangés.

L'émission amortit les petites secousses de l'animation avec un lerp exponentiel
(`1 - exp(-20 * dt)`) dans le repère du corps. La translation et la rotation
du personnage s'appliquent immédiatement, sans retard lié aux 40 m/s. Le
décalage du point lissé est limité à 2 cm du centre réel de la tête : il ne peut
pas rester derrière le personnage lors d'un virage ou d'un changement de pose.
Le fondu initial et le test de profondeur de la tête sont conservés. Une
téléportation, une désactivation, une reprise d'émission ou une image de plus
de 0,25 s réinitialise ce lissage.

## Déclenchement et réglages

Les filaments apparaissent uniquement la nuit. Le rendu lit la direction
normalisée **vers le soleil** du dernier état CPU préparé par l'atmosphère,
puis calcule `-dot(directionSoleil, verticale)`. Leur intensité passe doucement
de zéro à pleine puissance lorsque le soleil descend de l'horizon à −6°.
À l'horizon ou au-dessus, l'historique est effacé et le callback retiré avant
tout upload ou draw. Sans atmosphère active ou sans soleil identifié, l'effet
reste éteint ; la lune ne remplace jamais le soleil dans ce calcul.

L'émission utilise `smoothstep(0.95 * maximumRunSpeed, maximumRunSpeed, speed)`.
Avec 40 m/s, elle est nulle à 38, à mi-intensité à 39 et maximale à 40 m/s.
Les vitesses supérieures restent à pleine intensité. La vitesse est relative
au support : être immobile sur une plateforme mobile ne produit pas l'effet.
Le vol rapide conserve l'effet ; l'attente des collisions et la suspension
par les mains suspendent l'émission.
Le fondu nocturne multiplie l'intensité de rendu sans modifier le réglage
sauvegardé ni les conditions de vitesse.

Ralentir ne supprime pas les points déjà créés : ils restent dans le monde et
disparaissent progressivement selon leur âge et leur distance le long du
trajet. Une reprise d'émission commence une nouvelle portion, sans raccorder
le vide entre deux accélérations. Les téléportations, Stop et la désactivation
explicite de l'effet effacent immédiatement l'historique.

Les paramètres se trouvent dans **Character Manager → EnduranceCharacterComponent
→ Speed trail** et sont sérialisés avec le composant. Les scènes existantes
utilisent les valeurs par défaut sans modification du fichier de scène.

| Champ | Défaut | Plage |
| --- | ---: | ---: |
| `speedTrail` | activé | booléen |
| `speedTrailLifetime` | 0,60 s | 0,1–2 s |
| `speedTrailLength` | 8 m | 1–60 m |
| `speedTrailWidth` | 0,014 m | 0,003–0,12 m |
| `speedTrailIntensity` | 0,5 | 0–8 |

La longueur visible dépend à la fois de la durée de vie et de la distance
parcourue ; les quatorze fils secondaires sont plus courts. La largeur règle le
profil du filament, son halo étant plus large que son cœur. La palette est
dans `ENDURANCE/Ressources/Shader/Character/speed_trail.fs.glsl`.

## Coût et séparation du code

- `EnduranceSpeedTrailHistory` conserve au plus 128 points dans un tableau
  circulaire. L'échantillonnage se fait en distance, avec un dernier point
  attaché au personnage entre les échantillons. Le rendu conserve environ 80
  intervalles sur la longueur demandée : 10 cm pour 8 m, contre 30 cm pour
  l'ancienne longueur de 24 m. Les subdivisions des courbes sont conservées et
  leurs ondulations sont comprimées sur la nouvelle distance. Aucune allocation dans la mise à jour
  de cet historique ; le travail d'insertion reste borné même à grande vitesse.
- `EnduranceSpeedTrail` prépare une fois un buffer GPU de 8 192 octets et un
  pipeline mis en cache. Il utilise le callback de transparence existant.
  Dès qu'il ne reste aucun segment visible, ce callback est retiré : aucun
  upload, draw ou changement d'état OpenGL pour une traînée éteinte.
- L'effet actif envoie au plus 8 Ko par mise à jour et effectue un seul draw
  instancié pour seize fils, au maximum 24 384 sommets. Les ressources restent
  allouées entre deux sprints pour éviter de les recréer lors du déclenchement.
- Le shader construit des courbes avec tangentes bornées, une largeur face à
  la caméra, un fondu en bout et des ondulations continues. La ligne centrale
  reste indépendante de l'orbite de caméra. Des coordonnées locales autour
  d'une origine grossière évitent les pertes de précision à grande altitude.
  L'animation temporelle réutilise les deux sinus et le cosinus des ondulations,
  sans simulation CPU supplémentaire. Ses fréquences sont des multiples de
  1/64 pour que le rebouclage de l'horloge à `64 * 2π` soit continu.
- Le rendu additionne la lumière, respecte le test de profondeur et le protocole
  de désactivation d'écriture de profondeur du moteur. Il utilise la profondeur
  opaque séparée pour adoucir les intersections et la transmission atmosphérique
  existante. Il n'ajoute ni lumière dynamique, ni passe de bloom, ni simulation.
- Le composant échantillonne le centre intérieur du crâne après animation/IK,
  avec un décalage local calculé une fois depuis la pose de référence. Les
  racines sont réparties dans le volume du crâne, sans convergence ni ouverture
  en entonnoir ; le test de profondeur de la tête cache le début de l'émission.
  Le repère des fils
  suit l'orientation du corps, afin qu'un mouvement de regard ne vrille pas
  toute la traînée. Le lissage de la source conserve un seul vecteur local et
  une interpolation par image ; les points déjà émis restent fixes.
  Historique et OpenGL appartiennent au thread de rendu ;
  cette petite mise à jour n'ajoute pas de tâche ni de synchronisation CPU.

Le rendu est additif : diminuer `Trail glow` atténue directement sa contribution
lumineuse, laissant mieux voir le décor à travers les fils. Le défaut passe de
1,0 à 0,5 ; les seize filaments gardent leur largeur fine de 0,014 m. Les valeurs explicitement
sauvegardées dans une scène restent prioritaires sur ces nouveaux défauts.

Une image de plus de 0,25 s interrompt l'historique plutôt que de créer un long
raccord artificiel. Une discontinuité spatiale incompatible avec la vitesse
annoncée est également traitée comme une téléportation. Le shader fonctionne
en émission même de nuit ; il n'éclaire pas réellement le terrain.

## Vérification

```sh
bash Tests/run-character-speed-trail-history.sh
python3 Tests/Character/check_speed_trail.py --preview /tmp/speed-trail.png
python3 Tests/Character/check_speed_trail.py --fast-math
python3 Tests/Character/run_engine_smoke.py --build-dir build/character-debug \
  --movement --start-phase trail --output /tmp/character-trail \
  --xvfb /chemin/vers/Xvfb --timeout 220
```

Les tests CPU couvrent les seuils, les arrêts/reprises, les virages, les données
invalides, les hitches, les téléportations, les fréquences 15/30/60/120 Hz et
50 000 mises à jour sans allocation. Ils tournent en normal et fast-math.
Ils vérifient aussi l'atténuation des secousses de la source, la borne de 2 cm,
le lissage à 15/30/60/120 Hz, les pauses et la réinitialisation sans allocation.
Le test OpenGL exécute la classe et les shaders de production : budget fixe,
état GL restauré, extinction complète, rampe de vitesse, cœur HDR, profondeur
et fondu d'intersection, trajectoire indépendante de la caméra, vues dans
l'axe et précision à grande distance. Avec l'historique figé, il vérifie aussi
la déformation réelle des fils en 0,25 s, les racines immobiles, l'indépendance
vis-à-vis de la caméra et la continuité du rebouclage temporel.
Il couvre aussi jour → crépuscule → nuit → jour, l'absence de soleil, le fondu
nocturne et l'absence de callback/upload/draw en journée, même à 40 m/s.
Le scénario moteur vérifie l'intégration
au vrai personnage/Bullet, le sprint à 40 m/s, les virages, le freinage, les
réglages sérialisés, les téléportations et Stop/Start.
Il active l'atmosphère et place le soleil sous l'horizon pour tester l'effet.

Les captures du scénario moteur sont prises dans la cible HDR avant bloom,
avec un éclairage de test et sans terrain procédural. Les vérifications de
rendu utilisent Mesa llvmpipe ; elles ne mesurent pas les performances de la
carte graphique du joueur.
