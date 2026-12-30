# Device emulator

Studio plays or previews a world as a phone, tablet, console, PC or VR headset
would show it. The emulator is editor session state per viewport panel. It never
saves or replicates; the only thing it writes into a world is the
`scene::DeviceProfile` and `scene::HeadsetState` resources of a played client.

The shipped client plays as one of the same devices with `--device`; see below.

Code: `mono.client/include/client/DevicePresets.hpp` (the catalogue and the mouse as
fingers, used by both programs), `mono.client/include/client/EmulatedDevice.hpp` (the
client), `mono.studio/include/studio/DeviceEmulator.hpp` (Studio's decisions),
`mono.studio/src/DeviceEmulatorPanel.cpp` (picker and guides),
`mono.engine/scene/include/engine/scene/characters/Device.hpp` (resources).

## Using it

- The Emulation menu picks the device of the viewport last worked in, with
  its options under the presets. UI > Preview sets that viewport's interface
  scale, text scale, locale and interaction state.
- Options: landscape (phones and tablets), native resolution, guides, recenter
  (headsets), and which input kinds the game is told it has.
- The Viewport preset is the panel itself and emulates nothing.

## What one panel's device decides

| Decision | Where |
|---|---|
| Picture shape: the device aspect at the panel's density, or its physical pixels with Native resolution (past the camera's image ceiling) | `ResolveEmulatedDisplay`, `Interface.cpp` target sizing, `Editor.cpp` ceiling |
| Interface canvas: logical size, pixel ratio, orientation, safe area | `EmulatedDisplay::Screen`, used by `ResolveGuiPreviewScreen` in Edit and Play |
| Guides: safe-area rectangle, black cutout (notch, island, camera hole), home indicator, television title-safe frame at 90% | `Editor::DrawDeviceGuides` |
| Input kinds the played world sees | `DeviceProfileFor`, written by `Editor::DrivePlayer` every frame, before the body arrives |
| Keys hidden without a keyboard, mouse buttons, motion and wheel hidden without a mouse | `Editor::DrivePlayer` |
| Keyboard as a pad when the device has one and no real pad is connected | `EmulateGamepad`, layout in `GamepadKeyHelp` |
| Headset head and hands from the mouse, written as tracked poses | `StepHeadsetRig`, `WriteHeadset` |
| Headset view: the camera composed with the tracked head, at the headset's per-eye field of view | `Editor.cpp`, presentation only |
| Stereo: both eyes, 63 mm apart along the head's right, rendered as two views in one submission (the right eye into slot `STEREO_SLOT_BASE + panel`) and drawn side by side, each fitted into half the panel | `EyeFrames`, `RightEyeSlot`, `Editor.cpp`, `Interface.cpp` |

## Families

- **Phone and tablet:** touch only. Portrait native, landscape turns the canvas,
  the insets (stored per orientation, because platforms do not rotate them
  symmetrically) and the cutout, which moves to the left edge.
- **Console:** pad only, ten-foot, no inset, title-safe guide. The handheld
  console adds touch and is not ten-foot.
- **PC:** keyboard and mouse at common resolutions and scales. The handheld PC
  is pad and touch.
- **VR:** headset and pad. Both eyes side by side, as the headset shows them;
  untick Stereo for one eye, as a desktop mirror of a headset shows.

## Automation

The Studio MCP tool `device_emulation` reads or sets one panel's device
(`viewport`, `device`, `landscape`, `native`, `guides`, `stereo`, `inputs`) and answers
its emulated canvas, safe area and every preset id. `emulate_touch` puts up to ten
fingers on the played panel's device, in that canvas's pixels.

## In the client

`client --device phone-notch --landscape` plays as that device. The window takes its
logical size and the interface its safe area; a headless run draws its physical pixels.
Scripts read the device's input kinds. With a touch screen and no mouse, the mouse is one
finger and a Ctrl press a pinch, as in Studio. Keys reach the game only while a text box
has the keyboard, where they stand in for the on-screen one. Resizing the window past
square turns the device. The client's own shortcuts still work.

Over MCP the client has the same `device_emulation` tool (`device`, `landscape`),
`emulate_touch` in the device's logical pixels, and `screenshot` at the device's own size.
A headset is refused: only Studio has a pose to give it.

## Script surface

`UserInputService.KeyboardEnabled`, `MouseEnabled`, `TouchEnabled`,
`GamepadEnabled` and `VREnabled` answer from `DeviceProfile::Inputs` while it is
set, `GuiService:IsTenFootInterface()` answers `TenFoot`, and `VRService`
answers `VREnabled`, `GetUserCFrame`, `GetUserCFrameEnabled`,
`RecenterUserHeadCFrame` and `UserCFrameChanged` from `HeadsetState`.

## Touch

With a touch device and no mouse, a left drag on the picture is one finger and
a Ctrl left drag is a pinch about the press point. The pointer is mapped into
the device canvas by `PanelToDevice` and injected into the editor's
`input::Translator` as synthetic finger events, so the played world's
`scene::TouchState`, `UserInputService` touch signals and the default
`ControlModule` thumbstick see exactly what a phone would send. The panel's
interface takes the same fingers, each with its own press, and the author's mouse
is hidden from it.

A finger belongs to the panel it landed on: playing another panel lifts it. A Play
client's panel takes the device of the panel its run was started from.

## Planned: more headset classes and body devices

Not built. Presets keep naming a class and not a product.

| Preset | Picture for each eye | Stands for |
|---|---|---|
| `vr-standalone`, today | 2064 x 2208 | Quest 3 |
| `vr-standalone-square` (new) | 2160 x 2160 | Steam Frame |
| `vr-pc`, today | 1440 x 1600 | Index, Vive Pro Eye |
| `vr-pc-early` (new) | 1080 x 1200 | the first Rift, Vive |
| `vr-pc-dense` (new) | 2560 x 2560 | Bigscreen Beyond 2 |

The fields of view of the new ones have to be read from a runtime or the maker before they are written down.

Options for a headset, each writing the [ready-made virtual
devices](virtual-device-service.md#planned-ready-made-devices-and-outputs) as a real source would:

- **Trackers:** a standing, sitting and walking body with 3, 6, 8 or 17 trackers, and a button that loses one.
- **Suit:** a made-up one that can be plugged in and pulled out, to walk through the
  [permissions](device-permissions.md).
- **Gaze:** the mouse while a key is held. Off is the start, as it is on a real headset.
- **Fingers:** open, point, pinch and fist.
- **Haptics:** the virtual vest of the [body haptics plan](body-haptics.md#slices).

## Not emulated

- Lens distortion and per-eye asymmetric projection. Each eye is a symmetric
  frustum at the preset's field of view; a real headset's runtime supplies its
  own projection, which is the XR runtime work in [vr-system.md](vr-system.md).
- Device performance. Native resolution shows the pixel cost on the author's
  GPU, not the device's.
