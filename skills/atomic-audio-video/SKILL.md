---
name: atomic-audio-video
description: Sound and video in the Atomic engine - 3D and flat sounds, sound groups, the listener, playback events, video on screens and in the interface. Use when playing, mixing, placing or debugging sound, or showing a video.
---

# Audio and video

The engine plays decoded clips through one stereo mixer per client. A server decides what
plays and never opens the file.

## Capabilities

| You want | Use | Facts |
|---|---|---|
| A sound at a place | `Sound` parented to a part or `Attachment` | Full volume inside `RollOffMinDistance` (10 m), silent past `RollOffMaxDistance` (200 m). |
| Music, or a sound with no place | `Sound` parented to `Workspace` or `SoundService` | Roll-off is ignored. `Pan` runs from -1 (left) to 1 (right). |
| Start and stop | `Play`, `Pause`, `Resume`, `Stop`, or `Playing` | `Play` starts at the last `TimePosition` a script set. |
| Loop, speed, seek | `Looped`, `PlaybackSpeed`, `TimePosition` | Speed also changes pitch. |
| Mix by category | `SoundGroup` in `Sound.SoundGroup` | Volumes multiply up nested groups. New sounds and groups start at `Volume` 0.5. |
| Master volume | `SoundService.Volume` | For each world. |
| Hear from a character, not the camera | `SoundService:SetListener(Enum.ListenerType.ObjectPosition, part)` | The ear faces as the camera does, so a sound is on the side one sees it on. |
| Interface click for one player | `SoundService:PlayLocalSound(sound)` | From a client script only. |
| React to playback | `Loaded`, `Played`, `Paused`, `Resumed`, `Stopped`, `Ended`, `DidLoop` | `DidLoop` counts loops since `Play`. |
| A video in the interface or on a wall | `VideoFrame` in a `ScreenGui` or `SurfaceGui` | Has the same `Playing`, `Looped`, `TimePosition` and `Volume`. Its sound has no position. |

Formats: sound is WAV or MP3. Video is an MPEG-1 program stream (`.mpg`) with MPEG audio.

## Rules that catch mistakes

- `SoundId` and `Video` are content names with the extension, such as
  `demoassets/Fireworks/audio/burst.wav`. A path on disk does nothing. The
  `atomic-assets-pipeline` skill says how a file gets a name.
- Content arrives over several frames. `TimeLength` is 0 until `IsLoaded`, so wait for `Loaded`.
- A client may play, seek or fade a sound the server made. It keeps its own value until the
  server changes the same property.
- Nothing crosses the network while a sound plays, only plays, pauses, seeks and speed
  changes. A player who joins late hears the right place in the clip.
- `Volume` over 1 is legal. The mixer clamps once, at the output.

## Not in the engine

Reverb, filters, occlusion, ducking, surround, streamed music and voice chat.

## Examples

- [SoundStage.luau](examples/SoundStage.luau): a positional loop in a group, playback events and a listener on a part.
- [VideoWall.luau](examples/VideoWall.luau): a looping video on a part.

## Read next

- Demos: `Assets` (sound and video bays), `Fireworks` (positional one-shots), `Concert` (a show that follows the clock of a song), `WildSoundTests` (which sounds of the shared library `WildSound` a place gets).
- `WildSound` in `builtin_demos/shared/libraries` sounds a landscape by itself: wind, surf, creeks, birds, steps. `Start({ Camera = camera })`.
- Source: `mono.engine/scene/include/engine/scene/Sounds.hpp` (playback model),
  `mono.engine/audio` (mixer), `mono.engine/audiocodec`, `mono.engine/videocodec`.
