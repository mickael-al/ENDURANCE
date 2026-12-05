# Lunar meteor shower event

Native effect previews on a neutral test background (without terrain or post-processing):

![Moving fire and black smoke](images/lunar-meteor-flight.png)

![Impact dust ring and rising plume](images/lunar-meteor-impact.png)

In **Terrain → World Events**, press **Force meteor shower now (debug)** to test immediately. Automatic selection chooses between the enabled colossus and lunar shower with equal weights, on the existing seeded 240–360 second cadence. Only one event owns the scene slot at a time. Disabling automatic selection pauses the scheduler, not an already running event's lifetime.

The director constructs only the selected actor. Before a trigger there is no meteor model/audio loading, terrain sampling, simulation, audio playback, effect callback or meteor renderer. The colossus now follows the same ownership rule through `StoneColossusEvent`; it still decides its own distance/visibility retirement. Cancelling an event releases its worker, GPU buffers, callbacks and terrain-query owner before the replacement starts.

## Content and controls

The shower loads the three supplied `lunar_meteorite_1.glb`, `lunar_meteorite_2.glb` and `lunar_meteorite_3.glb` from `ENDURANCE/Ressources/Model/Meteorite/Baked`. CPU parsing and validation run on one temporary worker, then the native renderer uploads their nine static meshes once. No procedural generator runs in Terrain.

| Inspector setting | Default | Meaning |
| --- | ---: | --- |
| Lunar meteor shower | enabled | Eligible for random selection and debug forcing |
| Meteor shower duration | 90 s | Emission duration, starting after loading |
| Meteor minimum / maximum size | 20 / 1000 m | Longest bounds dimension, independent of authoring scale |
| Meteor speed | 600 m/s | Per-fragment variation around this speed |
| Meteor spawn interval | 3 s | Waves of two to four simultaneous trajectory requests; 1.5× the previous rate |
| Meteor fire, smoke and impacts | enabled | Trails, explosions and distance-based camera shake |

These settings are captured when a shower starts. The inspector reports emission time, live rocks, pending rays, validated/refused paths, impact count and visible geometry batches. Missing files, invalid GLBs or shader failures appear as event errors and return to the scheduler's cooldown.

## Motion and ground contact

One seeded sky direction is shared by the whole shower. Positions, chosen model, size, initial orientation and angular velocity vary independently. Large fragments are rarer than small ones. The fixed pool holds at most 96 fragments, including embedded rocks; dense debug settings refuse excess work instead of allocating more objects or building a delayed spawn queue.

Each prospective flight is ray-tested against the already published terrain triangles. The nearest obstacle along the oblique path wins, including mountains before the nominal target. No terrain field is recomputed, no collider is requested, and no new chunk is loaded for the event. Invalid, stale or over-budget paths are discarded without inventing a ground height. Targets must still have resident support when impact occurs.

Motion is evaluated from absolute flight age, with double-precision world positions and bounded spin. The centre follows the sampled incoming ray all the way to its final anchor on the surface, leaving roughly half buried. First contact of the rotating bounds with the local ground plane is predicted once when the ray resolves; crossing it emits one impact and stops spin/fire. The centre keeps its incoming velocity during the brief penetration, then stops immediately at the anchor. There is no vertical settling interpolation or extra terrain sampling. The effect appears under the centre at first contact, projected onto that local ground plane, separately from the later anchor. This remains a bounds/local-plane approximation, not an exact mesh collision.

This is a visual flight/contact controller, not a rigid-body swept-volume solver. A single trajectory ray cannot prevent every lateral intersection of a 1000 m rotating fragment with a nearby cliff. It does not create terrain craters, player collision/damage or water-specific impacts. Audio uses the same validated first-contact event, independently of particle admission.

When emission ends, already launched fragments finish their flights. Embedded rocks then fade and sink over 12 seconds; smoke, blast clouds and audible impact tails finish their finite lifetimes before the event releases its slot. Missing cameras suppress new waves while time and cleanup continue. A frame crossing an impact ages previous effects first, so the new explosion is not immediately aged away.

