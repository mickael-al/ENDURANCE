# Échec, retour au terrain et projection du personnage

Le personnage distingue un impact direct, qui déclenche un retour au dernier
point de terrain sûr, et une onde de choc, qui le projette sans provoquer de
réapparition. Ce système n'ajoute ni points de vie, ni dégâts progressifs, ni
rechargement de scène. Les événements existants conservent leur propre durée de
vie et leur règle de disparition.

## Impacts et eau

Le colosse publie un contact lorsque sa patte se pose réellement ; une météorite
le publie à son premier contact validé avec le terrain. Le traitement du joueur
est indépendant des particules, du son, du LOD et de la secousse de caméra.

La zone d'écrasement est une empreinte horizontale avec une limite de hauteur,
pas une colonne de mort infinie. Autour de cette empreinte, l'onde de choc
projette le personnage vers l'extérieur et vers le haut. Les météorites
ajoutent un faible biais dans leur direction d'arrivée. La force diminue avec
la distance ; les dernières franges imperceptibles ne déclenchent pas de
ragdoll. Si plusieurs impacts arrivent dans une même mise à jour, la plus forte
impulsion est retenue plutôt que leur somme. Une protection de 0,35 s évite
l'empilement immédiat des projections.

L'eau déclenche un échec lorsque le niveau de la mer dépasse environ 45 % de
la hauteur du personnage depuis ses pieds. Effleurer l'eau avec un pied ne
suffit donc pas. Le niveau employé est celui du terrain actif ; ce test ne
simule pas une collision avec chaque vague.

Les dimensions et les vitesses de projection sont regroupées dans
`EnduranceCharacterHazards.cpp`, fonctions `meteorHazard` et `colossusHazard`.
Le service conserve une empreinte dangereuse pendant 20 s après une météorite
et 8 s après une patte, pour éviter de choisir un point de retour tout juste
écrasé. Ces empreintes servent à la sécurité des points de retour : elles ne
rejouent pas le choc à chaque image.

## Point de retour et fondu

Un point est admissible si le personnage repose sur du terrain procédural
chargé, sec et praticable, hors d'une empreinte dangereuse. Une plateforme
mobile, une projection, une attente de collision ou une position non finie
n'enregistre pas de point. Les informations proviennent de l'état déjà publié
par la physique ; la sauvegarde n'ajoute pas de raycast.

La première position répondant à ces conditions est disponible immédiatement.
Ensuite, un candidat attend 0,75 s de contact valide continu avant de devenir
le point courant. Le candidat conservé est celui du début de cet intervalle,
pas la position de l'image de l'impact. Une immobilité sans changement de
direction n'encombre pas l'historique, et un état physique figé ne fait pas
progresser la validation.

L'historique fixe contient **32 positions précédentes**, plus la position
initiale validée. À la cadence par défaut, cela couvre environ 24 s de parcours
continu avec déplacement. Une nouvelle zone dangereuse peut faire reculer vers
un point plus ancien. La position initiale reste le dernier recours ; aucune
hauteur de terrain n'est inventée si tous les points connus sont concernés.
Cet historique est uniquement en mémoire : ce n'est pas une sauvegarde entre
deux lancements du jeu, ni un point automatique toutes les minutes.

Lors d'un échec, les commandes de déplacement sont bloquées et l'image devient
noire en 0,35 s. La téléportation se produit une seule fois, à noir complet.
Elle remet à zéro la vitesse, les prises, le ragdoll, les transitions de pose,
les sondes de pieds et les effets transitoires du personnage. La caméra repart
de la nouvelle position ; les traces ne relient pas les deux lieux.

Le fondu inverse attend une nouvelle observation de support sec chargé près
du point choisi. Un ancien résultat du worker ne peut pas valider le retour.
Le chargement du terrain utilise l'intérêt de collision existant. Il n'y a pas
de délai arbitraire qui rende le contrôle au-dessus d'un terrain absent, ni de
grand rayon vertical qui déplace le joueur au sommet d'une autre surface.
Le fondu inverse dure 0,50 s. Le joueur reçoit ensuite 1,25 s de protection
contre les impacts et les nouveaux échecs ; aucun nouveau point n'est promu
pendant cette protection.

## Pose articulée pendant la projection

La capsule de déplacement reste responsable de la trajectoire, de la gravité
et des collisions avec le monde. Pendant la projection seulement,
`EnduranceCharacterRagdoll` simule l'inertie angulaire du corps et des
articulations reconnues du squelette. Les coudes et les genoux ont des axes et
des limites de flexion ; les autres articulations ont des limites angulaires.
Les cheveux et la ceinture continuent leur traitement habituel après la pose.

