# ENDURANCE — déplacement et animation procédurale

La scène `ENDURANCE/Scene/Terrain.scene` active le personnage, ses déplacements et
les collisions du terrain. `CharacterPreview.scene` conserve la présentation
immobile. Le corps mesure 1,70 m après normalisation du FBX. Aucun clip externe
n'est nécessaire pour les nouvelles poses.

## Commandes

| Action | Commande |
| --- | --- |
| Avancer / reculer / direction | ZQSD ou WASD, relativement à la caméra |
| Tourner la caméra / viser | Maintenir le bouton droit et déplacer la souris |
| Distance de caméra | Molette |
| Sauter / quitter une prise vers le haut | Espace |
| Lancer et conserver le grappin | Maintenir le bouton gauche |
| Donner une impulsion vers son point d'accroche | Maj gauche, une impulsion par pression |
| Rétracter le grappin | Relâcher le bouton gauche |
| Chercher / conserver les prises de rebord | Maintenir E |
| Lâcher les prises et le grappin | Ctrl gauche |
| Freiner activement | Direction opposée au mouvement |

Le réticule apparaît pendant la visée; le point attaché reçoit un repère. Le
grappin dispose de sa logique physique et de ses poses, sans modèle d'équipement.

## Déplacement

La vitesse de course sur terrain plat atteint 40 m/s après environ 15 secondes
d'accélération continue. La vitesse réelle, et non un compteur de touche maintenue,
détermine la progression. Les murs, les freinages et les changements de direction
agissent donc sur la vitesse acquise. Le plafond de course limite la propulsion
au sol; une descente ou le grappin peuvent le dépasser.

Les collisions balaient une capsule sur tout son déplacement. Un impact retire
la composante entrante de la vitesse et conserve le mouvement tangent. Les
réceptions sur pente suivent le même principe. La gravité projetée sur le sol
accélère les descentes et ralentit les montées; un sommet convexe peut provoquer
un décollage. Une traction supplémentaire à faible vitesse permet de démarrer
en montée; elle disparaît progressivement lorsque le personnage prend de l'élan.
L'immobilité sur une pente praticable conserve les appuis. En vol,
la gravité et un contrôle aérien limité s'ajoutent à la vitesse existante.

Le grappin vise depuis la caméra puis vérifie le trajet depuis la ceinture. Sa
portée initiale est de 120 m. L'impulsion initialement réglée à 25 m/s s'ajoute
dans la direction du point d'attache et préserve la composante tangentielle.
La propulsion respecte un plafond de vitesse de 110 m/s. Une corde tendue limite
la distance, une corde détendue
ne pousse pas le personnage. Le mou est repris à mesure que le joueur se
rapproche. Les corrections de contrainte utilisent les mêmes balayages que le
déplacement. Une obstruction ou une surface supprimée libère l'attache.

Les prises de rebord utilisent des points locaux à leur surface. Une ou deux
mains peuvent être retenues, selon la géométrie accessible. Le corps pend sous
les mains et conserve son mouvement au lâcher. Les attaches suivent la
translation et la rotation des supports; leurs identifiants restent valables
uniquement pendant la vie du collider.

## Pose et caméra

La pose suit cet ordre: état physique, appuis, bassin et torse, IK des membres,
cheveux, puis vêtements. Les bras et les jambes utilisent les longueurs du rig
`J_Bip_*` importé; les cibles trop éloignées sont limitées plutôt que d'étirer
les os.

La course distingue le contact, la poussée et le retour de jambe. Le contact
produit une compression brève; le retour suit une courbe plus douce. À grande
vitesse, la cadence reste bornée et la durée d'appui diminue, laissant davantage
de temps à la suspension. Le corps accompagne l'accélération, le freinage, les
virages, les pentes, la chute, la réception et la tension du grappin. Les pieds
plantés conservent leur position sur leur support pendant leur phase d'appui.
Leurs sondes restent sur ce contact jusqu'au décollage, y compris à la frontière
entre deux chunks. Sur une plateforme mobile, l'ancre locale transporte la sonde
avant le test de sol; seuls les pieds libres sondent leur prochain appui.

La caméra possède un pivot indépendant de l'orientation visuelle du corps.
Son FOV passe progressivement de 55 à 70 degrés entre la faible vitesse et
40 m/s, avant l'ajustement de visée. La réaction aux appuis reste faible et peut
être désactivée. Une petite capsule protège le recul de caméra; le rapprochement
devant un obstacle est immédiat et le retour est amorti.

## Exécution et intégration

`EnduranceLocomotion` fonctionne en sous-pas CPU de 1/120 s dans une tâche du
thread physique existant. `CharacterSurfaceQuery` fournit les balayages, rayons,
contacts et attaches Bullet sans transmettre de pointeurs Bullet au rendu.
Le composant publie les entrées par copie et reçoit des instantanés protégés par
mutex. Le rendu interpole deux positions physiques successives; la foulée suit
le temps réellement simulé, y compris lors d'une attente du terrain. Aucun nouveau
thread permanent n'est créé pour le contrôleur.
Les scènes sans tâche de personnage ne parcourent pas les colliders pour ce
service; une réactivation réinitialise l'historique de vitesse des supports.

Les commandes physiques différées possèdent désormais une copie de leurs
arguments, y compris lorsque la méthode appelée reçoit une référence constante.
Cette correction supprime une référence pendante dans les commandes de gravité
et de translation, révélée par les supports mobiles du parcours intégré.

