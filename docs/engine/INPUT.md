# Input

How a key, a click or a mouse move gets from the OS to a GUI element and to a
script, in the shipped client and in a Studio viewport. Named actions, bindings and
contexts are in [INPUT_ACTIONS.md](INPUT_ACTIONS.md).

## The path

```
                     SDL event (key, mouse, wheel, text, pad)
                                     |
           +-------------------------+--------------------------+
           |  client                                            |  Studio
           v                                                    v
   input::Translator                                  ImGui io          input::Translator
   (Client::Input)                                    (keys, mouse,     (PlayedInput)
     |  State(): keys held, mouse, buttons             text, pads)        |  State(): every key held
     |  PendingPresentation(): ordered key presses,      |                |
     |    text edits, click samples, wheel               |                |
     |                                                   |                |
     |                 one canvas per frame              |                |
     v                                                   v                |
  +----------------------------------------------------------------+     |
  |  client::GuiFrameInput      (mono.client/include/client/GuiInput.hpp)  |
  |    Pointer (level)   Samples   KeyPresses   Controllers   Edits  |     |
  +----------------------------------------------------------------+     |
     |                                                                    |
     v                                                                    |
  RouteGuiKeyboard         key and pad navigation, then typing            |
  RouteGuiPointerFrame     each click sample, then the pointer level      |
     |   (RouteGuiFrame = both, in that order)                            |
     v                                                                    |
  gui::Router  ->  hover, press, Activated, InputBegan, TextBox focus     |
     |                                                                    |
     v                                                                    |
  GuiFrameEvents (Typed, Semantic, Pointer)                               |
     |                                                                    |
     v                                                                    v
  Runtime::DeliverGuiEvents  (queued)        scene::InputState in the world
     |                                         client: WriteInput
     |                                         Studio: DrivePlayer (selected viewport only)
     v                                                    |
  next tick's Heartbeat  ------------------------------->  PumpInput
     GuiButton.Activated, MouseEnter ...                    UserInputService.InputBegan / Ended,
                                                            InputChanged, bound actions
```

`Client::WriteInput` and `Editor::DrivePlayer` end with
`inputactions::FeedInputActions`, which gives the same frame's input to the
world's named actions.

## Rules

- A `GuiObject`'s `InputBegan`, `InputChanged` and `InputEnded` hand over an
  `InputObject` in canvas pixels. A wheel turn goes to the element under the
  pointer and then to each `GuiObject` above it. `Activated` takes no argument,
  because a key can activate a button too.
- A right click on an element fires `MouseButton2Click`, unless a node canvas
  took the press.
- Hover follows the mouse into any Studio viewport. It needs no click first.
- A press, keys and typing go to the selected viewport only. Clicking a
  viewport selects it in the same frame as the press.
- ImGui chrome over a viewport takes the pointer away from the game GUI.
- The GUI list is compiled with the previous frame's hover and press, so a
  shade change is drawn one frame after the move that caused it. A viewport
  whose list changed under interaction is drawn next, ahead of the panels'
  turn order.
- Typing reaches a `TextBox` only when the viewport shows it. Escape cancels
  only such a box.
- Every key reaches scripts. Studio copies the translator's keys into the
  played world; it does not filter them.
- Pointer routing happens on the frame the input arrives, against the list
  compiled that frame. Nothing is queued against an older frame.

## A click, a SurfaceGui and a held tool

A left press goes to the first of these that takes it, and that one keeps it
until the button comes up:

1. An element of a `ScreenGui`.
2. An element of an `Active` `SurfaceGui` or `BillboardGui` the pointer can see.
   An opaque part with a collider in front of it blocks the pointer, unless the
   canvas is `AlwaysOnTop` or the part belongs to the player's own character.
   The ray does not cross portals.
3. The `Tool` the local player's character holds, which fires `Tool.Activated`,
   and `Tool.Deactivated` on the release.

A held tool comes before a `SurfaceGui` when the character is further from it
than `SurfaceGui.ToolPunchThroughDistance`. The distance is in metres, from the
character's root to the closest point of the canvas. The default is 0, so every
such click uses the tool. A `BillboardGui` has no such property and keeps its
clicks.

`Tool.Enabled` off wastes the click rather than giving it to the `SurfaceGui`.
`Tool.ManualActivationOnly` takes the tool out of the decision.

`render::RouteGuiPointer` and `render::RouteHeldTool` decide. Both hosts reach
them through `client::RouteGuiPointerFrame`.

The use is heard at once by a `LocalScript`. It also crosses to the server as
`game::PlayMessage::ToolActivation`, where `scene::AcceptToolActivation` checks
that the sender's own character holds the tool, that it is enabled, and that the
player is under 20 uses a second. `Tool:Activate()` and `Tool:Deactivate()` on a
client take the same route. Called on the server they are heard on the server
only.

## Input made by a script

`AutomationService` scripts queue clicks and keys in `scene::AutomationState`.
`input::AutomationDriver` feeds them to the same `input::Translator`, so all of
the above holds for them. [AUTOMATION.md](AUTOMATION.md) has the rules.

## Where the code is

| Step | Client | Studio |
|---|---|---|
| SDL to translator | `Client::PumpEvents` | `Editor::PumpEvents` |
| Frame input for the GUI | `Client.cpp`, presentation step | `Editor::DrawViewportGui` (pointer), `Editor::RouteViewportGuiKeyboard` (keys, from ImGui) |
| Routing | `client::RouteGuiFrame` | `client::RouteGuiPointerFrame`, `client::RouteGuiKeyboard` |
| Keys to the world | `Client::WriteInput` | `Editor::DrivePlayer` |
| Scripted input | `Client::DriveScriptInput` | `Editor::DriveScriptInput` |
| Tool uses to the authority | `Client::SubmitToolActivations` | `PlayLink::StepMany` |
| Script signals | `PumpInput`, `PumpGuiEvents` in the script runtime | same |

Studio reads its keyboard and text from ImGui, because ImGui owns SDL text
input there and spreads a fast press over two frames. The client reads its
translator. Both build the same `GuiFrameInput` and route through the same
functions.
