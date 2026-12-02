# Laboratoire de colosses rocheux

Ouvrir `ENDURANCE/Scene/StoneColossusGeneratorLab.scene`, puis lancer **Play**.
Le laboratoire produit un quadrupède rocheux avec une tête en surplomb, quatre
pattes épaisses et un massif montagneux sur le dos. Sa hauteur par défaut est
**1 mètre**, du sol au sommet, conformément à l'échelle de travail demandée.
La génération est indépendante de la scène Terrain, du personnage, des arbres
et de la lune.

![Aperçu OpenGL du modèle généré avec les paramètres par défaut](images/stone-colossus-preview.png)

[Voir le test de déformation IK et le squelette](images/stone-colossus-ik.png).

## Utilisation

- Les réglages de gauche contrôlent la graine, les proportions, les strates,
  les fractures, l'érosion et les deux couleurs de roche.
- **Aperçu automatique** relance le calcul après une courte pause de saisie.
  Une modification annule un calcul devenu obsolète. Le dernier modèle valide
  reste visible pendant la génération.
- **Variante suivante** change la graine. **Régénérer** conserve les réglages.
- Glisser dans l'aperçu pour tourner ; utiliser la molette pour zoomer.
- Le sélecteur **LOD 0 / LOD 1 / LOD 2** inspecte les trois maillages déjà calculés.
  Le panneau affiche leurs nombres de sommets et triangles et le temps de calcul.
- **Squelette**, **Fil de fer** et **Normales** servent à contrôler la géométrie.
- Déplier **Tester une jambe par IK**, choisir une patte et utiliser
  **Lever le pied** ou le décalage de cheville. Ce contrôle teste le skinning ;
  ce n'est pas encore un système de marche ou de contacts avec le terrain.
- **Exporter les trois LOD et le rig** écrit un GLB en pose de référence,
  indépendamment de la pose de test affichée.

Les paramètres sont sérialisés dans le composant de la scène. Les changements
de caméra, d'éclairage, de LOD et de pose ne relancent pas le générateur.
Le laboratoire peut être réaffiché depuis l'inspecteur du composant.

## Géométrie et coût

Le générateur CPU construit une enveloppe implicite déterministe : corps,
jambes effilées, tête et crêtes pyramidales se raccordent avant l'ajout de
terrasses, de fractures orientées et d'une érosion de faible amplitude.
La géologie utilise les coordonnées locales de référence, et non les
coordonnées du monde. Les proportions sont bornées et l'épaisseur des jambes
est limitée en fonction de leur espacement.

Trois résolutions échantillonnent la même forme et la même graine. Une réduction
par contractions d'arêtes à erreur quadratique retire ensuite des triangles
redondants, en contrôlant la topologie et l'orientation des faces. Les influences
d'os et les attributs sont réévalués sur les sommets résultants. Une transformation
commune ajuste les trois LOD et le squelette à la hauteur finale ; les LOD ne
sont pas normalisés indépendamment.

Les petits fragments isolés produits par des réglages de fracture extrêmes
sont écartés : le résultat reste un corps connecté. Avec les paramètres par
défaut et une résolution de 64, les budgets sont d'environ **52 000 / 20 000 /
9 000 triangles**. Ils varient avec la forme ; l'interface affiche les mesures
réelles de chaque calcul.

Le calcul et l'export se font sur un worker CPU. La génération est annulable ;
une écriture de fichier déjà commencée se termine avant la fermeture. L'aperçu charge les
trois maillages sur GPU une seule fois après le calcul, puis ne dessine que le
LOD choisi. Une vue inchangée réutilise sa texture. Les ressources OpenGL sont
créées et détruites sur le thread du contexte, et le worker est arrêté à la
fermeture de la scène. Il n'y a pas de génération volumétrique par frame.

Cette première version prépare des assets. Elle ne contient pas encore de
streaming de détail à l'échelle kilométrique, de collisions jouables, de blocs
détachables ni de sélection automatique du LOD par distance.

