# Laboratoire de montagne vivante à six pattes

Ouvrir `ENDURANCE/Scene/StoneColossusGeneratorLab.scene`, puis lancer **Play**.
Le générateur produit un massif rocheux presque circulaire, porté par six pattes
épaisses. Les attaches sont sous le massif et en retrait du bord. La hauteur
finale reste **1 mètre par défaut**, réglable indépendamment de la forme.
Le dessous comporte des saillies et des creux rocheux de grande taille, pour
rester lisible depuis le sol. Les semelles sont concaves et fracturées sur toute
leur surface, pourtour compris. Des zones de contact assurent l'appui ; les
reliefs entre elles restent visibles lorsque la patte se lève.

Cette version remplace le premier générateur de quadrupède : son champ CPU,
son extraction par tétraèdres et ses paramètres de tête/corps sont supprimés.
Le terrain, les arbres et la lune ne sont pas modifiés.

Captures du maillage réellement généré en 512³ dans l'aperçu du laboratoire :

![Massif et six pattes](images/stone-colossus-preview.png)

![Relief sous le massif et semelles concaves](images/stone-colossus-underside.png)

![Détail d'une semelle générée](images/stone-colossus-sole-detail.png)

![Pose de test et squelette IK](images/stone-colossus-ik.png)

## Utilisation

- **512³** est la qualité par défaut. Les résolutions 64, 128 et 256 permettent
  d'explorer les proportions plus rapidement avant le calcul détaillé.
- Les contrôles séparent rayon du massif, hauteur de montagne, épaisseur de
  base, hauteur/épaisseur des pattes, retrait des attaches et écartement des pieds.
- La graine, les octaves de bruit, les strates, fractures, érosion et couleurs
  permettent de varier la géologie. Le bruit est accumulé à plusieurs échelles.
- Une modification peut relancer automatiquement la génération. Le dernier
  modèle valide reste affiché pendant le calcul ; une demande devenue obsolète
  est annulée.
- Les trois LOD sont inspectables sans régénération, avec fil de fer, normales,
  éclairage et squelette. Glisser dans l'aperçu pour tourner, molette pour zoomer.
- **Tester une jambe par IK** sélectionne l'une des six pattes et déplace sa
  cheville. Le bouton de levée du pied sert à vérifier les poids et la flexion.
- **Exporter les trois LOD et le rig** écrit un GLB dans la pose de référence,
  même si une pose de test est affichée.

Le calcul détaillé nécessite un contexte OpenGL avec compute shaders. Aucune
réduction de résolution ni substitution par l'ancien générateur CPU n'est faite
silencieusement. Une limite matérielle ou un budget dépassé produit une erreur.

## Volume GPU et LOD

Une **seule grille complète de 512 × 512 × 512 échantillons** est conservée sur
le GPU. Sa densité R32F occupe **512 Mio**, hors buffers de travail et maillages.
512 échantillons correspondent à 511 cellules par axe pour le premier LOD.

| LOD à la qualité par défaut | Échantillons par axe pour l'extraction | Champ source |
| --- | ---: | --- |
| LOD 0 | 512 | Volume GPU 512³ |
| LOD 1 | 256 | Même volume GPU 512³ |
| LOD 2 | 128 | Même volume GPU 512³ |

Une passe 2D prépare les colonnes du massif pour ne pas recalculer la forme
montagneuse à chaque hauteur. La passe 3D ajoute le dessous, les six pattes et
le relief rocheux volumétrique. Le marching cubes GPU compte les triangles avant
d'allouer leur sortie, puis les émet. Les LOD couvrent les mêmes bornes physiques.

Le volume est continu ; les soumissions de calcul et lectures de sortie sont
bornées en taille pour limiter les longs blocages du pilote Windows. Il ne s'agit
pas de morceaux de terrain indépendants. La densité utilise une texture 3D,
pour ne pas exiger un SSBO de 512 Mio sur les pilotes qui les limitent à 128 Mio.
Les capacités du pilote et les budgets de sortie sont vérifiés.

Avec les réglages par défaut et la graine 74631, le calcul validé produit
2 154 412 / 495 648 / 116 712 triangles pour les trois LOD en compilation
`fast-math` (une variation de quelques triangles est possible selon les calculs
flottants du compilateur). Le pic des allocations
GPU de génération est d'environ **552 Mio**, et la lecture des résultats vers
le CPU d'environ **163 Mio**. Ces valeurs ne comprennent pas les copies CPU et
les buffers de l'aperçu. Le volume de travail est libéré avant l'affichage.

Les shaders sont propres au colosse, sous `Asset/Shader/Colossus`. Le comptage,
les tables de cellules régulières et l'émission reprennent la méthode du terrain
par copie isolée. Aucun shader de terrain ni état de génération de terrain n'est
partagé. Les tables tierces conservent leur licence d'origine.

Après la lecture GPU, un worker CPU soude les sommets par identifiant d'arête,
nettoie les fragments isolés, calcule les couleurs et les poids, puis normalise
ensemble les trois LOD et le rig. L'aperçu charge les maillages une fois et
réutilise sa texture lorsque la vue et la pose sont inchangées. Les opérations
OpenGL restent sur le thread propriétaire du contexte.

## Rig et intégration future

Le squelette commun comporte **20 os** : racine, massif et six chaînes de trois
articulations (hanche, genou, cheville). Les chaînes suivent la disposition
radiale des jambes. Les zones de déformation restent autour des articulations ;
le massif est lié à son os central.

Conventions : mètres, **+Y vers le haut**. Les matrices locales de repos,
`inverseBind`, indices d'os et poids sont exportés. La palette de skinning est
`globalPose[joint] * inverseBind[joint]` ; elle vaut l'identité au repos.

`solveLegPose()` réutilise le solveur à deux segments du moteur. Il teste une
patte depuis le repos, avec une cible de **cheville en espace modèle**.
La marche autonome devra encore combiner les six chaînes et gérer les appuis,
les contacts avec le terrain et le déplacement du massif.

`EnduranceColossus::makeEngineAsset()` convertit le résultat vers le `Skeleton`
et les buffers skinnés natifs, sans créer d'instance de jeu ni appeler OpenGL.
Le runtime devra sélectionner un LOD et partager sa pose. Le format historique
stocke les influences dans `Vertex.color` ; un matériau runtime devra donc
fournir la couleur de roche. L'aperçu et le GLB conservent les couleurs de sommets.

## Export

Chemin par défaut, relatif à `Bin` :
`../ENDURANCE/Ressources/Model/Colossus/Baked/stone_colossus.glb`.
Les bakes locaux sont ignorés par Git.

Le GLB contient trois scènes (une par LOD), un skin partagé, les matrices de
repos, normales, couleurs, UV planaires simples et métadonnées des six chaînes
IK. Il enregistre les paramètres et la version 4 du générateur. L'écriture
complète précède le remplacement du fichier ; une erreur préserve le précédent.
L'annulation est désactivée lorsque la publication du fichier a déjà commencé.

Ce GLB est destiné aux outils compatibles, notamment Blender. L'importeur
générique actuel du moteur ne charge pas les GLB skinnés : l'adaptateur CPU
fourni prépare l'intégration native. L'ancien outil `endurance_colossus_bake`
sans contexte graphique a été supprimé avec le générateur CPU.

## Vérification

```bash
bash Tests/Colossus/check_core.sh
python3 Tests/Colossus/check_lab.py --fast-math
```

Les tests utilisent un véritable contexte OpenGL EGL, le générateur GPU et le
panneau de production. Ils couvrent le rig, les six cibles IK, les trois LOD,
l'export, le format moteur, les états GL et le cycle de vie asynchrone.
Leur résolution réduite permet une exécution régulière sur un rendu logiciel ;
les vérifications en 512³ sont à distinguer de ces tests rapides.

Pour vérifier également le volume complet et conserver un GLB avec des captures
du maillage réellement calculé :

```bash
python3 Tests/Colossus/check_gpu.py --resolution 512 --single \
  --output-dir /tmp/colossus-512 --capture-dir /tmp/colossus-512-captures
```

Le test contrôle notamment que les trois surfaces sont fermées et connectées,
que les six pieds existent dans la géométrie et sont pondérés, et que chaque
chaîne IK déforme sa patte. Des intersections avec le maillage mesurent le creux
central et le pourtour porteur de chaque semelle, ainsi que l'amplitude du relief
sous le massif. Plusieurs anneaux de points contrôlent le relief du pourtour
après soustraction d'un plan ajusté, pour détecter le retour d'une semelle lisse.
Le contrôle des poids inclut tout l'intérieur des cavités et les zones d'appui.
Le nettoyage conserve les faces minuscules nécessaires
à la fermeture du maillage ; une face réellement écrasée est signalée comme erreur.

La génération complète 512³ a été exécutée avec OpenGL 4.5 / Mesa llvmpipe,
ainsi que les tests standard et `fast-math`. llvmpipe étant un rendu logiciel,
ces essais valident le chemin GPU et ses résultats, pas les performances sur
une carte graphique. Le lancement complet du jeu sous Windows reste à vérifier.

Les collisions jouables, blocs détachables, marche autonome et sélection
runtime du LOD par distance restent des étapes ultérieures.
