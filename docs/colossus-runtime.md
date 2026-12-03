# Stone colossus appearance event

`Terrain.scene` now owns an `EnduranceWorldEventsComponent` on the **World Events** empty. The laboratory remains an offline authoring scene. The runtime reads `ENDURANCE/Ressources/Model/Colossus/Baked/stone_colossus.glb`; it never runs the 512³ generator. The GLB must be downloaded through Git LFS, not left as its small pointer file.

## First appearance

One colossus is enabled by default, approximately **1,000 metres high**. Loading, GLB validation, native vertex conversion and footprint measurement run on one temporary CPU worker. Three LODs are uploaded once on the render thread; they share a 20-joint skeleton and exactly one LOD is drawn.

After the configured delay, the event ranks a bounded set of candidates from the **currently published terrain meshes**, farthest first. It reserves room for the footprint inside the terrain view distance and validates all six supports asynchronously before showing the creature. The distance is checked again against the current observer before accepting a result. There is no guaranteed spawn deadline: incomplete terrain, an insufficient view distance or unreachable height differences keep the event waiting. The inspector reports the state and the last failure.

Marine chunks are eligible. Feet stand on the loaded seabed, not an invented sea-level plane. This version suppresses ground dust below sea level; water splashes are not implemented. No rock shedding, climbing collision or damage behavior is added by this event.

## Walking and support

`StoneColossusMotion` reworks the persistent world-foot anchors, deviation-based step selection, cached landing targets and lifted swing from Deep's `CreatureController`. It uses ENDURANCE's analytic two-bone IK for each of the six disjoint chains. Only one foot lifts at a time; the other five remain fixed in double-precision world coordinates. Local IK subtracts the double root before converting to float.

The baked legs are almost straight. A configurable **20 m body lowering** reserves bend for the stride; without this reserve the body reaches a leg's extension limit before the next step. The default stance pulls the six sole targets 10% inward (`footSpread = 0.90`) in both spawn probes and subsequent step planning. Compared with the initial 60 m lowering, the body now sits 40 m higher while retaining a bend margin. The support plane fits the cached planted contacts and smoothly inclines the mountain, capped at 12 degrees. No extra terrain samples are required for body tilt. Feet preserve their horizontal orientation while the body tilts above them.

Ground contacts and visual sole targets are separate: each planted sole sits **20 m below** its sampled surface, while particles originate at the visible contact. Existing planted heights are retained through LOD replacement, rather than snapping to each new terrain mesh.

An unavailable current/next support pauses the body and swing. A missing, too steep or unreachable planned contact blocks the next step and is retried at the planning cadence. There is no fallback to zero height and no movement into speculative chunks. The controller checks reach and retains its previous safe pose rather than stretching stone limbs.

## Terrain query cost

`ResidentSurfaceSampler` only reads vertices already owned by the terrain mesher. CPU broad-phase checks published chunk bounds. A compute workgroup tests the existing packed triangles against a vertical probe. Results are collected through a zero-time fence poll; there is no `glFinish`, blocking readback, density evaluation, new collider or terrain loading interest.

Hard limits per batch:

| Resource | Limit |
| --- | ---: |
| Probe points | 16 |
| Intersecting mesh/probe pairs | 256 |
| Triangle tests | 2,000,000 |
| Result readback | 4 KiB |
| In-flight batches | 1 |

An over-budget column is refused completely, so a partially scanned cave floor cannot substitute for its roof. Publication is checked again at delivery; an unloaded upper surface cannot become a lower fallback. A loaded replacement at the sampled height permits ordinary LOD handover. This availability test is a bounds test between exact queries, not a second exact triangle intersection each frame.

Defaults are two planning opportunities per second and five inexpensive residency checks per second. Exact terrain queries are only submitted when a new step or spawn candidate needs one. There is no per-particle CPU simulation. IK has fixed size, no steady-state heap allocations, and skips work while paused. An unchanged pose does not upload another skinning palette. These are bounded-cost design choices, not a claim of measured zero CPU/GPU cost on target hardware.

## Rendering and effects

The colossus uses opaque native skinned rendering and a rock material. LOD choice uses distance from the actor envelope with hysteresis: approximately 1.25 heights for LOD0 and three heights for LOD1. Camera-relative actor frames now share the precise origin of the camera's owning actor, so adding a giant cannot replace the character's origin in deferred lighting. Existing legacy rendering remains supported.

