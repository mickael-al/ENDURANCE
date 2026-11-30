# Précision du rendu du personnage à grande distance

Le composant active `preciseRendering` par défaut. Ce paramètre se choisit avant
`start()` ; `false` rétablit les shaders et le chemin de rendu précédents pour
comparer. Aucun fichier de terrain, mesh, format de vertex, palette d'os ou
réglage de simulation n'est modifié.

## Organisation

`Ge::CameraRelativeModelFrame` est un adaptateur optionnel partagé par les
15 meshes du personnage. Il conserve les `Model` existants, leur allocation,
leurs matériaux et leurs groupes de draw calls. Tous ces meshes ont la même
transformation de modèle : celle du `SkinnedTransform`. Cette première version
réserve une seule origine précise par vue et refuse un second adaptateur actif.
Étendre ce mode à plusieurs transformations indépendantes nécessitera de
partager explicitement l'origine précise de caméra entre leurs adaptateurs.

L'adaptateur compose la hiérarchie **locale** du squelette et de la caméra en
double précision. Il soustrait la position de caméra avant de convertir les
matrices en `float`. Convertir l'ancienne matrice mondiale float en double
n'aurait pas récupéré les détails déjà perdus. Le seul ajout à `GObject` est
un accesseur de lecture de l'échelle locale ; ses calculs actuels restent inchangés.

`setRootPositionD(glm::dvec3, teleport)` permet de fournir une position précise.
Le root existant conserve une copie float pour l'éditeur et la physique ;
l'adaptateur garde le résidu en double et l'applique aussi à la caméra enfant.
Les déplacements suivants de ce root conservent le résidu. L'API `setRootPosition`
existante continue de fonctionner. Un redémarrage depuis les paramètres de scène
utilise toujours `spawnPosition`, qui reste float.

Le GPU continue à travailler en float. Les normales restent orientées selon les
axes du monde, les positions de rendu selon une origine placée à la caméra. Le
skinning est toujours local et utilise la même palette d'os ; il ne fait aucun
calcul double supplémentaire.

## Publication et éclairage

L'adaptateur utilise `CustomRenderer::drawRenderer()` pour publier ses données
après la mise à jour finale des cascades et avant les draws des modèles. Cette
méthode n'émet aucun draw. La publication DSA ne modifie aucun binding OpenGL et
ne relit jamais le GPU.

Le buffer partagé contient :

| Données | Taille |
| --- | ---: |
| Matrices modèle relatif / modèle-vue, origine, compteurs | 160 octets |
| Matrice relative d'une couche d'ombre | 64 octets par couche |
| Position relative d'une lumière active | 16 octets par lumière |

Une seule publication par personnage et par image remplace les conversions
dans ses shaders ; les anciens buffers du moteur restent disponibles. Le vecteur
CPU réutilise sa capacité. `glNamedBufferData(..., GL_STREAM_DRAW)` permet au
pilote de renouveler le stockage sans attendre la consommation de l'image
précédente. Aucun thread, framebuffer ou draw supplémentaire n'est ajouté.

Les matrices directionnelles et spot étaient déjà calculées en double avant
leur conversion. `LightManager` en garde maintenant une copie indexée. Pour les
points, une copie double est calculée séparément. `getRelativeShadowMatrix()`
annule l'origine en double puis produit une matrice float ; il n'effectue ni
allocation ni appel GL. Les matrices float historiques restent inchangées.

Les branches nouvelles sont isolées par `GE_CAMERA_RELATIVE`. Les bindings du
buffer sont 7 en géométrie/ombre, 9 en forward et 6 dans l'éclairage différé.
Dans les matériaux, il occupe l'entrée additionnelle 3 : os/offset restent en
0/1 et la ceinture garde l'entrée 2. Il faut le rattacher après
`setupMaterials()`, qui réinitialise cette liste.

Les vêtements restent dans le pipeline différé. Leur alpha de G-buffer vaut
exactement `2.0` dans cette variante : c'est un marqueur de rendu, pas une
transparence. `Geometry/relative_material.glsl` définit ce contrat. Le format
RGBA16F existant suffit ; les alphas habituels et ceux du feuillage restent
distincts. Seuls ces pixels utilisent l'éclairage relatif dans la passe
existante. Les pixels du terrain et des autres objets conservent leur calcul
historique. SSAO, normales géométriques, émission et traitements du feuillage
gardent leurs canaux actuels.