Le terrain reçoit une demande de collisions centrée sur le personnage et son
trajet anticipé, le point d'attache et le rayon visé. Elle est bornée à 96 cellules
LOD0 et utilise les budgets du générateur existant. Une zone vide
n'est considérée prête qu'après sa classification. Le personnage attend une
couverture valide avant d'avancer; une longue interruption du rendu expire
également la couverture transmise au thread physique. La recherche de sol initiale
peut découvrir une surface au-dessus ou en dessous de l'origine demandée.

Les cheveux et les vêtements continuent à employer le pool CPU existant. Les
vêtements libres sont présentés dans le repère monde de leur résultat physique,
avec une extrapolation courte et bornée; leurs points attachés suivent la palette
osseuse courante. Le même calcul est utilisé pour les ombres. Une téléportation
explicite réinitialise les mouvements secondaires.

La vitesse de présentation est mesurée entre deux résultats géométriques
successifs. Elle reste distincte de la vitesse d'intégration du solveur : une
capsule de séparation peut déplacer le tissu sans lui communiquer une impulsion.
Confondre les deux vitesses laisserait le résultat affiché en arrière du corps
dès qu'une tâche arrive avec une image de retard.

Avant de présenter un résultat de vêtement, un contrôle vérifie ses arêtes et
la distance le long du tissu jusqu'aux points attachés. Il tient compte du
dégagement imposé par les capsules du corps. Un résultat trop ancien ou trop
étiré laisse temporairement place au vêtement suivant les os, ce qui évite
les longs triangles lors d'une accélération ou d'un retard du worker.

Le composant conserve `setBasePose` et la composition d'un clip actif: une future
animation hybride peut fournir une pose de départ. Les poses procédurales ne
désactivent pas la lecture des clips. `setMovementInputOverride`,
`locomotionState` et `locomotionPoseDiagnostics` permettent les replays et les
tests du chemin de production.

## Références de conception

- [SIMBICON, Yin, Loken et van de Panne, 2007](https://www.cs.ubc.ca/~van/papers/2007-siggraph-simbicon.pdf): séparation des états de locomotion, contacts et adaptation de l'appui. Le présent contrôleur est cinématique; il ne prétend pas reproduire le simulateur articulé piloté par couples de l'article.
- [David Rosen, Animation Bootcamp: An Indie Approach to Procedural Animation, GDC 2014](https://www.gdcvault.com/play/1020583/Animation-Bootcamp-An-Indie-Approach): référence pour une animation réactive issue de peu de poses cibles. Ici les poses cibles et trajectoires sont calculées par le code, sans importer de clip.

Le rythme de course et les réactions de caméra sont des choix artistiques propres
à ENDURANCE. À 40 m/s, la locomotion est volontairement stylisée; le rendu doit
être évalué en jeu, avec les échelles et distances du terrain réel.

## Vérifications reproductibles

Depuis la racine du dépôt, après une compilation du moteur et de Bullet:

```sh
bash Tests/run-character-locomotion.sh
bash Tests/run-character-locomotion-pose.sh
bash Tests/run-character-motion-query.sh build/character-debug/ThirdParty/Bullet3
bash Tests/run-command-queue-lifetime.sh
bash Tests/run-cloth-async.sh
bash Tests/run-character-cloth-presentation.sh
python3 Tests/Terrain/check_collision_demand.py
EGL_PLATFORM=surfaceless python3 Tests/Character/check_cloth_presentation.py
python3 Tests/Character/run_engine_smoke.py --build-dir build/character-debug --output /tmp/endurance-movement --movement
python3 Tests/Character/run_engine_smoke.py --build-dir build/character-debug --output /tmp/endurance-terrain-walk --movement --terrain
```

Les scripts CPU couvrent les mathématiques normales et `-ffast-math`, les
balayages Bullet réels, les supports mobiles et les matrices du FBX réel. Les
tests du terrain couvrent également le scheduler avec un GPU retardé et la
publication effective des colliders dans Bullet.
Le test de vêtement importe le FBX réel, applique la pose idle et les capsules
du personnage, puis vérifie que la robe et la ceinture stabilisées restent
simulées, tandis qu'un décalage de plusieurs mètres est rejeté. Il anime ensuite
le rig à 60 et 120 Hz, avec accélération et paliers à 40 puis 110 m/s, pour
vérifier qu'un résultat retardé d'une ou deux images reste utilisable.

Le parcours intégré produit `report.json`, une trace `motion.jsonl` et des
captures HDR du chemin de rendu normal. Il vérifie les commandes injectées
dans le composant de production, la publication physique, les poses, la caméra
et l'arrêt/redémarrage. Le mode terrain emploie une petite configuration du vrai
générateur, afin de tester l'apparition et le déplacement sans lancer le rayon
de visibilité de 40 km de la scène de travail.

Les captures logicielles servent à vérifier la géométrie et les transitions;
elles ne constituent pas une mesure de performances sur le GPU du joueur.
Les [résultats de validation](character-locomotion-validation.json) conservent
les mesures du parcours et du terrain. Avec environ 100 ms par image sous
llvmpipe, les vêtements utilisent souvent leur repli skinné pendant la course;
ce parcours confirme leur stabilité, mais pas leur fluidité sur le GPU cible.
