# Device emulator

Studio plays or previews a world as a phone, tablet, console, PC or VR headset
would show it. The emulator is editor session state per viewport panel. It never
saves or replicates; the only thing it writes into a world is the
`scene::DeviceProfile` and `scene::HeadsetState` resources of a played client.

Code: `mono.studio/include/studio/DeviceEmulator.hpp` (decisions),
`mono.studio/src/DeviceEmulatorPanel.cpp` (picker and guides),
`mono.engine/scene/include/engine/scene/characters/Device.hpp` (resources).

## Using it

- View > Device picks the focused panel's device. View > GUI Preview Controls
  shows the same picker over each panel, with a Device... button for options.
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

## Families

- **Phone and tablet:** touch only. Portrait native, landscape turns the canvas,
  the insets (stored per orientation, because platforms do not rotate them
  symmetrically) and the cutout, which moves to the left edge.
- **Console:** pad only, ten-foot, no inset, title-safe guide. The handheld
  console adds touch and is not ten-foot.
- **PC:** keyboard and mouse at common resolutions and scales. The handheld PC
  is pad and touch.
- **VR:** headset and pad. The picture is one eye's view, which is what a
  desktop mirror of a headset shows.

## Automation

The Studio MCP tool `device_emulation` reads or sets one panel's device
(`viewport`, `device`, `landscape`, `native`, `guides`, `inputs`) and answers
its emulated canvas, safe area and every preset id.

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
`ControlModule` thumbstick see exactly what a phone would send.

## Not emulated

- Stereo rendering. A headset shows one eye. Two eyes need the renderer to draw
  one world into two targets per frame, which belongs to the XR runtime work in
  [vr-system.md](vr-system.md), not to an editor preview.
- Device performance. Native resolution shows the pixel cost on the author's
  GPU, not the device's.