La prédiction d'atterrissage existante déclenche le retour progressif vers la
pose aérienne/réception avant le sol. Le seuil par défaut est 0,65 s ; le fondu
de récupération est adapté au temps restant. Un contact plus précoce force
une récupération courte de 0,08 s. La projection ne rejoue pas le décollage
volontaire d'un saut.

C'est un ragdoll articulé aérien, pas un assemblage de rigid bodies permanents
avec un collider par membre. Les mains et les pieds ne heurtent pas
individuellement les rochers ; ils peuvent donc traverser localement un obstacle
que la capsule évite. La pose ne crée pas non plus de corps au sol ni de
simulation de tas de cadavres. Cette limite est volontaire pour conserver les
collisions et le budget du contrôleur actuel.

## Réglages et débogage

Dans l'inspecteur du composant **EnduranceCharacterComponent**, rubrique
**Failure and shockwaves** :

| Réglage | Défaut | Rôle |
| --- | ---: | --- |
| Failure and knockback enabled | activé | Active les échecs et les projections en mode déplacement |
| Safe point validation (s) | 0,75 s | Délai de validation continue du prochain candidat |
| Fade to black (s) | 0,35 s | Durée du fondu avant téléportation |
| Fade from black (s) | 0,50 s | Durée du fondu après confirmation du terrain |
| Ragdoll recovery lead (s) | 0,65 s | Anticipation de la récupération à l'approche du sol |
| Test return to safe point | bouton | Déclenche un échec de test si un point sûr est disponible |
| Test shockwave launch | bouton | Ajoute une impulsion avant/haut de 20 m/s sur chaque axe concerné |

Le diagnostic affiche la disponibilité du point, la phase et le nombre
d'articulations actives. Les phases sont `0 = Playing`, `1 = FadeOut`,
`2 = WaitingForTerrain`, `3 = FadeIn`. « waiting for dry terrain » signifie
qu'aucun point sec n'a encore été validé ; le système ne considère pas l'origine
du monde comme un point sûr implicite.

Limite de placement initial : si une scène démarre directement sous l'eau ou
sans aucun terrain sec validé, il n'existe pas encore de destination de retour.
Un échec demandé dans cet état est refusé avec un diagnostic ; il ne bloque pas
le joueur derrière un écran noir. Il faut atteindre ou configurer une première
position sèche valide. Cette version ne cherche pas automatiquement une île
ni un nouveau lieu d'apparition dans le monde entier.

## Coût et validation

Sans événement, le travail supplémentaire se limite aux gardes, à la lecture
du résultat physique existant et aux compteurs du point de retour. La boîte
d'impacts et les empreintes ont une capacité fixe de 128 entrées. Aucun
événement n'est lancé ni mis à jour pour chercher un choc. Les vérifications
des empreintes sont purement numériques et ne visitent aucun triangle.

Le solveur de pose ne tourne que pendant une projection. Ses buffers sont
préparés au chargement du squelette ; il utilise un pas de 1/120 s et au plus
12 sous-pas par mise à jour. Le fondu final ne fait aucun draw lorsque son
opacité est nulle. Lorsqu'il est actif, il applique un voile noir au résultat
final, sans ajouter de texture de post-traitement.

Tests ciblés, depuis la racine du dépôt :

```bash
bash Tests/Character/run_recovery.sh
bash Tests/Character/run_hazard_impacts.sh
bash Tests/Character/run_failure_flow.sh
bash Tests/run-character-locomotion.sh
bash Tests/run-character-animation.sh
bash Tests/run-character-ragdoll.sh
RAGDOLL_MATH_FLAG=-ffast-math bash Tests/run-character-ragdoll.sh
python3 Tests/BiomeEffects/check_post_owner.py
bash Tests/Colossus/check_world_events.sh
bash Tests/Meteorite/check_event.sh
```

Les tests de récupération couvrent les coordonnées éloignées, l'historique
borné, le refus d'un faux point initial, la pause, les données invalides,
l'immersion, la téléportation unique, l'attente de collision et la protection.
Les autres tests vérifient les zones d'impact, les publications des événements,
la projection physique, les raccords de pose, les articulations et le fondu
final avec restauration de l'état OpenGL.

La validation visuelle dans Terrain reste nécessaire pour régler l'amplitude
des projections et vérifier le rendu de la pose sur les falaises, aux abords
de l'eau, sous une patte et près d'une météorite de grande taille.
