# Character CPU optimization

Reference: `4c7a34e04ee738096e362824d297c3edca14398e`. This pass keeps the
same FBX, authored clip timing, sprint contact warp, foot anchoring, head look,
8° sprint/reception lean, hair constraints, belt simulation and particle budgets.
No mesh, material, shader, simulation frequency or iteration count is reduced.

## Ownership and scheduling

The character already uses the physics scheduler for movement and a two-worker
pool for hair and belt simulation. This pass reduces the work performed by those
threads and by the render thread; it does not add another pool or an extra frame
of asynchronous animation latency. Animation/IK compose the current frame on the
render thread. OpenGL uploads and material changes remain on that thread.

Each hair job still captures its own immutable base-pose snapshot. The snapshot
is made before publishing the composed pose, because ordinary engine playback
can expose that same skeleton's pose by reference. Reusable render buffers and
cached body colliders are never shared with a running solver: cloth copies them
into its existing input snapshot. Stop/Start waits for outstanding jobs before
releasing solver/assets. Existing epoch invalidation and bounded snapshots stay
in place.

The hair translation unit now uses `-fno-fast-math -ffp-contract=off` on GCC/Clang,
with exceptions enabled and math errno disabled, while retaining normal release
optimization, native instructions and LTO. Cloth collision units already use
strict math. This avoids reassociation/FMA changes selecting a different side
of a contact after many hair substeps. It does not change any simulation setting.
The old fast-math build can follow a different hair phase; exact cached/uncached
comparisons use the same strict policy, with identical inputs in one executable.

## Work removed

- **FBX loading:** resolve ordered object-to-bone bindings once per import instead
  of repeating scene hierarchy searches for every animation. Retain duplicate
  binding order and per-clip curve/duration resolution. Curve keys use binary
  search; default transforms are read only when a property has no curve.

- **Authored animation:** do not copy the bind pose immediately before every
  component is overwritten; construct local TRS matrices directly. Contact
  analysis at bind samples only the feet and their ancestor chains, in the same
  parent-first order. Full runtime poses still evaluate all bones. Gait clocks,
  interpolation, transitions and event calculations are unchanged.
- **IK/additive pose:** skip only exact identity rotations. Cache disjoint spine
  branches and apply the combined torso correction once per affected bone,
  instead of traversing overlapping subtrees three times. Head, feet and all
  response smoothing retain their existing calculations.
- **Hair:** prepare collision contacts once per pose snapshot, then reuse the
  existing exact projection algorithm for every joint, pass and substep.
  Contact storage belongs to the worker-owned solver; the integration and
  matrix calculations retain their previous order.
- **Frame composition/belt envelope:** pass references between animation and IK
  and retain the composed-pose buffer. Resolve the ten body-capsule endpoint
  bindings at rig load; update only their world positions each frame. Missing
  bones still omit their capsules and an invalid pose cannot reuse stale output.

## Measurement scope

Measurements below use GCC 14.2 on an Intel Xeon Platinum 8573C in the development
host. They time CPU stages in isolation, not the entire game frame. Real-rig
benchmarks use the repository's 128-bone, 17-clip FBX; the body-collider benchmark
uses a synthetic 128-bone rig plus exact comparison with the previous algorithm.
Before/after use the same compiler options and inputs. Compilation and file
parsing are excluded from runtime-stage timings. These numbers do not predict
Windows/MSVC, GPU timing, terrain streaming performance or the player's FPS.

| CPU stage | Before | After | Scope |
| --- | ---: | ---: | --- |
| Animation import | 7,956.5 ms | 1,131.0 ms | Strict O2, median of three alternating pairs |
| Geometry + animation import | 9,236.3 ms | 2,528.4 ms | Same FBX, same runs; medians measured independently |
| Contact analysis / animation bind | 17.115 ms | 2.417 ms | Production release flags, five runs |
| Hair update, 60 Hz input | 288.43 µs | 209.99 µs | Previous fast Release → current strict Release, three paired runs |
| Hair update, 30 Hz input | 537.01 µs | 408.36 µs | Same fixed 120 Hz simulation, more catch-up substeps per update |
| IK idle | 8.49 µs | 4.27 µs | Strict O2, seven alternating pairs |
| IK moving slope | 9.27 µs | 5.24 µs | Same |
| IK sprint / landing | 8.36 / 8.43 µs | 5.27 / 5.28 µs | Same |
| IK combined lean + look | 9.64 µs | 6.92 µs | Same |
| Body capsule preparation | 1.453 µs | 0.073 µs | Synthetic rig, seven alternating pairs |

Hair therefore saves 27.2% CPU at 60 Hz input and 24.0% at 30 Hz input even
including the new strict FP policy. Allocations over the 3,224-frame sequence
fall from 7,799,362 / 12,996,227 to 16,121 (more than 99.7% fewer). Existing local
pose/capsule temporaries remain; no claim of completely allocation-free hair
updates is made.

Production release animation playback remains approximately unchanged: the
compiler already optimizes much of the matrix work. No general runtime animation
speedup is claimed. Its contact-analysis initialization is substantially faster.
The body-envelope gain is small in absolute frame time; its more useful property
is predictable work without name lookups or vector growth every frame.

