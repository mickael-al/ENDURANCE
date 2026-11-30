# ENDURANCE — import, rendu et simulations du personnage

La scène `ENDURANCE/Scene/Terrain.scene` contient un empty **Character Manager**
avec `EnduranceCharacterComponent`. En mode Play, il crée le personnage, son
squelette partagé, les matériaux et la caméra. Stop libère les objets et rejoint
les tâches en cours. La scène Terrain active désormais les déplacements et les
collisions : voir [locomotion hybride](character-locomotion.md) pour les
commandes, les clips et la caméra en mouvement.

## Utilisation

- Bouton droit maintenu : tourner le pivot de caméra.
- Molette : avancer/reculer la caméra dans l'espace local du pivot.
- `Camera target height` place le pivot à hauteur de poitrine : 1,30 m par
  défaut pour le personnage de 1,70 m, afin de mieux cadrer les zooms rapprochés.
- Inspecteur du Character Manager : position, caméra, force du vent, activation
  des cheveux et de la ceinture, réinitialisation des simulations.
- `Footstep particles` active la poussière des appuis, règle sa densité globale
  et permet de prévisualiser une recette de biome. Laisser `Automatic terrain
  biome` pour le jeu. Ces paramètres s'appliquent pendant Play et se sauvegardent
  avec le composant.
- `Speed trail` règle les filaments verts qui apparaissent entre 95 et 100 % de
  la vitesse maximale (38–40 m/s par défaut) : durée, longueur, largeur et
  intensité lumineuse. Voir [Traînée de vitesse](character-speed-trail.md).
- `Extra foot support radius (m)` ajoute une marge d'appui sous les pieds
  (0,08 m par défaut). `Ground snap distance (m)` règle le suivi des petits
  creux (0,28 m). Ces réglages s'appliquent pendant Play et se sauvegardent dans
  la scène ; ils ne changent pas la capsule de collision du corps.
- `Air turn limit (degrees/s)` et `Air steering acceleration (m/s2)` règlent
  les corrections de trajectoire en vol (45°/s et 18 m/s² par défaut), sans
  modifier le saut vertical. Ces valeurs sont sauvegardées dans la scène.
- `Low-speed facing response` règle la rotation au départ et à faible vitesse ;
  le corps suit plus étroitement sa vitesse réelle pendant la course rapide.
- La taille du personnage et le nombre de particules de la ceinture sont des paramètres de construction :
  arrêter puis relancer Play après leur modification.

Lorsque `movementEnabled` est désactivé, la présentation reste fixe à
**Character position**, pieds à cette hauteur, sans recherche de sol.
Le mode déplacement recherche au contraire un sol et attend ses collisions.
Un changement explicite de position dans l'inspecteur réinitialise la physique
secondaire.

La poussière est projetée en cône puis entraînée par le vent. Le freinage glissé
émet une traînée continue plus dense depuis les pieds qui touchent le terrain.
Les recettes de biome et le budget sont décrits dans
[Poussière des appuis](character-footsteps.md).

`ENDURANCE/Scene/CharacterPreview.scene` fournit aussi une présentation isolée,
avec une vue de trois quarts face, le ciel et son éclairage IBL, sans terrain ni
nuages, pour régler le personnage.

## Import et rendu

Le personnage utilise par défaut un [rendu relatif à la caméra](character-world-precision.md)
pour préserver ses détails loin de l'origine, sans migrer le terrain. Le réglage
de construction `preciseRendering = false` permet de comparer avec le chemin
historique après un Stop/Start.

Le FBX livré contient 15 meshes pondérés, 128 os et 17 animations de locomotion
et de chute. Son corps
mesure environ 1,60 m hors cheveux dans le nouvel export ; la transformation du
FBX et les bounds de peau servent à le normaliser à 1,70 m, pieds à Y=0. Aucun facteur d'échelle
arbitraire n'est appliqué aux vertices ou aux poses de liaison.

Les noms de matériaux et les chemins de textures accompagnent désormais chaque
sous-mesh importé. La politique du jeu identifie les parties par noms de
matériaux et de meshes, jamais par leur position dans le fichier. Le mesh `Body`
est la chevelure arrière ; `Body.001` est le corps. Les textures des quatre
vêtements sont résolues vers `dress`, `belt`, `pants` et `ring` ; les autres
utilisent le nom de fichier des références FBX, sans dépendre du chemin Windows
de l'auteur.

Le jade dense est opaque : Fresnel/GGX avec réponse diélectrique ou métallique,
reflets IBL, ombres et diffusion interne approchée dans le pipeline forward
existant. Pas de réfraction
plein écran ni de rendu supplémentaire de transmission. Les textures du visage
et leurs découpes alpha restent utilisées. Les détails des yeux ne projettent
pas d'ombres sur les couches du visage. Les tissus utilisent le pipeline différé
avec normal maps et rugosité élevée. Le shader jade ne contribue actuellement
pas au G-buffer utilisé par le SSAO.

