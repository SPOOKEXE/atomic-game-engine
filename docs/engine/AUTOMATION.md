# Automation

How a client script plays the game the way a person does: it looks at the
screen, moves the mouse and presses keys. Use it for an AI that plays, for a
tutorial that shows the way, and for a test that plays through a level.

`builtin_demos/Autoplay/Autoplay.luau` is the working example. A
script presses Start, walks a small course, jumps the hurdles, collects four
coins and claims the prize, and calls nothing of the game while it does.

## The path

```
AutomationService:Click(button)          any client script, Luau or JavaScript
        |
        v
scene::AutomationState                   the world's queue, in tick order
        |
        v
input::AutomationDriver                  once a frame: what is due, or a cancel
        |
        v
input::Translator                        where a real mouse and keyboard arrive
        |
        v
GUI, UserInputService, actions, character movement
```

There is no second way in. The control server's `input` tools build the same
events with the same function, `input::BuildAutomationEvent`. The game cannot
tell a script from a person, and a script reaches what the person reaches:

- The client's own keys, its settings menu and its debug panels do not hear a
  script.
- In Studio only the played panel that has the focus does. ImGui, and so every
  button of the editor, never hears a script.
- Nothing is sent to the operating system. The person's own mouse pointer does
  not move.

## Who may use it

A game's client scripts, such as a `LocalScript`. The
host grants `ScriptCapabilities::Automation`. A server and a plugin do not have
it, and `game:GetService("AutomationService")` raises there.

## The player stays in charge

While a script plays, the client says so at the bottom of the picture, and
Studio at the top of the panel. **F11** stops every script at once, lets go of
all it holds, and refuses more until F11 is pressed again. The key is an action
in both programs, so it can be bound to something else. In a browser it is **L**. `--no-script-input`
starts the client with automation refused.

Everything is also let go when the window or the panel loses the focus, when the
client's settings menu opens, when the world is left, and when Studio stops the
session. A script that ends, or is destroyed, lets go of what it holds itself.

A named action hears the script and the person as one player. It starts with the
first of them to press a key and ends when nobody holds it. A release completes the
action. When the input is taken from a script, by F11, by a lost focus or because the
script ended, the action it held reads `Cancelled`, once.

`OnStopped` fires with the reason, so that a script forgets what it thought it
was holding.

## Asking for input

```lua
local AutomationService = game:GetService("AutomationService")

local taken, why = AutomationService:Click(button)
AutomationService:HoldKey(Enum.KeyCode.W, 1.5)
AutomationService:TapKey(Enum.KeyCode.Space)
AutomationService:WaitUntilIdle()
```

| Method | What it does |
|---|---|
| `MoveMouse(point)`, `MoveMouseBy(delta)` | Moves the pointer. The second is what turns a camera that hides it. |
| `Click(target?, button?)` | Presses, and lets go one tick later. The target is a point, a `GuiObject`, or nothing for where the pointer is. |
| `MouseDown(button?)`, `MouseUp(button?)`, `Scroll(notches)` | The buttons and the wheel. |
| `KeyDown(key)`, `KeyUp(key)`, `TapKey(key)`, `HoldKey(key, seconds)` | Keys, and gamepad buttons from `Enum.KeyCode.ButtonA` on. |
| `TypeText(text)` | Into the text box that has the keyboard. |
| `SetThumbstick(stick, value)` | Holds a stick until it is set again. |
| `TouchTap(point, finger?)`, `TouchDrag(from, to, seconds, finger?)` | Fingers 0 to 9. |
| `ReleaseAll()` | Forgets what this script asked for and lets go of what it holds. |

A point is in pixels from the top left of the screen, as
`UserInputService:GetMouseLocation` counts them.

A request answers `true`, or `false` and why:

| Reason | Meaning |
|---|---|
| `NoHost` | No client shows this world. |
| `StoppedByUser` | The player pressed F11. |
| `NotFocused` | The window, or this panel, does not have the input. |
| `QueueFull` | 256 inputs are waiting in this world. |
| `RateLimited` | 64 requests were made in this tick. |
| `OutsideViewport` | The point is not on the screen. |
| `NotVisible` | The GUI object cannot be seen. |

A wrong argument raises, as in any service.

## Order and time

Requests start in the order a script makes them. A press and its release are one
tick apart or more, so every tick sees the key down, also when the picture is
slower than the world. Requests on one control wait for each other. Requests on
different controls overlap: a `HoldKey` on `W` and a `TapKey` on `Space` are a
running jump. The mouse and `TypeText` count as one control, so text typed after
a click arrives after it.

A hold or a drag lasts 3600 ticks at most, and one `TypeText` carries 1024 bytes
at most.

## Looking

| Method | Answer |
|---|---|
| `GetViewportSize()` | The size of the screen. |
| `FindGui(query, root?)`, `FindAllGui(query, root?)` | Elements that can be seen, the front one first. |
| `GetInteractiveGui(root?)` | Every element a press does something to. |
| `GetGuiPoint(gui)`, `GetGuiAtPoint(point)` | Where an element is, and what a press at a point goes to. |
| `WorldToScreen(position)` | The pixel, whether it is on the screen, and how far in front of the camera. |
| `GetWorldAtPoint(point, distance?)` | The first thing behind a pixel, as a `RaycastResult`. It looks through the player's own character. |
| `GetVisibleParts(options?, root?)` | The parts in view and how far each is, nearest first. |
| `GetCharacterState()` | Position, velocity, state, health and more of the player's own character. |
| `GetHeldInput()` | What is held now, by a script or by the person. |
| `GetStatus()` | Whether requests are taken, and what waits. |

A query is a name, or a table in which everything given has to match:

```lua
AutomationService:FindGui({ Class = "TextButton", TextContains = "Play", Interactive = true })
```

`GetVisibleParts` answers with 64 parts within 512 studs unless told otherwise.
It tests a sphere around each part, so a part just outside the picture may be in
the list. `Unobstructed = true` also drops the parts whose middle is behind
another part. That costs one ray for each part, so keep `MaxParts` small.

A script cannot read the pixels of the picture.

## Waiting

`WaitForGui(query, seconds, root?)` yields until an element matches, and answers
`nil` when the time is up. `WaitUntilIdle(seconds?)` yields until everything this
script asked for has been fed and the game has had a tick to react. It answers
`false` when the time ran out or automation was stopped.

## JavaScript

The same service, with the same names. A method that answers more than one value
answers an array:

```js
const Automation = game.GetService("AutomationService");
const [taken, why] = Automation.TapKey(Enum.KeyCode.Space);
```

## Tests

A headless test needs no window: `input::AutomationDriver` feeds an
`input::Translator` directly. `mono.client/tests/e2e/Autoplay.cpp` plays the whole
example that way.
