# Audio

This is the design for the audio subsystem, and a description of the part built so far. It says what the subsystem will do, how it is divided, and why, so that it can be built in steps (see [Build order](#build-order)) without each step deciding the shape of the next. The first two steps are built: playback, where clips are compiled from sound files and emitters play them through the engine's mixer, and spatial audio, where a listener hears emitters attenuated, panned and doppler-shifted by where they are, and voices out of earshot or past the limit go virtual or are stolen. Everything else here is still the plan, and will change as it is built; this document should change with it, and become a description of the code rather than a plan.

Audio plays sounds for a scene: an ambience looping in a room, footsteps, impacts, music. Sounds come from **emitters**, components on entities, and are heard by a **listener**, usually on the camera. An emitter plays a **clip** (a sound file, compiled into an asset) or a **sound graph** (an asset that decides what to play: a random footstep from a set, an engine whose pitch follows its speed), in the same way that an Animator plays an animation clip or an animation graph.

The code will be in `src/Pikzel/Audio/`, which knows nothing of scenes, and `Scene/AudioSystem.h`, which reads a scene's emitters and listener and drives it, as `AnimationSystem` does for `Animation/`.

## Why miniaudio

[miniaudio](https://miniaud.io) is a single C header with no dependencies, in the public domain, with output backends for every platform the engine is likely to run on (WASAPI, CoreAudio, ALSA, PulseAudio, and a null backend that plays nothing). Beside playback it has decoders (WAV, FLAC, MP3, and Vorbis through stb_vorbis), sample rate converters and filters, each usable on its own.

The alternatives:

- **FMOD and Wwise** are what most commercial games use, and are excellent, but proprietary, and they are complete audio engines with authoring tools of their own: they would replace the subsystem rather than support it, and hide everything this codebase sets out to show.
- **OpenAL Soft** has good spatialisation, but is LGPL and has OpenAL's dated, state-machine API, and still leaves decoding and assets to the engine.
- **SoLoud** is a capable engine of the same size, but barely maintained.
- **SDL's audio** only opens a device.

[Steam Audio](https://valvesoftware.github.io/steam-audio/) is not an alternative but a possible addition later, for HRTF spatialisation, occlusion and reverb (see [Not yet](#not-yet)). It processes buffers, and fits beside miniaudio.

## miniaudio's device, not its engine

miniaudio has two levels. The **high level**, `ma_engine`, is a small game audio engine: sounds loaded by its resource manager, mixed through its node graph (`ma_node_graph`), spatialised by its spatialiser, grouped into sound groups. The **low level** is the pieces it is built from: a device (`ma_device`) that calls a function whenever the platform wants more samples, decoders, resamplers, filters.

The engine uses the low level, and writes the mixer itself. `ma_engine` would bring:

- **A second node graph.** Sound graphs are built on the engine's own node graph framework (see [NodeGraph.md](NodeGraph.md)), compiled into a runtime form of their own. Translating them into `ma_node_graph` nodes would bind their design to miniaudio's node model, and keeping both would mean two graph systems to learn.
- **A second asset system.** Its resource manager loads files by path through its own file system layer, decodes them on job threads of its own, and caches them by name. The engine already has asset ids, an asset compiler and background loading (see [AssetSystem.md](AssetSystem.md)), and audio assets should be like the rest.
- **The interesting parts, hidden.** Mixing, voice management, attenuation, panning and doppler are the core of a game audio system, and none of them is large. Written in the engine, they can be read, tested and changed; inside `ma_engine`, they are a black box.

From miniaudio the engine takes `ma_device` for output, `ma_decoder` in the asset compiler and for streaming, `ma_resampler` for pitch and sample rate conversion, and its biquad filters. That is most of the code that is tedious, platform-specific or easy to get subtly wrong, and none of the code that is the subject.

## Structure

```
 game thread                                   audio thread (the device's callback)
 ───────────                                   ────────────────────────────────────
 AudioSystem ──── commands (lock-free queue) ───▶ Mixer
   reads AudioEmitter, AudioListener               voices ─▶ buses ─▶ master ─▶ device
   spatialises: gain, pan, pitch per emitter       ramps parameters, pans, virtualises
   instantiates sound graphs
   ◀── notifications (lock-free queue) ─────────   reports voices finished
```

- **`Mixer`** (in `Audio/`) owns a fixed pool of voices and the buses, and fills a buffer when asked: `Render(std::span<float> output)`. It knows nothing of devices, so tests render it directly, and a headless run needs no device at all (see [Headless and tests](#headless-and-tests)).
- **`AudioDevice`** (in `Audio/`) owns the `ma_device`, and its callback calls `Mixer::Render`. It is the only part that talks to the platform, and the only one that is optional.
- **`AudioSystem`** (in `Scene/`) is the bridge to scenes: each frame it reads emitters and the listener, works out each emitter's gain, pan and pitch, turns gameplay's requests into commands, and hands them to the mixer.
- **`Spatialisation.h`** (in `Audio/`) is the arithmetic of spatial audio, as plain functions of positions and velocities: attenuation, pan, doppler and velocity estimation. The system calls it, and tests call it directly.

The mixer works in 32-bit float, at a fixed internal rate (48 kHz), in stereo to begin with. Clips at other rates are converted when compiled, so the audio thread resamples only for pitch.

## The audio thread

The device calls the mixer from a thread the platform owns, every few milliseconds, and the output must be ready in time: a late buffer is an audible click. So the code on that thread follows the rules of real-time audio:

- **No allocation and no freeing.** The heap's locks can wait on other threads. Voices, their DSP state and every queue are allocated up front.
- **No locks**, for the same reason, and no waiting on anything: no file I/O, no logging that might block.
- **Bounded work.** The number of voices mixed is capped (see [Voices](#voices)).

The game thread talks to it through two **lock-free single-producer single-consumer queues**: commands one way (start a voice, stop one, set its gain, pan and pitch, pause it), notifications the other (a voice finished, a stream ran dry). Each side owns its end, and nothing else is shared. The one other thing they share is the level each bus has reached, for meters, as atomics. A single producer and consumer is the simplest lock-free queue there is, a ring buffer with two atomic indices, and is all this needs.

**Asset lifetimes.** A voice reads a clip's samples on the audio thread, which must not be the one to free them. So the mixer itself holds each playing clip's `shared_ptr`, on the game thread, and lets it go only once the audio thread has reported the voice finished (`Mixer::CollectFinishedVoices`); the audio thread sees a plain pointer. The `AudioSystem` hands the mixer a `shared_ptr` that owns a copy of the clip's asset handle and points at the samples inside it (`shared_ptr`'s aliasing constructor), so the mixer keeps the asset loaded without knowing what an asset is. Because the mixer, not the world, holds the clips, a world can stop or be destroyed while its last sounds fade out.

**Recompiled clips.** When a sound's file changes while the editor is playing, every voice started after it is recompiled plays the new version (`AudioSystem::InvalidateAssets`). A voice already playing goes on with the old one to its end: its position means nothing in the new samples, and most sounds are over in a moment. A loop has no end, so an emitter's loop is started again from the beginning with the new version. The old one plays until the new one has loaded, so there is no gap, and carries on if the new one cannot be loaded.

**Parameters are ramped.** Values from the game thread arrive once a frame, and the audio thread renders in blocks between. A gain or pan that jumped at a block's start would click ("zipper noise"), so each one moves linearly from its old value to its new across the block: the gain, and the pan's left and right channel gains. Pitch is not ramped, as a change of playback rate leaves the waveform continuous and cannot click.

## In the scene

### Emitters

The component as planned. Built so far: `Clip`, `Volume`, `Pitch`, `IsLooping`, `IsPlayingOnStart`, and the spatial fields `IsSpatial`, `MinDistance`, `MaxDistance`, `DopplerFactor`, `Bus` and `Priority` (`Scene/Components/AudioEmitter.h`).

```cpp
struct AudioEmitter {
   // A sound graph to play. Null to play Clip instead.
   AssetId Graph;
   // A clip to play when there is no Graph.
   AssetId Clip;
   float Volume = 1.0f;
   // A rate multiplier: 2 is an octave up, and twice as fast.
   float Pitch = 1.0f;
   bool IsLooping = false;
   bool IsPlayingOnStart = true;
   // Positioned in the world, and attenuated, panned and doppler-shifted by where it is relative
   // to the listener. Off for music and interface sounds.
   bool IsSpatial = true;
   float MinDistance = 1.0f;   // full volume within this distance
   float MaxDistance = 50.0f;  // silent beyond it
   // Scales the doppler shift: 0 for none, 1 for what physics says.
   float DopplerFactor = 1.0f;
   AudioBus Bus = AudioBus::Effects;
   // Higher-priority voices are kept when there are too many (see Voices).
   uint32_t Priority = 0;
   // Graph inputs by name, saved, as on Animator.
   std::map<std::string, float> Inputs;
   std::map<std::string, AssetId> ClipInputs;
};
```

As on the Animator, a graph takes precedence over a clip, and a clip is there for the common case where a graph would be ceremony: a prop's hum, a looping ambience.

The difference from the Animator is **overlap**. An Animator produces one pose; an emitter often needs several sounds at once, as footsteps, gunshots and impacts outlast the gap between them. So playing is not a state of the emitter but an action on it:

- **`Play`** starts a new voice of the emitter's sound (its graph, or its clip). Voices of the same emitter overlap. `IsPlayingOnStart` plays once when play starts, which with `IsLooping` is an ambience.
- **`PlayOneShot(sound, volume, pitch)`** starts a voice of any other clip or graph from the emitter, with its position, distances and bus, and a volume and pitch of its own that multiply the emitter's, for that voice only. This is how one character's emitter plays footsteps, breaths and a weapon without an emitter for each, each step a different clip at a slightly different pitch. A one-shot never loops. Built so far for clips (`AudioSystem::PlayOneShot`); the first one-shot of a clip that has not loaded yet waits for it, a frame or two.
- **`Stop`** stops the emitter's voices, with a short fade so that they do not click.

Each voice follows its emitter: an emitter that moves takes its sounds with it, and a removed emitter stops them. A sound that should stay where it started (an explosion where a projectile was) plays from an emitter left there, or from `PlayOneShotAt(sound, position)`, which needs no entity.

### The listener

`AudioListener` (`Scene/Components/AudioListener.h`) goes on the entity that hears, usually the camera. There is one active listener; if a scene has several, the one on the active camera's entity (see `CameraSystem`), or else the first found (`AudioSystem::FindListener`). Without one, spatial sounds are heard from the origin, facing down -Z: the system logs a warning when the first spatial voice starts, and the editor warns above a spatial emitter's fields.

The listener has one field, `Volume`, applied to everything the world plays, to fade a scene out and in without touching every emitter. (It needs a field in any case: EnTT stores a component with no data as a tag, which cannot be fetched or edited as the others are.) Volumes per kind of sound are the [buses'](#buses) job.

### Events reach audio through gameplay

Animation events do not go to audio. They go to scripts, which decide what they mean (see [Scripting.md](Scripting.md#animation-events)): a footstep's sound depends on the ground under the foot, which only a physics query can say, and on whether the character is sneaking. A script on the character handles `OnAnimationEvent`, casts down from the foot, and plays a sound on the character's emitter, setting the graph's `Surface` input or choosing the clip itself. Audio knows nothing of animation, and animation nothing of audio.

A component that plays a sound for an event by name, so that every character does not need a footstep script, may come later. As Scripting.md says, it would be a gameplay system between the two, not part of either.

### In the frame

`AudioSystem::Update` runs after the world's last step, once world transforms are final (see [Scene.md](Scene.md#the-world-running-a-scene)), so that each sound plays from where its entity is drawn. It finds the listener, measures its velocity and each playing emitter's, works out each emitter's gain, pan and pitch (see [Spatial audio](#spatial-audio)), and sends them to the emitter's voices when they change, with the frame's other commands. A voice starts with its emitter's parameters as they are, so a distant sound does not begin at full volume and ramp down.

- **Paused**, the world pauses every voice but those on the Interface bus, and resumes them after. Interface sounds play on. (A game that pauses itself with a time scale of 0 is still running, so its sounds play on too; it can mute or lower the buses it wants quiet.)
- **Time scale** does not change pitch by default: slow motion with everything an octave down is a choice, not a consequence. A bus that opts in to it is a possible addition. Velocities for doppler are measured in the world's scaled time, so slow motion does not change doppler shifts either: a car passing at 30 m/s of game time sounds the same at any time scale.
- **Previewing** in the editor (a world that is not simulating) plays nothing: there is no gameplay to play anything. Sounds are auditioned in their own editors (see [Editor](#editor)).

## Sound graphs

A sound graph is an asset that decides what a voice plays. It is built on the node graph framework, as animation graphs are, with a compiler of its own (see [NodeGraph.md](NodeGraph.md#compiling)), and edited in the same editor.

There are two kinds of sound graph in other engines:

- **Logic graphs**, as in FMOD's events and Wwise's containers, arrange recorded sounds: pick one of several at random, play a sequence, switch on a game parameter, layer sounds, cross-fade between them as a parameter changes. Their nodes make decisions, and the signal is mostly a clip playing through gains and filters.
- **DSP graphs**, as in Unreal's MetaSounds, process the signal sample by sample: oscillators, envelopes, filters, delays, mixed in a graph. They can synthesise sound from nothing.

Pikzel's are **logic graphs**, with a few nodes that process the signal. Most of what games need from sound design (variation, response to gameplay) is arranging recordings, and a logic graph does it with a fraction of the machinery; a DSP graph is more general but needs a compiled, per-sample evaluator to be fast enough. Signal-processing nodes can be added to a logic graph later, so the choice does not close the door.

### Nodes

- **Clip**: plays a clip, from a slot or a clip input.
- **Random**: plays one of its inputs, by weight, and can avoid repeating the last one (the second footstep in a row should not be the first one again).
- **Sequence**: plays its inputs in turn, one per voice.
- **Switch**: plays the input that a graph input selects (a `Surface` of 0 for stone, 1 for grass).
- **Layer**: plays all of its inputs together.
- **Blend**: cross-fades between its inputs by a float input, continuously (an engine's idle, low and high loops by `Speed`).
- **Gain**, **Pitch** and **Filter** (low and high pass): process their input, by a value or a graph input, with optional random ranges (a pitch of 0.95 to 1.05 makes ten footsteps sound like twenty).
- **Delay**: starts its input later.

A graph's inputs are the same kinds as an animation graph's: floats, bools and clips, set on the emitter by name.

### Decisions on the game thread, signal on the audio thread

Some of a graph's work is a decision made once, when a voice starts: which footstep, which surface. The rest follows values that change while it plays: a blend's position, a gain on an input. The split follows from that:

- **When a voice starts**, the game thread walks the graph from its output and makes every decision: `Random` picks, `Sequence` advances, `Switch` reads its input, random ranges are rolled. The result is a small tree of clips with the gains, pitches, filters and blends between them, the **voice's program**, which goes to the audio thread in the start command.
- **While it plays**, the audio thread runs the program each block, reading the emitter's graph inputs as they arrive.

So everything that might allocate, or needs per-emitter memory (a sequence's position, the last random pick), runs on the game thread, and the audio thread runs a flat, preallocated program, as [NodeGraph.md](NodeGraph.md#node-types) says it must. The decisions are also deterministic given a seed, which tests need. The cost is that a decision cannot change once its voice has started: a footstep that starts on stone stays on stone. That is almost always what is wanted, and a looping sound that must follow a parameter uses a `Blend` instead, which follows it continuously.

## Voices

A voice is one playing sound: its program, its clips' read positions, its filter states and its spatialisation. The mixer allows 64 to play at once (`Mixer::MaxVoices`). When more are asked for than there are:

- **Inaudible voices go virtual.** A voice whose gain is below -80 dB (`Mixer::InaudibleGain`), as one beyond its `MaxDistance` is, or on a muted bus, is not mixed, but its position moves on with time. When it comes back into range it carries on from where it would be, rather than restarting or resuming where it fell silent. A virtual voice costs a few additions a block, so a scene can have many distant loops and pay only for those within earshot. The mixer decides this itself, from the gain it is given, so a voice at a `Volume` of zero is virtual too.
- **Past the limit, a voice is stolen.** Voices are ranked by priority, then by the gain they were last given (which for a spatial voice includes its attenuation, so the first to go is one out of earshot), and among equals the oldest goes. A new voice takes the place of the lowest-ranked voice if it ranks at least as high, so of two footsteps at once the newer is heard; one that ranks below every voice playing is not played. The stolen voice fades out over 10 ms rather than stopping dead.

A stolen voice keeps its slot while it fades, until its end has been collected on the game thread, so the mixer has twice as many slots as voices (`Mixer::SlotCount`): the spare ones hold voices fading out. Only if more voices are stopped in one frame than there are spares does a start fail.

The ranking is on the game thread's side of the mixer, which knows every voice's priority and last gain, rather than in `AudioSystem`, so it covers every voice, including those the editor plays to audition a sound.

The design also allowed for a budget of voices mixed smaller than the pool, with the lowest-ranked of the rest made virtual. That is not built: the pool's limit already bounds the audio thread's work, and inaudible voices are already virtual. If profiling shows the mixing of audible voices to be too costly, ranking can make the excess virtual in the same way.

## Spatial audio

For each spatial emitter, each frame, `AudioSystem` works out from the emitter's and listener's world transforms and velocities a gain, a pan and a pitch, using the functions in `Audio/Spatialisation.h`, and sends them to the emitter's voices, which share them. The design first had the mixer do this each block, from transforms sent to it. Doing it on the game thread instead keeps the audio thread to mixing: the transforms belong to the game thread, once a frame is often enough when the mixer ramps gain and pan across each block, and the arithmetic can be tested without rendering a sample.

- **Attenuation**: full volume within `MinDistance`, falling to silence at `MaxDistance`. Sound from a point falls with the inverse of distance, `min / d`, but that never reaches zero, so a voice could never go virtual. The curve is shifted down by its value at the maximum and scaled back to 1 at the minimum:

  ```
  gain = (min / d - min / max) / (1 - min / max)
  ```

  which keeps the inverse law's shape (steep near the source, a long quiet tail) and reaches zero at `MaxDistance`. Other engines offer linear and logarithmic curves, and curves drawn by hand; one that behaves as sound does is enough until a game needs another.
- **Panning**: the direction to the emitter, as a unit vector, dotted with the listener's right (+X) axis, which is the sine of its angle from straight ahead: -1 hard left, 1 hard right, 0 ahead, behind or above. The mixer turns a pan into left and right gains by an equal-power law, the cosine and sine of an angle from 0 to a quarter turn, which keeps loudness steady as a sound moves across, where a linear pan dips by 3 dB in the middle. The gains are scaled by √2 so that the centre is unity in both channels: an unpanned voice plays as recorded, as before spatial audio, and a sound fully to one side is 3 dB louder in that channel, with the same total power. Stereo cannot tell in front from behind; that needs HRTF (see [Not yet](#not-yet)).
- **Doppler**: the classic equation, `pitch = (c + l) / (c - s)`, where `c` is the speed of sound (343 m/s), `s` the source's speed towards the listener and `l` the listener's towards the source, each scaled by the emitter's `DopplerFactor`. The speeds are clamped to half the speed of sound, which keeps the denominator away from zero, and the result to an octave either way (`MaxDopplerShift`).
- **Velocities** come from world positions differenced between frames, so anything that moves, by physics, animation or a script, is shifted without saying how fast it goes. Frame times vary and positions are often quantised, so the raw velocity jitters, which doppler would turn into a warble; an exponential moving average with a time constant of 0.1 s smooths it, weighted by the frame's length so that it behaves the same at any frame rate. A jump faster than sound is taken to be a teleport, and resets the velocity to zero, rather than shrieking. An emitter starting its first voice, and a listener that has just become the listener, start out still.

Spatial clips should be mono. A spatial voice mixes a stereo clip down to mono before panning it, since a point has no width; a voice that is not spatial plays a stereo clip's channels as they are, and its pan (always centre, from an emitter) balances them. The editor's clip settings will say so.

## Assets

Audio clips are an asset type like the others (`AudioClipAsset`, "audio clip", to tell it from an animation clip): a source file in the project, with import settings in its `.meta`, compiled into a runtime asset. The compiler decodes the source with `ma_decoder` (`DecodeAudio`, in `PikzelAssetPipeline/AudioImport.h`), converts it to the mixer's rate, keeps a mono file mono and mixes more than two channels down to stereo. So far every clip is resident, from WAV, FLAC or MP3, and the `.meta` holds only the id. Planned is a choice, by an import setting:

- **Resident** (the default, for short sounds): stored as 16-bit PCM, and loaded whole. Playing it is reading memory, and many voices can play it at once.
- **Streamed** (for music and long ambiences): stored as Ogg Vorbis, and decoded as it plays, a few hundred milliseconds ahead of the voice, on the job system, into a ring buffer the voice reads. A stream that falls behind plays silence rather than stalling the audio thread, and is reported.

Other settings: loop points (for a loop with an intro), whether to mix down to mono, and a default volume. A clip's asset also keeps a small summary of its waveform, for the editor to draw without decoding the clip.

Opus would compress better than Vorbis, but needs another library; Vorbis is in miniaudio already.

## Buses

Voices mix into buses, and buses into the **Master** (`Audio/AudioBus.h`). The set is fixed: **Music**, **Effects** (an emitter's default), **Voice** and **Interface**, which is what a game's options screen offers. An emitter chooses one with its `Bus`, and may play straight into the Master. A fixed set can be named in code and scripts without looking anything up, and held in arrays by the mixer; buses a project defines, and buses within buses, can come when a game needs them.

**Two volumes multiply.** The project's (`AudioMix`, "audioBuses" in `Project.json`) is the designer's balance of one bus against another, set in the mixer panel. The game's (`AudioSystem::SetBusVolume`, `Audio.Music.Volume` in a script) is set while it plays, and starts at 1. Were there one, an options slider would have to know the designer's value to go back to, and changing the mix would change what every player's saved setting means. With two, a slider at full is the mix as designed. A mute is separate from the volume, so that unmuting restores it.

**The game's volumes outlast a scene.** Changing scene clears the world's other runtime state, but a volume is the player's choice, not the level's. They go back to 1 when play stops, so that the editor is left as it was. The engine does not save them: a game saves its options with the rest (`SaveData`), and sets the volumes when it starts.

**In the mixer** each bus has a buffer. A voice is added to its bus's, each bus's is scaled by its gain and added to the output, and the Master's gain is applied last. Multiplying each voice's gain by its bus's would sound the same and need no buffers, but then there would be no signal to measure, or to put effects on later (reverb, or music ducking under speech). The buffers hold 1024 frames (`Mixer::MaxBlockFrames`), and a longer request is mixed in several blocks.

- **Gains are ramped**, as a voice's is, but a bus in which nothing plays takes a new gain at once. Otherwise a volume set before the first sound would be heard as that sound fading down from full.
- **A quiet bus's voices go first.** Its gain counts towards whether its voices are virtual, and so are not mixed, and which voice is stolen.
- **Levels** are each bus's highest samples since last asked (`Mixer::TakeBusPeaks`), after its gain. Keeping the highest, rather than the latest block's, means a meter drawn 60 times a second misses nothing that came between. The Master's is measured before the output is clamped to full scale, so it shows by how much the mix is too loud.

## Headless and tests

The runtime must run headless (see [AGENTS.md](../AGENTS.md)), and so must audio. Without an `AudioDevice` nothing calls `Mixer::Render`, so the `AudioSystem` of a world with no device accepts commands and discards them: gameplay that plays sounds runs unchanged, and hears nothing.

Because the mixer renders into any buffer, tests drive it directly, block by block, and check the samples:

- a clip comes out as it went in, at unit gain and centre pan;
- a sound to the right is louder on the right, by the equal-power law, and a pan change is ramped;
- attenuation is full within `MinDistance` and silent beyond `MaxDistance`, and falls as the inverse law between;
- doppler raises an approaching sound and lowers a receding one, and a teleport is not a velocity;
- a loop has no seam, and a loop with an intro plays the intro once;
- a gain change is ramped, never a step;
- a bus's gain applies to its own voices, the Master's to all, and voices on a muted bus keep time;
- voices are stolen and made virtual in the order described above;
- a sound graph with a seed makes the same choices every time.

A whole game's sound can be checked the same way. `PikzelRun --audio out.wav` gives the world a mixer with no device, renders 1/60 s of it after each frame, in two blocks as a device would ask, and writes it to a WAV file. That is how to tell a fault in the engine from a fault in the sounds: a recording whose sounds match their clips sample for sample, at the pitch they were played at, says the mixing is right, and what is left to hear is in the recordings themselves.

```bash
build/windows-x64-debug/bin/PikzelRun path/to/MyGame Level.pkscene --frames 600 --hold W:0-600 --audio out.wav
```

## Editor

- **Clip viewer**: the waveform, a play button, and the import settings.
- **Sound graph editor**: the node graph editor, with a play button and the graph's inputs as sliders, to hear the graph respond while editing it.
- **Emitter gizmos**: spheres at `MinDistance` and `MaxDistance` around the selected emitter.
- **Mixer panel** (built; `PikzelEd/Panels/MixerPanel.h`, in the View menu): each bus's project volume, level meters and a mute, and the voices playing, real and virtual, with what each is playing, on which bus, how loud and from which entity, which a click selects. A volume is heard as it is dragged and saved to the project when it is let go. The mute is for listening while playing: it is the game's own, so a script's shows there too, and it ends with play.

Auditioning in these plays through the mixer directly, on the Interface bus, not through a scene.

## Scripting

`AudioEmitter` gets a wrapper generated from the component registry, as other components do (see [Scripting.md](Scripting.md)), plus `Play()`, `Stop()`, `IsPlaying` and `PlayOneShot(clip, volume, pitch)` (built), with a clip named by an `AudioClip` script field, and `Audio.Master`, `Audio.Music` and the other buses, each with a `Volume` and `IsMuted` (built); and, to come, inputs set by name and a static `Audio.PlayOneShotAt(sound, position)`. As elsewhere, only plain data crosses: a sound is an asset id.

## Build order

1. **Playback** (built): `AudioDevice`, `Mixer` with resident clips and voices, audio clip assets and their import, `AudioEmitter` playing a clip, `AudioSystem` in the world (step 9 of its frame) and given to gameplay (`GameplayContext::audio`), pausing with the world, the editor playing through its own device, and tests of the mixer, the import and the system.
2. **Spatial** (built): `AudioListener`, the emitter's spatial fields, attenuation, panning and doppler worked out by `AudioSystem` (`Audio/Spatialisation.h`), pan ramped in the mixer, virtual voices and stealing by priority and loudness, the editor's warning for a scene with no listener, and tests of each.
3. **Streaming**: streamed clips, from Ogg Vorbis, decoded on the job system.
4. **Buses** (built): the fixed set, with the project's and the game's volumes, mixed through buffers with peak levels, the emitter's `Bus`, the scripts' `Audio`, and the mixer panel.
5. **Sound graphs**: the compiler, the game-thread instantiation, the audio-thread program, and the editor.
6. **Scripting**: the emitter API and one-shots. `Play`, `Stop`, `IsPlaying` and one-shots of clips are built (one-shots carry a volume and pitch of their own, which multiply the emitter's, for that voice only); one-shots at a point and graph inputs are not.

## Not yet

Beyond the build order:

- **Occlusion**: a ray from listener to emitter, cast by `AudioSystem` through the physics world's queries, lowering a voice's volume and its low-pass cutoff when something solid is in the way.
- **Reverb**: reverb zones, as volumes, sending to a reverb bus.
- **HRTF**: spatialisation for headphones, through Steam Audio, which also does occlusion and reverb from geometry.
- **Surround output**: more than two channels, with panning across them.
- **Ducking**: music lowered under dialogue, by a bus following another's level.
- **A limiter** on the Master, turning a mix that is too loud down smoothly, where it is now clipped.
- **DSP nodes** in sound graphs: oscillators, envelopes, more filters.
- **An event-to-sound component** in gameplay, if footstep scripts turn out to be boilerplate (see [Events reach audio through gameplay](#events-reach-audio-through-gameplay)).
