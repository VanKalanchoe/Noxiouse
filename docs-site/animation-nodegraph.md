# Skeletal Animation, Animation Graphs, Sequencer & Generic NodeGraph (`NoxCore/Animation` & `NodeGraph`)

Noxiouse provides a complete skeletal animation, visual state-machine/blend-space **Animation Graph** (`NoxCore/src/NoxCore/Animation/`), multi-track **Sequencer Timeline**, and a reusable domain-agnostic **NodeGraph** compiler and runtime (`NoxCore/src/NoxCore/NodeGraph/`).

---

## 1. Plain-English Tour of the Animation & Sequencer Pipeline

### A. Skeletons, Clips, Sync Markers, Root Motion & Parallel Evaluation
- **Skeletons & Clips ([`Skeleton.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/Skeleton.h), [`AnimationSequence.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimationSequence.h))**:
  - Supports glTF 2.0 node hierarchies, multiple skins, `Step`, `Linear`, and `CubicSpline` keyframe interpolation, morph target weight curves (`MorphCurves`), and named timeline events (`AnimationNotify`: both gameplay events and **`Sync:` phase markers** like `Sync:LeftFoot`, `Sync:RightFoot`).
- **Two-Stage Parallel Evaluation (`Scene::UpdateAnimators`)**:
  - **Stage 1 (Main Thread)**: `AnimationGraphInstance::Sync` non-blockingly checks if all referenced clips/montages are loaded (requesting any missing clips via `AssetManager::RequestAsset`). A clip whose file is missing or broken (`AssetManager::HasAssetFailed`) is not waited for: the character shows at once, without that clip.
  - **Stage 2 (Parallel Workers)**: `JobSystem::ParallelFor` evaluates every entity's `Animator` / `AnimationGraphInstance` concurrently across CPU cores, computing bone skinning matrices (`BoneMatrices` and `PrevBoneMatrices` for accurate per-pixel velocity buffers!).
  - **Stage 3 (Main Thread)**: Consumes crossed `AnimationNotify` events (routing them to `ScriptEngine::OnAnimationEvent(entity, name)`) and applies extracted horizontal **Root Motion** deltas (`ConsumeRootMotion`) directly to the entity's `CharacterController3DComponent`, `RigidBody3DComponent`, or `TransformComponent`.

### B. All 11 Animation Graph Node Types ([`AnimationGraphNodes.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimationGraphNodes.cpp))

| Node Type | Category | Plain-English Behavior |
| :--- | :--- | :--- |
| **`Clip`** | Sources | Plays an `AnimationSequence` asset (`Loop`, `Speed`, `StartPosition`) and outputs an `AnimPose` while collecting crossed notifies. |
| **`Blend2D`** | Blending | Linearly blends `PoseA` and `PoseB` by `Alpha` (`0..1`) using `glm::mix` for translation/scale and shortest-arc `glm::slerp` for rotations. |
| **`BlendPosesByInt`** | Blending | Variable-input selector (`Pose 0 .. Pose N-1`) that smoothly cross-fades to the newly selected `Active Index` over `BlendTime` seconds. |
| **`BlendSpace1D`** | Blending | Blends up to 4 clips along a 1D parameter axis (e.g., `Speed`), advancing a shared normalized phase and locking follower clip footsteps onto the dominant clip's `Sync:` markers (`SyncedClipTime`). |
| **`BlendSpace2D`** | Blending | 2D freeform Cartesian blend space (up to 8 clips at `(X, Y)` coordinates) using **Johansen 2009 gradient band interpolation** with leader-follower `Sync:` marker footstep locking. |
| **`LayeredBlend`** | Blending | Per-bone branch mask (`BuildBranchMask`): applies the `Blend` pose only to descendants of `Bone` (with optional `BlendDepth` feathering) while keeping the rest of the body on `Base` (e.g., upper-body aiming while running). |
| **`ApplyAdditive`** | Blending | Computes `Additive - Reference` (or rest pose) scaled by `Alpha` and applies it on top of `Base` (`ApplyAdditivePose`). |
| **`Slot`** | Montages | Blends active one-shot **Montages** (`PlayMontage(clip, slotName, blendIn, blendOut, rate)`) over the incoming `Source` pose using smooth fade-in/hold/fade-out envelopes. |
| **`GetParameter`** | Inputs | Outputs the current value of a named graph parameter (`SetFloat`, `SetBool`). |
| **`StateMachine`** | State Machines | Hierarchical state machine containing nested state subgraphs and directed `NodeTransition` rules (`Equal`, `NotEqual`, `Greater`, `Less`, `IsTrue`, `IsFalse`), cross-fading between states with linear or cubic smoothstep (`EaseInOut`) curves. |
| **`Output`** | Sinks | Terminal output node receiving the final `Pose`. |

