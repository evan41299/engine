# Future: retro synth, voice and a mini DAW

Parked on purpose (2027-01-01). Research done, nothing built yet beyond the audio base (AudioEngine,
`audio.*` in scripts, QOA, `tools/gen_demo_sounds.py`). Pick it up from here.

## Goals
- A retro synth for effects and instruments, and a formant voice that talks and sings, both reusable
  as many voices (a voice is a patch, not an engine).
- A mini DAW that makes songs from the same instruments; live (real-time) or baked to a clip.
- Players make music with controllers, in game, through Interactables (stations, instrument props,
  jukeboxes), alone or in co-op.

## Decisions so far
- **Instrument = patch file** (`.sfx.json`-style) naming one of three engines: effect synth
  (oscillators, noise, envelopes, filter: sfxr-like), formant voice, or a sample (QOA).
- **Voice: our own formant synth** (Klatt-style: 3 formant filters, buzz + noise sources, ~50
  phoneme targets, glides). No third-party voice: SAM's C port is reverse-engineered commercial code
  (rights unclear, SoftVoice); Flite is BSD but sounds modern, not retro. Phoneme input first
  ("HEH4LOW"); text -> phonemes rules later (the hard part). Voice presets: pitch, formant shift,
  speed, breathiness, robotness, vibrato. Notes can carry lyrics: the voice sings them at the note's pitch.
- **One render graph, two outputs.** The song player + synths run as a custom miniaudio node
  (ma_node_vtable) in the engine's graph, sample-accurate (events placed at sample offsets inside a
  buffer, fed from the game thread by a lock-free queue). Baking runs the same graph through
  `AudioEngine::Output::Offline` + `render()` and writes QOA/WAV. Deterministic synths (seeded
  noise, no wall clock) so baked == live. Games can ship baked songs; live for jams.
- **Reuse the Sequencer** (`engine/scene/Sequence.hpp`): float tracks = automation lanes,
  `ClipSection` = audio clip regions, the editor timeline (swap the fps grid for bars/beats).
  New: a note track type (pitch, start, length, velocity, instrument, lyric), time in beats with a
  tempo map, and the audio-thread player (the game-frame Sequencer is too coarse for drums).
  A song can be a track inside a cutscene sequence.
- **Controllers: tracker, not piano roll** in game (LSDJ's song -> chain -> phrase tree; PICO-8's
  32-step patterns x 4 channels). Plus a **jam mode**: face buttons/triggers play scale-locked notes,
  stick bends pitch / sweeps the filter, recording quantizes into a looping pattern.
  The editor panel can add a mouse piano roll over the same data.
- **Co-op jams** send note events (bytes), never audio; quantize to the beat to hide latency; one
  channel per player.
- Cost estimate (unmeasured): a retro voice ~tens of ns a sample; 16-32 voices well under 1 ms per
  audio buffer.

## Build order
1. Synth core + patches (effects/instruments; live + baked).
2. Formant voice + presets, `audio.say(text, thing, voice)` / `audio.sing`.
3. Song model + audio-thread player + bake + song track in Sequences.
4. Editor panel (Sequencer timeline + piano roll).
5. In-game tracker UI + jam mode + Interactables (needs the game HUD, not ImGui: the biggest chunk).
6. Co-op jam.

## Open questions (ask before building)
1. Mainly for players in shipped games, or devs in the editor (players only jam)?
2. Fixed retro channel count (e.g. 8, LSDJ-style constraints) or open-ended tracks?
3. In-game music tool: engine feature on by default, or opt-in per game?
4. Samples as instruments too, or pure synth + voice for the retro identity?