Les variantes différées avec/sans SSAO se compilent une fois lors de
l'initialisation du premier adaptateur. Aucune compilation ne se produit pendant
la publication. La destruction désinscrit le renderer et rend la sélection du
pipeline différé à son état classique.

## Cheveux, ceinture et filaments

Les cheveux construisaient déjà leurs collisions dans leur espace local. Pour
la ceinture, `BodyColliders::updateActorLocal()` fournit directement les capsules
dans l'espace du solveur. `SkinnedCloth::setActorLocalColliders(true)` évite leur
aller-retour par le monde float. Ce mode est optionnel et désactivé par défaut
pour les autres utilisateurs du moteur. La présentation de la ceinture mélange
physique et skinning dans le même repère relatif, y compris dans les ombres.

Le point d'émission des filaments est évalué depuis la pose de tête avant la
conversion float. Leur historique reste en double ; le renderer soustrait la
caméra en double avant de transmettre son offset. Le nombre de filaments,
le sampling, le fading et leur désactivation de jour sont inchangés.

## Limites de cette étape

- La locomotion, Bullet, les requêtes de sol et l'IK utilisant ces contacts
  gardent leurs coordonnées mondiales float. Cette étape stabilise la
  présentation du personnage et de sa caméra ; elle ne rend pas la physique
  entière double précision.
- Les arbres, particules de poussière et objets classiques gardent leur chemin
  actuel. Le terrain n'est pas migré.
- L'atmosphère et les anciens plans masquant des lumières reçoivent encore une
  position mondiale approximative. Les calculs fins de géométrie, reflets,
  atténuation locale et ombres du personnage utilisent les positions relatives.
- Les placements des cascades restent ceux du moteur. Changer leur origine peut
  changer l'échantillonnage de la shadow map ; la résolution des ombres n'est
  pas augmentée.

## Vérification

Les tests ciblés couvrent les variantes historiques et relatives, les trois
types de lumières, les ombres, le mélange physique/skinning, les contacts de
ceinture et les filaments. Les chemins historiques d'éclairage et les matrices
d'ombre sont comparés aux versions précédentes, également avec fast-math.

```sh
python3 Tests/Character/check_shaders.py
python3 Tests/Character/check_relative_lighting.py
python3 Tests/Character/check_cloth_presentation.py
python3 Tests/Character/check_speed_trail.py
python3 Tests/Character/check_speed_trail.py --fast-math
python3 Tests/Atmosphere/check_relative_shadows.py --legacy-revision a6ff1fe
bash Tests/run-character-body-colliders.sh
bash Tests/run-cloth-async.sh
```

`Tests/Character/run_world_precision_smoke.py` utilise le véritable moteur,
le FBX et les shaders de production d'un build Ninja offline. Il compare le
personnage près de l'origine, à 100 km puis à 1 000 km, avec des déplacements
fractionnaires, en vue de face/dos, et teste aussi les simulations actives.
Les durées mesurées sous Mesa logiciel servent au contrôle de régression ;
elles ne prédisent pas le framerate sur la carte graphique du joueur.

La compilation complète Debug et les 25 captures de ce test passent. À 100 et
1 000 km, profondeur, silhouette, normales et albédo sont strictement identiques
à la vue proche de l'origine. Sans ombres, le HDR est aussi identique ; avec les
cascades conservées, la variation L1 maximale du HDR est de 0,888 % contre
39,83 % sur le chemin historique. Les 53 os de cheveux et les 201 particules de
ceinture restent finis et bornés dans le scénario distant avec simulation.
Le test vérifie aussi Stop/Start et le refus d'un second adaptateur actif.

Dans cette scène à deux lumières et quatre couches d'ombre, la publication vaut
448 octets par image, avec environ 0,016 ms CPU médian de préparation et d'appel
d'upload dans un run séparé sans autre scénario graphique concurrent. Aucun gain
de FPS ni absence absolue de surcoût GPU n'est déduit de ces mesures logicielles.
Le [résumé numérique](../Tests/Character/world-precision-validation.json)
conserve les comparaisons par vue.

```sh
python3 Tests/Character/run_world_precision_smoke.py \
  --build-dir /chemin/du/build --output /chemin/des/resultats \
  --xvfb /chemin/vers/Xvfb
```