### C. Sequencer Timeline & 11 Track Types ([`Timeline.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/Timeline.h))
A `.ntimeline` asset played by `TimelinePlayerComponent` (or scrubbed in `TimelinePanel`) supports `Constant`, `Linear`, and monotone `Smooth` (Catmull-Rom / cubic Hermite) keyframes across **11 track types**:
1. **`Translation`**, 2. **`Rotation`**, 3. **`Scale`** (`TransformComponent`)
4. **`LightColor`**, 5. **`LightIntensity`** (`LightComponent`)
6. **`CameraFOV`** (`CameraComponent`)
7. **`Event`** (fires `OnAnimationEvent(name)` on C# scripts)
8. **`CameraCut`** (switches the active primary camera to the named camera entity during Play)
9. **`MorphWeight`** (drives `MeshComponent::SequencerMorphWeights[targetName]`)
10. **`SubTimeline`** (nests another `.ntimeline` asset with start offset, speed, and loop controls)
11. **`MaterialParameter`** (animates 1–4 float material properties such as `AlbedoColor`, `EmissiveColor`, `Roughness`, or `UVScale` on `MaterialComponent::SequencerParameters`)

### D. Generic Domain-Agnostic NodeGraph Compiler & Runtime (`NoxCore/NodeGraph`)
- [`GraphCompiler.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/GraphCompiler.cpp) validates pin types, resolves default properties, detects cycles, and runs **Kahn's topological sort** (with deterministic min-heap node-ID tie-breaking) to compile an authored `NodeGraph` (and any nested state-machine subgraphs) into a flat, cache-friendly `CompiledGraph`.
- [`GraphEvalContext.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/GraphEvalContext.cpp) evaluates nodes linearly from `0 .. Nodes.size() - 1` using flat output value slots (`m_OutputValues`) and per-node persistent state (`m_NodeState`).

---

## 2. File-by-File Reference: `NoxCore/src/NoxCore/Animation/`

| File | Plain-English Summary & Key Types |
| :--- | :--- |
| [`Skeleton.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/Skeleton.h) | Defines `SkeletonNode`, `SkeletonSkin`, and `Skeleton : public Asset` (joint hierarchy, rest transforms, inverse bind matrices). |
| [`AnimationSequence.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimationSequence.h) | Defines `AnimationInterpolation`, `AnimationChannel`, `MorphCurve`, `AnimationNotify` (`IsSyncMarker`, `SyncMarkerName`), and `AnimationSequence : public Asset`. |
| [`Animator.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/Animator.h) & [`Animator.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/Animator.cpp) | Evaluates single-clip keyframe channels, morph curves, notify crossings (`CollectNotifies`), and Sync Marker phase matching (`FindSyncPhase`, `TimeAtSyncPhase`, `SyncedClipTime`). |
| [`AnimPose.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimPose.h) & [`AnimPose.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimPose.cpp) | Defines `AnimPose` (local node transforms + morph weights) and implements `SampleClipPose`, `BlendPoses`, `BlendPosesMasked`, `BuildBranchMask`, `ApplyAdditivePose`, `BlendPosesWeighted`, and `PoseToSkinningMatrices`. |
| [`AnimationGraphInstance.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimationGraphInstance.h) & [`AnimationGraphInstance.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimationGraphInstance.cpp) | Per-entity Animation Graph evaluator (`Sync`, `Evaluate`, `SetFloat`/`SetBool`, `PlayMontage`/`StopMontage`, and loop-aware Root Motion extraction `ExtractRootMotion`). |
| [`AnimationGraphNodes.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimationGraphNodes.h) & [`AnimationGraphNodes.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/AnimationGraphNodes.cpp) | Implements and registers all **11 Animation Graph node types** in `NodeTypeRegistry` (`Clip`, `Blend2D`, `BlendPosesByInt`, `BlendSpace1D`, `BlendSpace2D`, `LayeredBlend`, `ApplyAdditive`, `Slot`, `GetParameter`, `StateMachine`, `Output`). |
| [`Timeline.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/Timeline.h) & [`Timeline.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/Animation/Timeline.cpp) | Defines `Timeline : public Asset`, `TimelineTrack`, `TimelineKey`, `TimelineProperty` (11 track types), and `TimelineEvaluation` (`Evaluate`, `CollectEvents`, `CameraCutAt`, `SubTimelineAt`). |

---

## 3. File-by-File Reference: `NoxCore/src/NoxCore/NodeGraph/`

| File | Plain-English Summary & Key Types |
| :--- | :--- |
| [`NodeGraphTypes.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/NodeGraphTypes.h) | Core variant `NodeGraphValue` (`bool`, `int32_t`, `float`, `glm::vec2`, `uint64_t` AssetHandle, `std::string`) and `NodePinDesc`. |
| [`NodeType.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/NodeType.h) & [`NodeType.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/NodeType.cpp) | Defines `NodeTypeDesc` (fixed & variable-arity pins, property defaults/ranges/asset hints, `Evaluate` callback) and `NodeTypeRegistry`. |
| [`NodeGraph.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/NodeGraph.h) | Authored graph structures: `NodeGraph`, `GraphNode`, `GraphLink`, `GraphParameter`, `NodeSubGraph`, `NodeTransition`, and `TransitionRule`. |
| [`CompiledGraph.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/CompiledGraph.h) | Immutable runtime structures produced by `GraphCompiler`: `CompiledGraph`, `CompiledNode`, `CompiledPin`, and `CompiledSubGraph`. |
| [`GraphCompiler.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/GraphCompiler.h) & [`GraphCompiler.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/GraphCompiler.cpp) | Implements `GraphCompiler::Compile`: link/type validation, cycle detection, Kahn's topological sort, and recursive subgraph compilation. |
| [`GraphEvalContext.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/GraphEvalContext.h) & [`GraphEvalContext.cpp`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/GraphEvalContext.cpp) | Per-instance evaluation state (`GraphEvalContext`: `GetInput<T>`, `SetOutput<T>`, `GetState<T>`, `GetProperty<T>`) and `EvaluateGraph()`. |
| [`NodeGraphAsset.h`](https://github.com/VanKalanchoe/Noxiouse/blob/main/NoxCore/src/NoxCore/NodeGraph/NodeGraphAsset.h) | Engine asset wrapper (`NodeGraphAsset : public Asset`) holding `NodeGraph Source`, `CompiledGraph Compiled`, and `CompileVersion` for live hot-reloading. |

---

## Jump / Fall (November 2026)

- **At End of State** transitions (Unity's Has Exit Time, Unreal's automatic rule): a state machine transition can wait for its state's animation to end -- Jump Start -> Jump Loop, Jump Land -> Locomotion. `CharacterMovement.cs` sends `VerticalSpeed` next to `Speed` and `IsGrounded`.

---

## IK Nodes (November 2026)

Category **IK** in the animation graph (Unreal's Two Bone IK / Look At / foot placement, Godot's SkeletonIK3D), working in the skeleton's model space on the pose coming in:

| Node | Properties | What it does |
| :--- | :--- | :--- |
| **TwoBoneIK** | End Bone, Target, Pole, Alpha | The end bone's parent and grandparent (elbow / knee, shoulder / hip) turn so it reaches the target (analytic, law of cosines); the bend stays in its plane, turned towards Pole when set; the end bone keeps its orientation |
| **LookAt** | Bone, Target, Axis (0 = automatic), Max Angle, Alpha | The bone's forward axis turns towards the target, at most Max Angle; chain several (spine 0.3, head 1.0) |
| **FootPlacement** | Left / Right Foot, Pelvis, Trace Up / Down, Max Pelvis Drop, Speed, Align To Ground, Max Align Angle, Alpha | A ray down per foot (cast by the scene after the parallel animation update, used the next frame); feet onto what it hit, the pelvis lowered for the lower foot, feet tilted to the slope; eases at Speed. Play / Simulate only |

Targets come from scripts by name: `animator.SetIKTarget("RightHand", position, weight)` / `ClearIKTarget(name)` (world positions, converted to the skeleton's space each frame). With root motion the nodes measure the pose with the root bone where it will be drawn. Test script: `IKTargetTest.cs`. Step-by-step guide: the manual's **Character Setup: Jump, Root Motion & IK**.

---

## Music: the Flute node, instruments, songs and MIDI (NoxAudio, December 2026)

The first step of the music studio (Nox Studio) is built inside the NoxAudio library, so the engine and a later stand-alone studio program use the same code. Not built yet: the studio program itself, a piano roll, the Note Clip / Step Sequencer / Drum Kit nodes, dials on nodes, SoundFont (sampled) instruments and the other STK instruments.

| Part | Where | What it does |
| :--- | :--- | :--- |
| **Flute** node (category Sources) | `NoxCore/vendors/NoxAudio/src/AudioGraphNodes.cpp` | A port of STK's `Flute` physical model (Perry Cook / Gary Scavone): a bore delay line and a jet delay line, the jet's cubic table, a one-pole reflection filter, a DC blocker, breath noise and vibrato. Inputs Frequency, Note On, Note Off, Velocity, Breath Noise, Vibrato Rate, Vibrato Depth, Jet Ratio; outputs Out and On Done (fires when the release has ended). STK's flute plays about 25 cents sharp; the node corrects it by a measured curve (24 + 12000 x (f / rate)^2 cents), and the DC blocker's pole follows the sample rate. Measured: within 3.5 cents from C4 to C#7 at 44.1, 48 and 96 kHz. |
| `AudioGraphInstance::FireParameter(index, frame)` | `AudioGraph.h` / `AudioGraph.cpp` | Fires a trigger parameter at a frame inside the next 256-frame block, so a note starts on its exact sample (`Trigger(name)` from scripts still fires at frame 0). |
| Built-in instruments | `NoxAudio/Music.h`, `src/Music.cpp` | Each instrument is an audio graph with the parameters Frequency, Velocity, Note On and Note Off: Flute, Square Lead (square 50 %), Pulse 25 (pulse 25 %), Triangle Bass (Oscillator -> ADSR Envelope -> Multiply (Audio) -> Gain, the ADSR's On Done ends the voice), Soft Pad (two saws 8 cents apart and a sine an octave down -> Ladder Filter whose cutoff opens with the ADSR Envelope -> Chorus -> Reverb), Glass Bell (four sine partials at a free bar's modes 1, 2.756, 5.404, 8.933 -- Fletcher and Rossing, The Physics of Musical Instruments, section 2.15 -- each with its own decay, -> Reverb), and chip drums made of Oscillator / Noise / AD Envelope / One-Pole High Pass / Map Range: Chip Kick (a 170 -> 45 Hz sweep), Chip Snare, Chip Hat, Chip Open Hat, Chip Tom, Chip Cymbal. `ChipDrumForKey` maps General MIDI drum keys 35-59 to them. |
| `RenderSong` | `src/Music.cpp` | Renders a `MusicSong` (tempo, tracks with instrument, gain in dB, pan, mute, notes in beats) offline: one graph instance per note started on its exact sample, Note Off on its exact sample, a voice ends when its graph finishes (On Finished) or is silent after Note Off; equal-power pan. Reports voices, peak and warnings. `MusicRenderSettings::OnlyTrack` renders one track alone and `UnityTrackMix` leaves out its gain, pan and mute: the per-track stems NoxStudio mixes live, with the same voices (noise seeds) as the whole song, so the stems mixed with each gain and pan equal the whole render (NoxAudio test 8). |
| `ImportMidi` / `ExportMidi` | `src/Music.cpp`, `src/ThirdParty/tml.h` | Standard MIDI files (format 0 and 1) read with TinyMidiLoader (zlib licence, bundled unmodified): one track per channel that plays notes, channel 10 as drums, tempo changes kept in real time; General MIDI programs pick the instrument (basses -> Triangle Bass, flutes / pipes -> Flute, Lead 1 -> Square Lead, Lead 2 -> Pulse 25, chromatic percussion -> Glass Bell, synth pads -> Soft Pad, others alternate). Export writes format 0 at 480 ticks per beat. |
| Demo songs | `MakeDemoSong` | Korobeiniki (folk song, 1861, public domain), Ode to Joy (Beethoven, public domain; on the Flute) Nox Chip Groove (written for Nox) and Nox Boot (an original 8-second start-up sound: a Soft Pad swell, a rising Glass Bell arpeggio and a bell chord). A voice stopped at the 4-second tail limit fades over its last block instead of cutting. |
| Tests | `NoxCore/vendors/NoxAudio/tests/NoxAudioTest/MusicTests.inl` | Every instrument builds, plays and ends; Flute pitch at six keys within 5 cents; chip oscillators within 0.1 cents; a note at beat 0.5 starts on sample 24000; `FireParameter` frame 100 starts the envelope at frame 100; each demo song (voices = notes, peak at most 0 dBFS, no warnings); a MIDI export / import round trip of every demo (notes within 2 ms). |

- **Tested:** the music tests above pass (built and run on Linux with GCC; every changed file also compiles cleanly with Clang); the three demo songs render (Korobeiniki 27.5 s, 394 voices, -2.0 dBFS; Ode to Joy 34.5 s, -5.7 dBFS; Nox Chip Groove 30.1 s, -0.8 dBFS; Nox Boot 8.2 s, -2.1 dBFS, a smooth reverb tail with no cut); a hand-made format 1 MIDI file with a tempo change, running status and velocity-0 note offs imports with the right timing.
- **Not tested:** the whole NoxAudioTest program (it needs Steam Audio), the Windows build, and the Flute node in NoxEditor's audio graph window.

---

## Mixer node: Volume, Mute and Solo per input; node type versions (NoxAudio, December 2026)

The audio graph's **Mixer** (mono) and **Stereo Mixer** repeat a group of input pins per input (Add Pin). Since NoxAudio `2004bc7` the group is a mixing desk's channel strip:

| Pin | Type | Default | What it does |
| :--- | :--- | :--- | :--- |
| **In** (Stereo Mixer: **In Left**, **In Right**) | Audio | not connected | The input's sound |
| **Gain** | Float | 1 | Linear gain, as MetaSounds' Mixer (1 = as it comes); for wiring an envelope or an LFO in |
| **Volume** | Float | 0 | The fader in dB, slider -80 .. +12; at or below -80 dB (`AudioDSP::kSilenceDb`, the bus mixer's silence too) the input is silent. Multiplies with Gain |
| **Mute** | Bool | false | Silences this input |
| **Solo** | Bool | false | While any input is soloed only the soloed inputs play; several can be soloed; a muted input stays silent soloed or not |

- **How mixers do it (the sources followed):** a dB fader whose bottom is silence (JUCE's `Decibels::decibelsToGain` treats -100 dB and below as 0; NoxAudio's own bus mixer uses -80 dB), and solo as Tracktion Engine's `Track::isTrackAudible`: audible = not muted and (nothing soloed or this one soloed). LMMS's mixer allows only one soloed channel at a time; NoxAudio allows several, as Tracktion. Unreal MetaSounds' Mixer nodes have a linear gain per input and no mute or solo, which is why **Gain** stays next to **Volume**.
- **No clicks:** the input's total gain (Gain x Volume x mute / solo) glides from its last value over the 256-frame block, like every gain in the audio graph; the block after a change is exact again.
- **Code:** `Mixer<Channels>` in `NoxCore/vendors/NoxAudio/src/AudioGraphNodes.cpp`; pin `i * (Channels + 4) + k` (k: the In pins, Gain, Volume, Mute, Solo).

### Node type versions (old graphs keep their wires)

A wire names the pin it goes into by its index, so new pins inside the repeated group would move every later pin. As MetaSounds versions its node classes, a node type now has a version:

- `NodeTypeDesc::Version` (default 1) and `NodeTypeDesc::OlderVariableInputs` (each older version's group pin names; Mixer version 1: In, Gain; Stereo Mixer: In Left, In Right, Gain) -- in NoxAudio's `NodeType.h` and the engine's `NoxCore/NodeGraph/NodeType.h` (copied by `RegisterAudioGraphNodeTypes`).
- `GraphNode::TypeVersion`: the version the node was saved with; 0 = current (a node made in code, by MCP or in the editor). `NodeGraphSerializer` writes `Version: N` under a node's `Type` only from version 2 on, and a node with no `Version` reads as version 1, so files of every other node type stay byte for byte the same.
- `UpgradeGraphNodes(graph)` (NoxAudio and NoxCore, sub graphs too): for a node older than its type, each wire into it goes to the pin of the same name in the current layout (`In 1` stays `In 1`), and the node becomes current. `NodeGraphSerializer::Deserialize` runs it on every graph it reads and logs *NodeGraphSerializer: N node(s) in <file> upgraded to their type's current version*; the file changes when it is saved next. An upgraded version 1 Mixer sounds bit-identical (Volume 0 dB = exactly 1, unmuted, unsoloed).
- **Tests:** `NoxCore/vendors/NoxAudio/tests/NoxAudioTest/MixerTests.inl` (two oscillators into a Mixer, every sample checked: 0 dB equals the plain sum exactly, -6.02 dB is half and +6.02 dB double, Gain x Volume, -80 dB silent, Mute, Solo, two solos, mute beats solo, a mute switched by a graph parameter while playing ramps over one block then is silent, the Stereo Mixer, a version 1 graph with a wired Gain upgraded to pins 0 / 1 / 5 and 6 / 7 with the same samples).
- **Tested:** NoxAudioTest passes on Linux (GCC); the engine's `NodeGraphSerializer` + `UpgradeGraphNodes` read a version 1 Mixer file, move its wires, write `Version: 2` and read it back unchanged (a test harness on Linux). **Not tested:** the running NoxEditor (the Mixer node's new pins on the canvas, Add Pin), Windows.

---

## Polyphony: the Notes wire, Note Clip and Instrument nodes (NoxAudio, December 2026)

Chords need one voice per sounding note. Unreal's MetaSounds has no polyphony built into a graph (a MIDI stream and a sampler node carry it: Harmonix's Fusion Sampler), Reaktor and Ableton's Simpler run one copy of the instrument per voice. NoxAudio does the same with a new pin type and two nodes in the category **Music** (NoxAudio `be09025`, `f94fadf`, `2d13b68`):

| Node | Inputs | Outputs | Properties |
| :--- | :--- | :--- | :--- |
| **Note Clip** | Play, Stop (Trigger), Tempo (Float, 120, 20 .. 400), Loop (Bool) | **Notes**, Frequency, Note On, Note Off, Velocity, On Finished | Note List (text), Length (beats; 0 = the notes rounded up to a 4-beat bar) |
| **Instrument** | **Notes** | Out Left, Out Right, Voices Sounding (Int) | Instrument (Graph, Chip Drums, the built-in instruments), Graph (an `.naudiograph`), Voices (8, 1 .. 32), Mode (Poly, Mono, Legato) |

- **The Notes pin type** (`AudioPinType::Notes`, `AudioGraph.h`): per block up to `kMaxNotesPerBlock` (64) `AudioNoteEvent`s -- frame in the block, key 0 .. 127, on / off, velocity 0 .. 1 -- kept in frame order (`AudioNotes::Add`). A node reads them with `AudioNodeRun::Notes(input)` and writes them with `NotesOut(output)`; output note slots are cleared every block. A Notes pin connects only to a Notes pin (the graph compiler's same-type rule).
- **Note Clip**: the Note List is text, `<start beat> <length in beats> <key> [velocity]` separated by `;` or new lines; a key is a MIDI number or a name (`C4` = 60, `F#3`, `Bb2`) (`ParseNoteClipText` / `NoteClipText` in `Music.h`). A mistake logs *Audio: a Note Clip's Note List: Note N ...* and the notes before it play. Without a wire into Play it starts with the graph. The single-note outputs Frequency / Note On / Note Off / Velocity stay for single-note nodes such as Flute: they follow the newest note, and Note Off fires when no note is held.
- **Instrument**: one pooled copy (`AudioGraphInstance`) of the instrument's graph per sounding note; the note sets the graph parameters **Frequency** (Hz), **Velocity** and fires **Note On**, its end fires **Note Off**, so the release rings on. A voice is free when its graph finishes (Output's On Finished) or, after its Note Off, when it has been below -80 dB for 4 blocks. Built-in instruments are built once and shared; Instrument = Graph plays any `.naudiograph` with those parameters (loaded first: `AudioGraphProgram::Build` lists it as missing until it is), and Chip Drums plays a drum per key (General MIDI). An instrument graph that plays itself through an Instrument node, or graphs nested more than three deep, stays silent with one warning.
- **Pooled voices without allocating on the mixer thread:** `AudioGraphInstance::Restart(seed)` sets a voice back to as-new in its own memory (a node type's optional `Restart` hook, else Destroy + Construct + Init; clip streams reused), and `AudioEffect::Restart()` returns every effect to as-constructed with its parameters kept (EQ, filters, compressor, limiter, gate, delays, reverb, convolution, phaser, distortion, bitcrusher). `AudioNodeSetup::ShareStreams` lets the outer graph fill the voices' clip streams.
- **Voice stealing (the sources followed):** as JUCE's `Synthesiser::findVoiceToSteal` (`ChooseVoiceToSteal` in `Voices.h`): the oldest voice on the same key; else the oldest voice already released (ringing out); else the oldest voice that is neither the lowest nor the highest held note; else the top note, else the low note -- a bass note is the last one taken. The stolen voice fades out over 5 ms (`kStealFadeSeconds`, 240 frames at 48 kHz) instead of a hard cut.
- **Modes:** **Poly** up to Voices notes; **Mono** one voice, each new note takes it (with the fade); **Legato** one voice, a note that starts while another is held glides the sounding voice to the new pitch (set once per 256-frame block) without a new Note On. Legato does not go back to a note still held after the newer one ends.
- **Songs** (`RenderSong`, NoxStudio): `MusicTrack::Voices` and `Mode` do the same per track, notes in order; each voice renders into its own buffer, committed to the mix in note order, so a song that steals nothing gives the same samples as before, bit for bit (the four demo songs at Voices 8: identical, nothing stolen). `MusicRenderResult::StolenVoices` counts the steals.
- **Code:** `NoxCore/vendors/NoxAudio/src/MusicNodes.cpp` (Note Clip, Instrument), `include/NoxAudio/Voices.h` + `src/Voices.cpp` (modes, `ChooseVoiceToSteal`), `AudioGraph.h/.cpp` (Notes slots, `Restart`), `Music.cpp` (`RenderSong`). NoxEditor draws the Notes pin and wire orange (theme `PinNotes`) and Music nodes' headers with `NodeCategoryMusic`; an int property with a range (Voices) is clamped in Details. The engine mirrors the two node types from NoxAudio (`RegisterAudioGraphNodeTypes`); their files need no new serializer field (Note List is a string, Instrument and Mode are ints, Graph a handle).
- **Tests:** `NoxCore/vendors/NoxAudio/tests/NoxAudioTest/PolyphonyTests.inl` (58 checks, every sample compared where it says so): the stealing order; Note List parsing; `RenderSong` bit-identical to the old renderer for every built-in instrument, a chord and the demo songs; a chord equals the sum of its notes; a voice equals the instrument alone, release tail included; a restarted voice equals a new one for every instrument and every effect; Voices 2 steals with a fade and no step above the click threshold; released voices go first; a finished or quiet voice is free; Voices Sounding; Mono and Legato; song voice limits; the Note Clip's single-note outputs into a Flute equal the old trigger wiring; Instrument = Graph, a missing graph asked for, a self-playing graph silent with one warning; a Note List mistake warns and keeps the notes before it; Loop. Each behaviour was broken on purpose and the tests then failed (no released-first step, a hard cut, no voice limit, Note Off cutting the voice, voices never freed, Legato as Mono, Mono as Poly, songs without the fade or the limit, a different summing order, effects only Reset, a late Note Off, no loop, no warning, a warning per voice); only removing the reverb's early-reflection ramp reset is not seen, because the output is the same.
- **Tested:** NoxAudioTest and NoxStudioTests pass on Linux (GCC). **Not tested:** the running NoxEditor (the Note Clip and Instrument nodes on the canvas, the orange wire, Details), a real audio device, Windows. The Step Sequencer and Drum Kit nodes do not send Notes yet (they are not built); Chip Drums on an Instrument node plays a drum per key from a Note Clip.
