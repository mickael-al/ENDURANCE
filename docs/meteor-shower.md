# Lunar meteor shower event

Native effect previews on a neutral test background (without terrain or post-processing):

![Moving fire and black smoke](images/lunar-meteor-flight.png)

![Impact dust ring and rising plume](images/lunar-meteor-impact.png)

In **Terrain → World Events**, press **Force meteor shower now (debug)** to test immediately. Automatic selection chooses between the enabled colossus and lunar shower with equal weights, on the existing seeded 240–360 second cadence. Only one event owns the scene slot at a time. Disabling automatic selection pauses the scheduler, not an already running event's lifetime.

The director constructs only the selected actor. Before a trigger there is no meteor model loading, terrain sampling, simulation, effect callback or meteor renderer. The colossus now follows the same ownership rule through `StoneColossusEvent`; it still decides its own distance/visibility retirement. Cancelling an event releases its worker, GPU buffers, callbacks and terrain-query owner before the replacement starts.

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

This is a visual flight/contact controller, not a rigid-body swept-volume solver. A single trajectory ray cannot prevent every lateral intersection of a 1000 m rotating fragment with a nearby cliff. It does not create terrain craters, player collision/damage or water-specific impacts. Audio is left for the next pass.

When emission ends, already launched fragments finish their flights. Embedded rocks then fade and sink over 12 seconds; smoke and blast clouds finish their finite lifetimes before the event releases its slot. Missing cameras suppress new waves while time and cleanup continue. A frame crossing an impact ages previous effects first, so the new explosion is not immediately aged away.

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
- `bash Tests/Colossus/check_world_events.sh`: director and extracted colossus lifecycle regressions.

Headless rendering uses Mesa. These checks do not replace a Windows game playtest or measure the frame cost on the target GPU.