## Spatial meteor audio

The event loads the supplied files from `ENDURANCE/Ressources/Sound/Event` only after a trigger. The seven buffers are shared by fixed voice pools. Decoding, mono conversion and flame-loop seam conditioning run on one temporary worker; positions, velocities, gain and playback commands run on the event thread. No per-meteor file load, terrain probe or audio decoding is added to the frame loop.

| Files | Playback |
| --- | --- |
| `flame_trow_asteroid_1.wav`, `flame_trow_asteroid_2.wav` | Alternate continuous flight loops; not restarted at each update; stop at first ground contact |
| `huge_explosion_asteroid.wav` | Size-scaled impact boom anchored at the contact point |
| `explosion_debris_short_0.wav`, `_1.wav`, `_2.wav` | Varied short impact detail, overlapping the boom |
| `gravat_asteroid.wav` | Closer rock/debris aftermath |

The authored impact balance includes a +6.02 dB (x2 PCM amplitude) boost to
`huge_explosion_asteroid.wav` and x1.2 (+1.58 dB) to the three short debris files.
Their peaks remain below full scale (0.752 for the boom, at most 0.916 for debris).
This boosts the actual samples rather than relying on an OpenAL source gain above
its default maximum, and preserves the existing ranges, loops and source budget.
`Tools/Audio/amplify_wav.py` is an offline PCM16 gain tool that preserves RIFF
metadata and refuses clipping; the committed files already contain this boost.

Sound is independent of the **Meteor fire, smoke and impacts** switch and render LOD. Missing sounds produce an audio diagnostic without cancelling the visual event. Cancellation releases voices before their buffers; a completed event releases its audio bank as well.

In **Terrain → World Events → Meteor audio settings apply live**, gains and ranges can be adjusted without restarting the shower:

| Setting | Default | Meaning |
| --- | ---: | --- |
| Meteor spatial audio | enabled | Enable/disable the event's audio owner |
| Meteor audio gain | 0.85 | Overall meteor SFX volume |
| Meteor flight / impact / rubble gain | 0.35 / 1.125 / 0.28 | Independent layer balance |
| Maximum flight sound range | 12,000 m | True silence boundary for the largest fragments |
| Maximum impact sound range | 24,000 m | Long-range impact boom boundary |
| Maximum rubble sound range | 4,000 m | Local debris boundary |
| Meteor Doppler velocity scale | 0.15 | Artistic velocity passed to OpenAL; zero disables Doppler |

Flight roar and the impact boom use 25% more source gain (+1.94 dB) than the
previous defaults. With overall volume 0.85, the loudest individual boom has
source gain 0.95625, below OpenAL's default maximum of 1, so this increase is
not clipped by that gain limit. Ranges, debris balance and source counts stay
unchanged. Existing scene-saved gains take precedence over these defaults.

Ranges are measured from each source centre and scale with fragment size: the smallest fragments use one third of the flight/impact range and one quarter of the rubble range; a 1000 m fragment uses the full configured range. The short explosion/debris layer uses 35% of the impact range, reserving the longest reach for the boom. Gain fades to zero at the boundary and inaudible voices stop. This is deliberately separate from `AL_MAX_DISTANCE`, which is an attenuation clamp rather than a reliable silence/culling distance. These sources use zero OpenAL rolloff to avoid applying attenuation twice or depending on the engine's global distance model.

Spatial positions are subtracted from the listener in double precision before conversion to listener-space floats. OpenAL receives source velocity relative to the listener's physical translation, in that same frame; camera rotation alone does not generate false velocity. The backend performs the Doppler pitch shift. Scaling and a bounded audio velocity keep the 600 m/s visual flight clear of OpenAL's sonic singularity, without changing meteor motion or global listener settings.

The fixed budget is **8 flight, 8 boom, 8 short-debris and 4 rubble voices**, at most 28 sources sharing 7 buffers. Audible flights are prioritised while retaining stable voice ownership. Existing impact tails can overlap without restarting each other; a saturated pool does not grow with the number of meteors.

## Presentation and budgets