### Réglages des matériaux

Les valeurs par partie sont définies dans la boucle de création des matériaux
(`EnduranceCharacter.cpp`, appels `setMetallic`, `setRoughness`, `setNormal`,
`setEmission` et `setColor`). Elles sont multipliées par les textures associées.
Les vêtements lisent aussi metallic et roughness ; leur aspect mat vient des
valeurs choisies en C++, pas d'une limite cachée du shader.

Dans `Asset/Shader/Character/jade.fs.glsl` :

- `GE_CHARACTER_FACETS` (0–1) rapproche la normale d'éclairage de celle des
  triangles ; il s'applique aux cheveux et à la peau, visage compris.
- `GE_CHARACTER_SCATTER` (0–1) répartit plus largement l'éclairage diffus pour
  évoquer une pierre dense. Il ne crée pas de transparence ni de réfraction.
- `metallic = 0` conserve cette diffusion diélectrique ; `metallic = 1` produit
  une surface métallique sans diffusion, donc modifier SCATTER n'a alors pas
  d'effet. Les valeurs intermédiaires mélangent ces deux réponses.
- La rugosité reste utilisable de 0,045 à 1 (borne basse numérique du GGX) :
  la valeur 0,08 des iris n'est plus ramenée à 0,16.

Les facettes sont calculées par dérivées de la position relative à la caméra,
puis leur normale est remise dans le repère monde. Le vecteur de vue suit aussi
ce chemin. Différencier directement les positions mondiales interpolées en
float produisait un grain très fin dans les reflets en gros plan à grande
altitude, même sans ombres. La position relative à la caméra est construite avant
d'ajouter
la grande translation du monde ; aucun filtre plein écran ni passe supplémentaire
n'est ajouté. Le shader conserve les positions monde pour les lumières et
l'atmosphère, ainsi que les biais d'ombre existants.

Les yeux et petites couches de détails du visage désactivent volontairement les
facettes et la diffusion pour préserver leur lisibilité. L'émission jade s'ajoute
à l'éclairage ; le tissu conserve le mode émissif du pipeline différé du moteur.

**Rechargement :** après une modification GLSL, faire **Stop puis Play** pour
recréer les pipelines ; il n'y a pas de rechargement automatique pendant Play.
Après une modification C++, reconstruire puis relancer l'exécutable. Le cache
shader prend en compte les sources, leurs includes et les defines de variante.

La caméra réserve sa première cascade d'ombres aux 16 premiers mètres afin de
conserver des ombres détaillées sur le personnage, tout en gardant une portée
de vue de 100 km. Les autres caméras conservent leur répartition habituelle.

## Simulation CPU

Un `ThreadPool` existant, limité à deux workers, exécute des tâches courtes de
cheveux et corde. Il n'y a qu'une tâche active par simulation, avec entrées
copiées et résultats complets ; aucune opération OpenGL sur les workers. Le
thread de rendu publie les dernières géométries et poses terminées sans attendre
chaque frame. Le chargement initial construit les proxies une seule fois.

- Cheveux : chaînes `J_Sec_Hair*`, racines attachées à la tête, ressorts amortis,
  longueurs conservées, limites angulaires et capsules de tête/cou/haut du torse.
- Robe : squelette seul, sans simulation de tissu.
- Corde : tours de taille et nœud attachés, extrémités pendantes libérées.
- Pantalon et bandeau : squelette seul.

La position de la ceinture est déduite de ses parties larges, pour ne pas
confondre les glands très détaillés avec les tours de taille. Les masques sont
continus. Le solveur de tissu et sa reconstruction existants sont réutilisés,
avec 240 particules demandées pour la corde. Les collisions
du corps utilisent des capsules simples ; il n'y a pas encore de collision
mutuelle précise entre robe et corde, ni de collision avec l'environnement.
La robe et le pantalon suivent leurs poids de skinning; leur ajustement mutuel
dépend désormais des animations et des pondérations du modèle.

Le vent utilise la vitesse d'air des effets de biome existants, avec un vent de
repli réglable si ces effets sont absents. Les nuages conservent leur vitesse
atmosphérique indépendante. La traînée dépend de la vitesse relative de l'air,
de la surface exposée et d'une accélération bornée.

## Composition hybride

`EnduranceCharacterAnimation` évalue les clips du FBX et réalise les fondus entre
repos, marche, course, sprint, freinage, saut et chute. Le déplacement global est
contrôlé par la capsule, pas par la racine du clip. Les actions `Arise`, `T-Pose` et `Walk_Backward_inplace`
restent inactives. Les fragments de `Leap_of_Faith` et `Dive_Down_and_Land_0/1`
s'adaptent à la durée réelle du vol et à l'approche du sol, sans obliger un saut
court à terminer une acrobatie complète.

