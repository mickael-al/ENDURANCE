# Character movement audio

The character uses the existing `AudioManager` / OpenAL SFX bus. The music bus,
music selection and music volume are unchanged. Footsteps remain restrained;
short vocal accents have a dedicated gain boost for third-person audibility.
Final artistic balance still needs an in-game listening pass on the target device.

## Recordings and triggers

`EnduranceCharacterAudioCatalog.cpp` selects recordings from
`ENDURANCE/Ressources/Sound/Effect/Footsteps_Essentials_NOX_SOUND`.
Each surface has up to six walking/running variants and two takeoff, landing
and friction variants. The catalogue contains 211 unique selected files,
including six short jump/landing takes by **female performer V2**. It excludes
combat, pain, dialogue and cold vocalizations. The duplicate Iceland footsteps
inside the footstep pack are not another bank to load.

The authoritative 26 biome IDs map to dirt, grass, leaf litter, mud, gravel,
rock, sand or snow. Coastal biomes do not imply that the feet are in water:
Marine uses sand and Mangrove uses mud. Metal, wood, tile and water banks are
available for future explicit surface/material queries but are not guessed
from an outdoor biome. Harder/louder surfaces and stronger voice takes receive
conservative attenuation, not automatic amplification of quiet recordings.

Walking/running uses the same authored contact events and existing validated
terrain probes as dust, without another raycast. Dust can be disabled while
sound remains enabled. No footsteps are played while airborne, on a raised
swing foot or while collision streaming is waiting. The audio currently shares
the terrain provenance requirement of those contact probes; sounds for walking
on arbitrary rigid objects will need an explicit surface policy.

Takeoff and landing use the physics sequence counters. Small support flickers
do not produce a heavy landing. Voice cooldown is 2.4 simulation seconds;
strong landings may trigger a voice, while small drops remain quiet. Footstep
sequences are consumed once; missing audio is skipped instead of played late.
Pause and teleport reset paths cannot replay old events. The cooldown follows
physics time so low rendering framerates do not suppress a genuine reception.

Sliding brakes add bounded friction accents. Grass has a dedicated movement
texture. Other surfaces reuse softened, lower-pitched short recordings; these
are a restrained substitute for purpose-recorded sustained scrape loops.

## Spatialization and jade coloration

Impacts stay at their world contact. A voice follows the animated head.
The OpenAL listener follows the current displayed camera (position and
orientation), including orbit and zoom. Relative ambient/music sources keep
their existing behavior. No synthetic high-speed Doppler velocity is supplied.

The six selected voices receive a **12% short resonance mix**, prepared once
after WAV decoding, before the device lock. Three damped, non-harmonic bands
color the voice while retaining 88% direct signal. There is no extra playback
source, runtime convolution or per-frame DSP. Originals on disk are unchanged.
All ordinary buffers keep the default zero mix, which preserves PCM exactly.

## Loading and limits

- One asynchronous metadata scan; no directory traversal or WAV decoding on a
  foot impact. Only selected WAV headers are inspected.
- Core current-surface contacts and a small dirt fallback are requested first,
  then extra variants and the six voices. At most two requests per frame.
- Silent asynchronous preload through the existing audio worker. `playReady`
  never waits, queues an impact for later or starts a paused event.
- At most **40 resident/reserved clips and 8 MiB of decoded PCM reservations**
  for character audio, with six simultaneous impacts and one voice maximum.
  This budget excludes temporary decode buffers and audio-driver overhead.
- A biome switch retires old banks after their audible contacts finish and
  cancels obsolete loads. It does not accumulate all visited biomes.
- A stable bank performs no path/residency comparisons. Ready state is cached;
  only active sounds are polled. Gain updates are sent only when it changes.
- Worker-owned `AudioManager` sources opt out of the main-thread scene-object
  registry. Ordinary explicitly created scene sources retain their default
  registration. This avoids races and editor-list churn during asynchronous
  bank changes.

The complete selected metadata catalogue would represent 9,885,568 bytes of
PCM if loaded together; it is deliberately not loaded together. The largest
single surface bank is 1,092,972 bytes before shared fallback/voice clips.
Each currently mapped terrain surface has six walk and six run takes, so six
same-surface footsteps can overlap without restarting an active recording.
`FootstepVariantLimit` shares the bank selection/loading and impact overlap
limit. The existing impact cooldowns, contact filtering and voice settings
are unchanged. The reserved water bank currently has only five run takes.

## Ambience

The existing ambience director adds a quiet calm/forest wind layer to insect
and forest beds. Wind beds already containing wind are not doubled. Strong
weather reduces the quiet layer. Birds from the new `Sample_A_Sound_Effect`
meadow loop fade with the existing sun daylight value and are restricted to
Meadow. The new rain-on-leaves recording is reserved for wooded biomes.

New recordings are explicit paths with old-asset fallbacks. Campfire, cave and
waterfall recordings are not globally activated without a matching source.
Ambience keeps a fixed pool of seven voices including crossfades, decodes only
the current biome/weather and releases finished outgoing buffers.

## Tuning

The character inspector's **Character sound** section exposes the enabled
toggle, master character gain, footsteps and voice levels, current surface,
ready/resident clip counts and estimated PCM residency. The same values are
serialized as `characterAudio`, `soundEffectRoot`, `characterVolume`,
`footstepVolume` and `characterVoiceVolume`.

Defaults are `0.70 * 0.45` for footsteps before per-event/recording gain.
Voices use `0.70 * min(1, 4 * 0.35 * strength * takeGain)`: a voice-only boost
of up to four times (about +12 dB), with the normalized gain ceiling preserved.
This also applies to existing scenes; the saved voice slider, spatial distances,
jade coloration and footstep volumes/cadence are unchanged. Surface mapping,
recording choice and attenuation are in `EnduranceCharacterAudioCatalog.cpp`;
loading limits, cooldowns and coloration mix are in `EnduranceCharacterAudio`.
`EnduranceMusicComponent::ambienceWindVolume` controls the additional wind
independently; its default is `0.70` before the quiet per-biome gain.

## Verification

```sh
bash Tests/run-character-audio-catalog.sh
bash Tests/run-character-audio-playback.sh
bash Tests/run-character-voice-pcm.sh
bash Tests/run-audio-manager-lifecycle.sh
bash Tests/run-ambience.sh
bash Tests/run-music-playback.sh
bash Tests/Character/run_footstep_contacts.sh
python3 Tests/Character/run_audio_smoke.py --help
```

The unit fixtures cover malformed WAVs, selective loading and memory limits,
contact validity, duplicate events, braking, jump/landing, positions, pause,
teleport and canceled decoding. The engine smoke uses the real character,
animation, physics and OpenAL with a null output driver; it verifies playback
and listener state, not the subjective sound heard by a player.

The playback regression also verifies six simultaneous footsteps from the
same surface, saturation and reuse after the sounds finish.

Recorded engine run before the six-source tuning: 130 frames, five steps on sand then five on snow,
13 total impacts, two jump/landing vocalizations, 128 camera-listener checks,
and no OpenAL errors. Dust was disabled. The observed maximum was 22 clips,
883,110 bytes of decoded PCM (0.84 MiB) and three simultaneous sources.
Disabling character audio released the bank. This verifies bounded residency,
not an FPS gain. Results: `Tests/Character/audio-validation.json`.

```sh
python3 Tests/Character/run_audio_smoke.py \
  --build-dir /path/to/build --output /path/to/results --xvfb /path/to/Xvfb
```