One plant edge produces one effect event. At LOD0/1 and within the effect range, a fixed number of dust billows launch in cones around the foot rim and evolve with the existing particle wind system. The rim radius is measured once from the foot-weighted coarse mesh; particle counts do not grow with creature scale. Dust keeps its original near range and LOD0/1 budget. Camera impacts are admitted independently at all three LODs, with 1.5 times the initial strength and three times the initial reach (up to 5.4 km); this does not add distant particle work. Discarded contacts are not replayed later.

`Endurance::CameraEffects` is a reusable eight-impact mixer, with smooth oscillations, finite envelopes, distance attenuation and bounded combined strength. The character applies its result after the normal orbit/collision camera pose. It does not feed shake into movement direction and does not accumulate offsets frame after frame. Start, stop and teleport clear the character's camera effects.

## Spatial audio

`ColossusAudio` owns a bounded bank loaded once by a temporary worker from `ENDURANCE/Ressources/Sound/Event`. The four `collossus_step_[1..4].wav` variants are chosen without immediate repetition and played at each actual footplant, with a small pitch variation. Six reusable impact voices share the four buffers so tails can overlap without a restart; excess simultaneous events are discarded. `collossus_pressence.wav` is a 54-second loop emitted from the body, with its seam conditioned once at loading. Its gain eases down while the creature is stopped.

All five source files are stereo and are downmixed to mono once during loading for positional playback. Default audible ranges are **6 km for presence** and **8 km for impacts**, with a broad near field, inverse-distance attenuation and a smooth final cutoff. These ranges are independent of particle LOD, the dust toggle and submerged seabed contacts. The existing SFX bus and global pause apply normally. No sound is played before the creature's appearance is validated.

Source positions are converted from double world offsets into listener space before float submission, preserving directional panning far from the origin. No global OpenAL distance setting is changed. Ordinary updates do no file I/O, decoding, seam processing or terrain queries; inactive impacts are skipped and only seven sources can exist. Cancellation on teardown skips remaining files and joins the current load before shared buffers are released.

## Controls and extension points

Select **World Events** in the Terrain scene. Settings can be serialized in its script data; the inspector exposes the common controls and **Restart appearance event**. Asset/locomotion changes apply to the next appearance. Audio gains and ranges apply live. The runtime defaults are:

| Setting | Default |
| --- | ---: |
| `colossusHeight` | 1,000 m |
| `appearanceDelay` | 8 s |
| `minimumAppearanceDistance` | 2,500 m |
| `movementSpeed` | 4 m/s |
| `stride` | 60 m |
| `stepSeconds` | 6 s |
| `footLift` | 35 m |
| `footEmbed` | 20 m |
| `bodyCrouch` | 20 m |
| `footSpread` | 0.90 |
| `maximumBodyTiltDegrees` | 12° |
| `planningInterval` | 0.5 s |
| `residencyInterval` | 0.2 s |
| `colossusAudio` | enabled |
| `audioVolume` | 0.85 |
| `presenceGain` / `impactGain` | 0.32 / 0.90 |
| `presenceRange` / `impactRange` | 6,000 / 8,000 m |

The appearance director owns lifecycle and scheduling. `ColossusAppearance`, `Motion`, `ColossusRenderer`, terrain probes `ColossusFootEffects` and `ColossusAudio` remain separate. Future weather appearances can use their own actor behavior and the same camera-effect module; no storm/tornado placeholder simulation runs now. The current colossus heads inward along its initial heading and waits at unavailable or impassable terrain; it does not yet plan a route around obstacles.

## Verification

Focused runners under `Tests/Colossus` cover baked GLB validation (including the real asset), continuous six-leg gait, fixed anchors, unreachable/missing terrain, distant coordinates, appearance/LOD policy, multi-actor rendering origins, skin/shadow shader agreement and bounded camera/dust effects. `Tests/Terrain/check_resident_surface.py` exercises real OpenGL probes, unload, cancellation, LOD handover and the work budgets. Audio regressions cover asynchronous cancellation, mono/shared buffers, overlapping voices, variant selection, pause/SFX bus, distance fades and large-coordinate directional panning. Director integration verifies audio delivery at LOD2 and below sea level with particles disabled. Existing terrain scheduling, sea publication, character particles and deferred-lighting regressions are retained.

Headless GPU checks use software OpenGL. Walking, scale, perceived impact strength and rendering cost still need an in-game check on the target GPU.