Le saut standard atteint environ 20 m, avec une impulsion calculée depuis la
hauteur et la gravité. Sans saut demandé, une perte de contact fond la course
encore animée vers la chute pendant 0,5 seconde; un bref retour au sol reprend
la locomotion sans réception accroupie. Au dernier stade de sprint, seuls les
contacts accélèrent leur lecture; les portions sans appui restent à ×1,0. Le haut
du torse se penche progressivement vers l'avant jusqu'à 8° à 40 m/s.

Avant de toucher le sol, la pose `LandingPrepare` ajoute jusqu'à 8° vers l'arrière
en fonction de la vitesse horizontale (0° à l'arrêt, 4° à 20 m/s, 8° à 40 m/s).
Cette correction du torse entre et sort progressivement, sans déplacer les pieds
ni incliner la capsule. Elle remplace l'inclinaison de sprint au lieu de s'y ajouter.
Son amplitude se règle avec « Landing backward torso lean (degrees) » dans
« Jump and fall timing ». Le champ sérialisé garde le nom `landingForwardLeanDegrees`
pour conserver les réglages des scènes existantes.

À l'impact au sol en mouvement, la locomotion reprend immédiatement avec un
fondu de pose de 0,06 seconde. La réception accroupie reste utilisée à l'arrêt.

`EnduranceLocomotionPose` ajoute des corrections de sol limitées aux pieds et un
regard amorti. Il ne fabrique plus les foulées, les mouvements de bras ou les
poses de chute. Les cheveux sont ajoutés après ces corrections, puis la ceinture.
Les timings, les clips disponibles et les réserves sur l'export figurent dans le
document de locomotion.

Les cheveux et la ceinture disposent d'une simulation suivant le repère du
personnage. Le vent tient compte du déplacement sans convertir la translation
mondiale en un violent déplacement des particules. Sa composante liée au
déplacement est atténuée pour les cheveux par un réglage distinct du vent ambiant.
Les paramètres mécaniques ne
s'affaiblissent pas avec la vitesse. `setRootPosition(position, teleport)` garde
une réinitialisation explicite pour les véritables téléportations.

La publication via `applyProceduralGlobalPose()` conserve les états d'animation
et les cibles IK du moteur. `setBasePose()` impose une pose complète jusqu'à
`clearBasePoseOverride()`. Sans cette priorité explicite, un clip lancé par l'API
d'animation du moteur prend le relais; sinon le contrôleur de locomotion choisit
les clips. Les corrections IK et les mouvements secondaires restent composés
ensuite. Les simulations partagent le pool CPU existant.

## Vérification

Les mesures CPU avant/après, les comparaisons de poses et les commandes de
benchmark sont dans [character-performance.md](character-performance.md).
La passe conserve les fréquences et contraintes de simulation, les clips et
les réglages de qualité.

```sh
bash Tests/run-character-import.sh
bash Tests/run-character-animation-import.sh
bash Tests/run-character-animation.sh
bash Tests/run-character-asset.sh
bash Tests/run-character-pose.sh
bash Tests/run-cloth-simulation.sh
bash Tests/run-cloth-async.sh
bash Tests/run-memory-pool.sh
bash Tests/run-shadow-cascade-splits.sh
EGL_PLATFORM=surfaceless python3 Tests/Character/check_shaders.py
EGL_PLATFORM=surfaceless python3 Tests/Character/check_world_precision.py
```

`Tests/Character/run_engine_smoke.py` lie une scène de test aux objets compilés
du moteur, en remplaçant seulement son point d'entrée. Il vérifie les shaders et
les matériaux réels, les résultats des simulations, puis Stop/Start, et produit
des vues de face et de dos. Un build Ninja hors réseau et un affichage OpenGL
avec les extensions du moteur sont nécessaires ; `--xvfb` permet d'utiliser un
serveur X virtuel. Les temps sous rendu logiciel ne constituent pas une mesure
de performance sur la machine du joueur.

L'option `--atmosphere` ajoute le composant de ciel réel et attend une capture IBL
publiée avant les images. Les options `--no-cloth`, `--no-shadows` et
`--no-normal-maps` permettent d'isoler un problème de drapé ou d'éclairage.

`--closeup` fige la pose et la caméra pour comparer ombres et normal maps ;
`--caster-probe` isole ensuite les parties peau et cheveux qui projettent des
ombres. `--closeup --closeup-back --translation-probe` compare la même vue arrière
à Y=0 et Y=4096, sans ombres, avec les facettes du shader puis sans facettes.
La régression EGL `check_world_precision.py` teste également l'invariance à cette
translation avec les véritables vertex/fragment shaders, sans dépendre du moteur.