The three models and their three LODs form **at most nine opaque instanced draws per main view**, with empty buckets skipped. Shadow layers have their own bounded, culled draws; the nine-call limit does not include shadow or transparent-effect passes. Scale-aware LOD hysteresis avoids boundary flicker. Positions are rebased against the shared precise camera origin in double before uploading float matrices. Cooling preserves authored vertex colours beneath a restrained hot crust.

Fire uses four crossed orange/red planes spaced by pi/4 around the flight direction, with bright white/orange heads. These planes no longer turn toward the camera. Flame animation runs twice as fast. Black smoke is left behind in world space, grows and drifts with the existing ambient wind. Trail smoke lives three times longer (9.72–27 seconds); a full pool refuses new knots rather than cutting a living cloud short. Impacts combine an expanding ground ring, rising dust/smoke, a brief flash and flying sparks. GPU shaders animate individual particles from compact emitter records; CPU work tracks only bounded emitter/cloud records. Soft intersections use the existing opaque depth and atmospheric medium.

| Work | Bound |
| --- | ---: |
| Meteor instances | 96 |
| Simultaneous spawn requests | 4 |
| Terrain sampler capacity | 8 rays, 256 ray/mesh pairs, 2 million triangle tests |
| Terrain result readback | At most 4 KiB, polled through a nonblocking fence |
| Visible fire-head budget | 48 |
| Smoke records | 1024 |
| Impact records | 16 |
| Transparent effect draws | At most 4 |

Terrain publication changes are validated against the meshes actually intersecting each ray. A replaced or newly inserted obstacle invalidates the result; unrelated chunk publication does not. The only terrain API addition is a read-only accessor for its existing resident vertex buffer. Meteor camera impulses have twice the previous intensity and duration, and three times the radius at a given size. The mixer preserves the colossus response through a default gain of one, while meteor gain two allows up to 3° / 5 cm combined offset. Its shared fixed pool holds 16 impulses and supports durations up to 24 seconds. Meteor sizes of 20–1000 m produce radii of 6.72–71.4 km and durations of 4.68–18.4 seconds, attenuated with distance. Transparent effects use 87,040 bytes of fixed record storage on the GPU; only live records are uploaded and drawn. More and longer-lived smoke increases active rendering work, so the fixed draw count is not a promise of unchanged GPU frame time.

## Validation

- `bash Tests/Meteorite/check_baked.sh`: all three supplied models, malformed inputs and cancellation.
- `bash Tests/Meteorite/check_motion.sh`: deterministic waves, spin, contacts, half-burial, limits and finite completion.
- `bash Tests/Meteorite/check_event.sh`: real event wrapper, real motion and real GLBs with narrow rendering/query service fixtures, including dormant behavior, loading, missing terrain/camera, cancellation and long frames.
- `python3 Tests/Meteorite/check_terrain.py [--fast-math]`: actual GPU nearest-hit queries, oblique obstacles, distant coordinates, stale publication, cancellation and budgets.
- `python3 Tests/Meteorite/check_renderer.py [--fast-math]`: actual instancing/shaders, nine buckets, a full 96-instance pool in one batch, culling, shadows, cleanup and equivalent rendering at distant coordinates.
- `python3 Tests/Meteorite/check_effects.py [--fast-math] [--capture-dir PATH]`: floating-literal portability guard (NVIDIA C1101), actual GPU effects, state restoration, depth, camera impulses and drainage, threefold smoke lifetime without eviction, a representative denser shower without dropped smoke, with native image captures.
- `bash Tests/Meteorite/check_audio.sh`: event audio ownership, shared loading, loops, overlap, distance, Doppler vectors, bounded pools, pause and missing-file handling.
- `python3 Tests/Meteorite/check_audio_openal.py`: native OpenAL Soft loopback checks for approaching/receding Doppler and distance behaviour.
- `bash Tests/Colossus/check_world_events.sh`: director and extracted colossus lifecycle regressions, including meteor audio JSON settings and live propagation.

Headless rendering uses Mesa. These checks do not replace a Windows game playtest or measure the frame cost on the target GPU.
