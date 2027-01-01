# Device emulator

Studio plays or previews a world as a phone, tablet, console, PC or headset would show it. The shipped client plays as
one of the same devices with `--device`. Both use one catalogue, so a phone has the same size and insets in both.

The emulation belongs to one viewport panel and lasts as long as the editor session. It is never saved or sent. All it
writes into a world is `scene::DeviceProfile` and `scene::HeadsetState` of a played client.

## In Studio

The **Emulation** menu picks the device of the viewport last worked in. Its options are under the presets:

| Option | What it does |
|---|---|
| Landscape | turns a phone or a tablet |
| Native resolution | draws the device's real number of pixels, and not the panel's |
| Guides | shows the safe area, notch or camera hole, home bar, and the 90 % frame of a television |
| Stereo | shows both eyes of a headset side by side. Off, one eye, as a desktop mirror does |
| Recenter | puts the head and the hands of a headset back to where they start |
| Inputs the game sees | keyboard, mouse, touch, pad, VR |

The `Viewport` preset is the panel itself and emulates nothing. A Play client's panel takes the device of the panel its
run was started from.

| Family | Input | Particular to it |
|---|---|---|
| Phone, tablet | touch | upright at first. Turning swaps the canvas, the insets and the notch, which goes to the left |
| Console | pad | ten-foot, with the television frame. The handheld one adds touch and is not ten-foot |
| PC | keyboard and mouse | common sizes and scales. The handheld one is pad and touch |
| VR | headset and pad | two eyes, 63 mm apart, each with the preset's field of view |

Insets are stored for each way up, because platforms do not turn them evenly.

**What stands in for what.**

- Touch without a mouse: a left drag is one finger, and with Ctrl a pinch about the point that was pressed. The
  interface of the panel takes the same fingers, and the author's mouse is hidden from it.
- Pad: the keyboard, when no real pad is connected. Without a mouse, a right drag is the right stick. The menu lists the
  keys.
- Headset: a right drag turns the head. Ctrl and a drag move the right hand, Ctrl, Shift and a drag the left, and the
  wheel pushes them away or brings them near.

## In the client

`client --device phone-notch --landscape` plays as that device. The window takes its logical size and the interface its
safe area. A headless run draws its physical pixels. Resizing the window past square turns the device.

With a touch screen and no mouse, the mouse is a finger, as in Studio. Keys reach the game only while a text box has the
keyboard, where they stand in for the one on the screen. The client's own shortcuts still work. A headset is refused,
because only Studio has a pose to give it.

## What a script sees

`UserInputService.KeyboardEnabled`, `MouseEnabled`, `TouchEnabled`, `GamepadEnabled` and `VREnabled` answer from the
device's inputs. `GuiService:IsTenFootInterface()` is true for a console. `VRService` gives the head and the hands. On
real hardware there is no `DeviceProfile`, and the answers come from the devices themselves.

## From a tool

`device_emulation` reads or sets the device, in Studio for one viewport and in the client for the window. It answers
with the canvas, the safe area and every preset's id. `emulate_touch` puts fingers on that canvas, in its pixels. The
client's `screenshot` has the device's own size.

## Rules for a change

- Every decision is a free function over plain values in `DeviceEmulator.cpp` and `DevicePresets.cpp`, so the tests
  reach it. The panel only shows them.
- A finger is a made-up finger event through the same `input::Translator` as a real one. Do not write `TouchState`
  directly: the game, its signals and its touch controls must see what a phone would send.
- A finger belongs to the panel it landed on. Playing another panel lifts it.
- `DeviceProfile` is written before the body arrives, because a control script picks its scheme at the start.
- The head is laid on the camera for the picture only. The camera that scripts own does not move.
- A preset names a class of device and not a product.

## Limits

- No lens distortion. Each eye has an even field of view, and a real headset's runtime gives its own.
- Not the speed of the device. Native resolution shows what the pixels cost on this graphics card.
- Positions of the head and hands are in studs of 0.28 m.

More headset classes, trackers, suits, gaze and fingers are
[planned](../system-plans/input.md#emulator-more-headset-classes-and-body-devices).

## Where the code is

| Step | Code |
|---|---|
| Catalogue, and the mouse as fingers | `mono.client/include/client/DevicePresets.hpp` |
| The client | `mono.client/include/client/EmulatedDevice.hpp` |
| Studio's decisions: canvas, pad, headset, eyes | `mono.studio/include/studio/DeviceEmulator.hpp` |
| Menu and guides | `mono.studio/src/DeviceEmulatorPanel.cpp` |
| Inputs into the played world | `Editor::DrivePlayer` in `mono.studio/src/Players.cpp` |
| What a world is told | `mono.engine/scene/include/engine/scene/characters/Device.hpp` |
