# Lunar meteorite authoring laboratory

![Native preview of a generated lunar fragment](images/lunar-meteorite-preview.png)

Open `ENDURANCE/Scene/MeteoriteGeneratorLab.scene` and press **Play**. The separate laboratory creates one isolated rocky lunar fragment; it does not start a shower or change the Terrain scene, moon, or colossus generators.

The settings panel controls the deterministic seed, longest diameter in metres, elongation, fractures, erosion, noise octaves, craters and rock colours. **Variante suivante** changes the seed. The default fragment is 20 m across. Automatic updates wait briefly after edits, then run generation and preview conversion on a temporary CPU worker. Camera and lighting controls never regenerate geometry.

The preview panel offers orbit dragging, mouse-wheel zoom, a reset view, solar lighting, wireframe, normals and a LOD0/1/2 selector. All three LODs are prepared together from the same shape. Only the selected LOD is uploaded/drawn; unchanged camera/light settings reuse the cached preview image. The preview uses the existing lunar mesh viewer with a white atlas and the meteorite's vertex colours. Preview centring/scaling does not alter exported world dimensions.

**Exporter les trois LOD (GLB)** writes a self-contained model to `ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite.glb` by default. Change the filename to keep multiple variants. Export reuses an unchanged generated asset, or regenerates edited settings before writing. There is no automatic export. An interrupted or failed generation keeps the last good preview; cancellation before publication leaves the output untouched. Once publication starts, the lab waits for the atomic export to finish.

This produces static assets for the [lunar meteor shower](meteor-shower.md). Flight, fire/trails and ground impacts belong to that runtime event, not to this authoring scene. The meshes need no skeleton.

Validation: `python3 Tests/Meteorite/check_lab.py` exercises the real component, ImGui panel and native GL preview with narrow service fixtures, including settings, asynchronous generation/cancellation, LOD switches, preserved previous models, export and resource cleanup. Use `--capture-dir <path>` to save native-rendered previews, and `--fast-math` for Release-style arithmetic.
