# Poussière des appuis

Le personnage émet une petite bouffée au contact de chaque pied pendant la
marche, la course et le sprint. Le point de départ est discret ; les volutes
s'élargissent, dérivent légèrement avec le vent puis disparaissent. Les quelques
grains retombent plus vite. Le nuage reste à son point de naissance lorsque le
personnage repart.

Le réglage global applique désormais **×10 particules par appui, ×2 durée de vie
et ×2 taille** à toutes les recettes. Les différences de couleur et de densité
entre biomes sont conservées ; Marine reste sans poussière.

## Réglages

Dans **Character Manager → Footstep particles** :

- **Footstep dust enabled** : activation de l'effet.
- **Footstep density** : quantité globale, de zéro à la recette complète.
- **Footstep biome preview** : sélection artistique d'un biome ; revenir à
  **Automatic terrain biome** pour utiliser le biome sous le personnage.
- Les compteurs montrent les bouffées et particules encore actives, ainsi que
  le nombre total de pas ayant émis.

Les couleurs, opacités, durées, rayons initial/final, soulèvements, dispersions
et quantités sont regroupés dans
`ANTAGONIZ/Header/ProjectUser/EnduranceFootstepProfiles.hpp`.
Ces valeurs sont les recettes de base ; les multiplicateurs communs se trouvent
dans `EnduranceFootstepParticles.hpp`. Ils sont appliqués après les limites des
recettes : le sable rouge vit bien 2,30 s et son rayon final atteint 0,58 m.

| Terrain | Aspect |
| --- | --- |
| Glace et toundra gelée | Poudre claire, froide, assez légère |
| Déserts rouges et plateaux arides | Poussière fine plus abondante, rouge ou ocre |
| Désert volcanique | Cendre sombre sans émission lumineuse |
| Terrains rocheux | Nuage court, peu dense, davantage de gravillons |
| Forêts et prairies | Petites bouffées terreuses, discrètes |
| Marais et mangrove | Fines projections sombres, très peu de nuage |
| Marine | Pas de poussière |

## Déclenchement et coût

Les contacts proviennent des cycles réellement lus par le contrôleur
d'animation. Les franchissements sont collectés durant l'intégration de phase,
y compris les contacts du sprint qui traversent la fin du cycle. Une petite
file fixe empêche les doublons aux changements de vitesse. L'IK et les sondes
physiques déjà disponibles valident ensuite que le pied est bas et proche
d'une surface du terrain. Un pied levé, une pose idle, une chute, une prise ou
une plateforme ordinaire ne déclenche pas de poussière. Les contacts trop
anciens ou non vérifiables sont abandonnés ; aucun rayon physique supplémentaire
n'est lancé sur le thread de rendu.

Les collisions du terrain transportent une provenance explicite à travers
les snapshots physiques. Le biome est échantillonné à la position du joueur,
indépendamment de la caméra, par deux petits buffers GPU asynchrones. Une
requête est soumise au maximum dix fois par seconde, après 1,5 m de déplacement.
Les résultats éloignés de plus de 12 m sont rejetés. Tant qu'aucun résultat
valide n'est prêt, le système attend sans bloquer le rendu. Le ciel continue à
utiliser son propre échantillon ; la poussière ne change pas sa palette.

Le pool contient **32 bouffées de 120 particules au maximum**, soit **3 840**.
Chaque appui émet dix fois son ancien nombre entier de volutes et de grains,
y compris dans les biomes peu denses. Doubler le nombre de bouffées disponibles
accompagne le doublement de leur durée de vie, sans raccourcir les anciens nuages.
Une émission recycle un emplacement libre sans recréer de buffer ni de shader.
Si le pool est plein, le nouveau pas est ignoré et les nuages existants finissent
leur vie. Les positions, rayons et opacités sont évalués directement dans le
vertex shader à partir de l'âge ; le CPU met seulement à jour les petits blocs
de paramètres des bouffées vivantes. Le rendu utilise le `ParticleSystem`
existant : un draw instancié et un dispatch vide de compatibilité tant qu'il
reste une bouffée, aucun de ces appels lorsque le pool est vide.

Les particules utilisent le test de profondeur et une intersection adoucie avec
le terrain opaque, puis la composition atmosphérique existante. Aucun nouveau
framebuffer, texture de fumée, collision de particules ou éclairage individuel
n'est calculé. Les positions restent locales à chaque impact pour préserver les
petites volutes loin de l'origine. Une téléportation ou Stop efface les effets ;
une transition de biome laisse les nuages déjà nés se dissiper avec leur recette
d'origine.

## Vérification

Les tests ciblés sont disponibles avec les dépendances de test habituelles du
projet :

```sh
bash Tests/Character/run_footstep_contacts.sh
bash Tests/Character/run_footstep_profiles.sh
bash Tests/run-character-animation.sh
bash Tests/run-character-locomotion-pose.sh
bash Tests/run-character-motion-query.sh build/character-debug/ThirdParty/Bullet3
EGL_PLATFORM=surfaceless python3 Tests/Character/check_footstep_gpu.py
EGL_PLATFORM=surfaceless python3 Tests/Character/check_footstep_runtime.py
EGL_PLATFORM=surfaceless python3 Tests/Character/check_footstep_runtime.py --fast-math
EGL_PLATFORM=surfaceless python3 Tests/Atmosphere/check_game_component.py --footstep-biome-only
EGL_PLATFORM=surfaceless python3 Tests/Atmosphere/check_game_component.py --footstep-biome-only --fast-math
```

Après compilation du moteur, `Tests/Character/run_engine_smoke.py --movement
--start-phase footsteps` lance un personnage réel sur des triangles Bullet
classés terrain, puis sur une surface générique, et vérifie les émissions,
le saut, l'arrêt, la téléportation et l'extinction. Les tests pixels vérifient
naissance, expansion, dissipation, occultation, intersection douce et stabilité
à Y=4096. Le test runtime vérifie saturation, recyclage, buffers stables et
absence de draw/dispatch à vide. Ces validations sous OpenGL logiciel portent
sur le fonctionnement ; elles ne mesurent pas les performances du GPU du joueur.