Raw results and build/source fingerprints are in
[`Tests/Performance/results/2026-11-29-character`](../Tests/Performance/results/2026-11-29-character).

## Correctness and integration

- Imported names, durations, curves and every sampled pose match byte for byte:
  412,288 bone poses with strict O2; 412,672 with production fast-math/LTO, both
  before and after. The three additional frames under fast math predate this
  pass; no source-rate resampling policy was changed.
- Animation replay matches byte for byte across 57,600 frames in three compiler
  configurations, including every matrix, diagnostic, contact and footstep event.
- Under the same strict policy, cached and uncached hair reproduce all 6,448
  poses / 825,344 bone matrices exactly, including substep counts and length
  errors, with production optimization/LTO enabled. Switching from the previous
  fast policy can change the phase of constrained hair motion: a long clip-
  concatenation stress run reaches a 9.17 cm tip difference / 76° direction
  difference on one hair bone. This is not a bit-identical replay of the old
  fast-math solver. The full solver, contact geometry, angular limits, timing,
  and attachment rules are retained; maximum length error remains below 1e-7 m.
- IK preserves contacts, planted states, anchor identities and footfall counts.
  Reassociated spine transforms differ by at most 5.96e-7 in world matrix
  components; the source-space maximum is 4.58e-5. No lean/IK threshold is widened.
- The full Debug engine build succeeds. The isolated engine fixture verifies
  all 15 meshes, 53 simulated hair bones, 201 belt particles, explicit-pose
  ownership, automatic animation resumption, renderer publication and Stop/Start.
  Cloth async tests cover the shared pool, snapshots, pauses, teleports,
  overload/coalescing, allocation failure and worker shutdown. These integration
  checks use Mesa llvmpipe; no target-GPU performance claim is made.
- The final real-Bullet steering scenario passes 40 m/s running, turns, airborne
  steering, a roughly 20 m jump, immediate gait resumption on landing, belt/hair
  publication and restart. Its numeric summary is `engine-steering.json` in the
  results folder.
- One stale import-test assertion expected 23 frames for `Dive_Down_and_Land_1`.
  The current FBX has frames 0–44 at 60 fps; baseline and optimized importers both
  produce 45. The assertion now reflects this asset.

Known pre-existing failure: `Tests/run-character-cloth-presentation.sh` directly
simulates legacy dress cloth in world space. It rejects the same 60 Hz running
frames before and after (489/900 fresh accepted, 470/900 one-frame delayed) and
exits with `Fresh running garment repeatedly failed presentation coherence`.
The current game already skins the dress and simulates only the belt in actor
space. This pass does not change that unused dress fixture or loosen its checks.

## Reproduction

Run from the repository root with the bundled dependencies and a C++17 compiler.
The reference commit must be available in Git history. Benchmarks compile small
CPU-only programs; they do not require an OpenGL context or the whole editor.

```sh
# All imported clip names, timing, curves and sampled poses must match exactly.
python3 Tests/benchmark-character-import.py --baseline-ref 4c7a34e --runs 3

# Production flags: correctness comparison, not a second timing claim.
python3 Tests/benchmark-character-import.py --baseline-ref 4c7a34e --release --runs 1

# Cached belt-envelope outputs must match exactly, including partial/rebound rigs.
bash Tests/run-character-body-colliders.sh

# Real-rig IK/additive pose; paired baseline/current run and numerical comparison.
bash Tests/benchmark-character-locomotion-pose.sh
ENDURANCE_IK_FAST_MATH=1 bash Tests/benchmark-character-locomotion-pose.sh

# Authored animation under production release compiler options.
ENDURANCE_ANIMATION_BENCHMARK_RELEASE=1 bash Tests/run-character-animation-benchmark.sh --baseline-ref 4c7a34e
ENDURANCE_ANIMATION_BENCHMARK_RELEASE=1 bash Tests/run-character-animation-benchmark.sh

# Hair: compare both solvers in one executable, sharing identical inputs.
bash Tests/run-character-pose-benchmark.sh --compare-ref 4c7a34e
ENDURANCE_POSE_BENCH_CXXFLAGS='-O3 -march=native -ffast-math -flto -fno-plt' \
  bash Tests/run-character-pose-benchmark.sh --compare-ref 4c7a34e

# Actual previous fast policy vs new strict policy: timings and constraints.
# Hair phases may differ here; the equal-policy comparison above checks exactness.
ENDURANCE_POSE_BENCH_REFERENCE_FAST=1 \
  ENDURANCE_POSE_BENCH_CXXFLAGS='-O3 -march=native -ffast-math -flto -fno-plt' \
  bash Tests/run-character-pose-benchmark.sh --compare-ref 4c7a34e
```

The tests retain full source-rate clips. They do not substitute simplified
skeletons for the hair/animation/IK benchmarks. Capsule caching has a separate
small differential fixture so missing bones, rebinding, nontrivial actor
transforms, scale and invalid poses remain covered.