## Squelette et animation future

Le rig partagé comprend **16 os** : racine, torse, cou, tête et quatre chaînes
de trois articulations. Les matrices locales de repos, les inverse-bind,
les indices et les poids des sommets sont présents dans chaque résultat.
Les poids suivent les régions anatomiques, avec des transitions limitées
aux jonctions. Le dos reste principalement lié au torse.

Conventions : mètres, **+Y vers le haut, +Z vers l'avant**. Une pose globale
s'exprime dans l'espace du modèle ; la palette de déformation vaut
`globalPose[joint] * inverseBind[joint]`. Au repos elle est l'identité.
`LegChain` conserve les indices hanche/genou/cheville, le pôle de flexion et
le décalage entre la cheville et le point de contact au sol.

`solveLegPose()` réutilise le solveur analytique à deux segments du moteur.
Il repart du repos et teste une seule patte ; sa cible est la **cheville en
espace modèle**, pas une position de contact en espace monde. Le futur
contrôleur de marche devra combiner les quatre chaînes, gérer les phases
d'appui, la trajectoire du corps et les contacts. La taille géante n'élimine
pas ces étapes d'animation.

`EnduranceColossus::makeEngineAsset()` (en-tête `ColossusEngineBridge.hpp`) prépare un `Skeleton`
moteur et les buffers des trois LOD, compatibles avec `ShapeBufferSkeleton`.
Elle n'enregistre aucun modèle et n'appelle pas OpenGL. Le propriétaire runtime
devra activer un seul LOD et utiliser une pose partagée.

Le format skinné historique du moteur emploie `Vertex.color` pour les indices
et les poids compressés. L'adaptateur conserve ce format ; le matériau runtime
devra fournir la couleur de roche. L'aperçu et le GLB conservent, eux, les
couleurs visuelles par sommet.

## Export

Le chemin par défaut est
`../ENDURANCE/Ressources/Model/Colossus/Baked/stone_colossus.glb` (relatif à `Bin`).
Les bakes locaux sont ignorés par Git ; versionner séparément les assets retenus.

Le GLB contient :

- Trois scènes distinctes, chacune affichant un seul LOD ; LOD 0 par défaut.
- Un seul squelette/skin partagé, avec `JOINTS_0`, `WEIGHTS_0` et inverse-bind.
- Normales, UV planaires simples, couleurs linéaires et matériau rocheux rugueux.
- Les paramètres, la version du générateur et les chaînes IK dans les métadonnées.

L'écriture se termine dans un fichier temporaire avant son remplacement atomique.
Une erreur de validation ou d'écriture préserve le fichier précédent.
Le GLB est destiné aux outils compatibles, notamment Blender. L'importeur
générique actuel du moteur ne charge pas les GLB skinnés : utiliser l'adaptateur
CPU pour une future intégration native, ou une conversion via un outil compatible.

Un outil indépendant utilise exactement le même générateur et le même exporteur :

```bash
cmake -S Tools -B build/Tools -DCMAKE_BUILD_TYPE=Release
cmake --build build/Tools --target endurance_colossus_bake
./build/Tools/endurance_colossus_bake --output /tmp/colossus.glb --height 1 --seed 74631
```

Il ne nécessite ni contexte graphique ni lancement de l'éditeur. Sans `--output`,
il affiche l'aide et n'écrit aucun fichier.

## Vérification

```bash
bash Tests/Colossus/check_core.sh
python3 Tests/Colossus/check_lab.py
```

Les tests CPU couvrent géométrie fermée, échelle, répétabilité, poids, matrices,
déformation IK, export GLB et conversion vers le format moteur. Ils tournent
en compilation normale et avec les optimisations flottantes de Release.
Le second test utilise un contexte OpenGL EGL sans fenêtre, le vrai panneau
ImGui et les sources de production ; il contrôle le rendu, les trois LOD,
la restauration d'état GL et le cycle de vie asynchrone du laboratoire.
