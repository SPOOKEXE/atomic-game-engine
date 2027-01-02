# Game UI: what is left

**Status: no version set. Layout, shaped text, styles, localization, focus, virtual lists, retained targets, documents
and the Studio panel are built. Open: a game's own fonts, real text editing, authored accessibility, navigation, wider
bindings, styles and animation, effects, canvas tools and a Figma import. Checked against 5c03d76bb on 2027-01-02.**

How the built part works is in `mono.engine/gui/AGENTS.md`, `skills/atomic-ui/SKILL.md` and
[LOCALIZATION.md](../engine/LOCALIZATION.md).

## Rules that bind what is left

1. `gui` stays shared and headless. It includes no renderer, window or native accessibility code.
2. One pass owns each derived answer. Nobody else measures text or works out a rectangle.
3. No hidden entities. A pooled row is not a lasting identity for a script.
4. No script runs inside layout, style, localization or binding.
5. Facts of one viewer never replicate: rectangles, hover, focus, glyphs, scroll easing, accessibility settings.
6. Every count, depth, string and size from a file or the net has a cap, checked before memory is taken.
7. A property set on the instance wins over every style.
8. Animation is for show. It never steers gameplay, and gameplay never reads a drawn frame.
9. A simple interface stays simple. Nobody needs styles, data or templates to place a button.

## Bad code to mend first

- `mono.engine/gui/include/engine/gui/Typing.hpp:26-29` says there is no `Delete` and no `Home` because
  `scene::KeyCode` has neither. `mono.engine/scene/include/engine/scene/characters/Input.hpp:132-135` has both, and
  `mono.engine/input/src/Translate.cpp:182-185` maps them. The stated reason for a missing feature is no longer true.
- `mono.studio/src/UiAuthoring.cpp:163` offers the style state `Invalid`. Nothing sets that state, so a rule made for
  it never applies. Either let a control be marked invalid (see Styles) or take the choice away.
- `UIAnimation` markers are edited, saved and sent, and nothing fires them (`mono.engine/gui/src/Animation.cpp:239`).
  An author can make one and wait forever.

## T: text

**T1. A game's own fonts.** Four packaged faces cover Latin, Greek and Cyrillic. `AssetKind::Font` exists, but the
client only loads the bundled package (`mono.client/src/Client.cpp`), so other scripts show missing glyphs.

- A font is an asset named by text, never a platform font. A machine's own fonts would change the layout.
- Fallback order is declared and the same on every machine.
- Bytes are verified before a font parser sees them. The caps in `ShapedText.hpp` stay: 16 MiB a face, 32 MiB a
  package, 32 faces.
- Layout never depends on what is in the glyph atlas.
- Arabic and Chinese, Japanese and Korean need packaged faces. Open: which ones, by licence, size and coverage.

Gate: one game shows Arabic, Hindi and Japanese from its own files, and the headless layout equals the drawn one.

**T2. Editing in a `TextBox`.** Today: type, erase backwards, submit, one caret step left or right. Missing:

- Delete, Home, End, steps by word, up and down between lines, each also with selection
- clipboard: copy, cut and paste, through the host and not in `gui`
- undo and redo for the field, bounded, grouped by typing run and by composition
- a largest length, counted in graphemes, which a paste also meets

Steps follow graphemes and the visual order of mixed directions. Gate: one test drives mixed Arabic and English
through every command, and undo returns each state.

## A: accessibility

The semantic tree, its audit and the native adapter of the client exist. Missing:

- **A1. Authored meaning.** Accessible name and description, role, heading level, "labelled by", live region, and a
  range with least, most and step. Today there are five roles (text, button, text field, image, group), and an image
  button without text is read by its instance name.
- **A2. Actions.** Increase, decrease and dismiss, sent through the same router as a pointer.
- **A3. Native focus.** It follows only a focused `TextBox`. A pad or key selection is only marked as selected, so a
  screen reader is not led to it (`mono.client/src/Accessibility.cpp`, `BuildTree`).
- **A4. Audit.** It finds missing names, small targets and doubled names. Add contrast, focus traps, controls nobody
  can reach, and movement that ignores reduced motion.
- **A5. Settings of the person.** Reduced motion, a contrast theme, focus strength and hold times reach styles and
  animation as viewer-local inputs. [Escape menu](escape-menu.md) owns the page that sets them.
  [Game feel](camera-and-feel.md) owns camera motion, shake and flashes.
- **A6. Studio.** Its played views have no adapter.

Gate: a screen reader walks, sets and leaves a settings page made only of ordinary instances.

## N: navigation and input

- **N1.** A stick moves the selection, and a held direction repeats. Today only arrows, D-pad, Return, Space and the
  confirm and back buttons are mapped (`mono.client/src/GuiActions.cpp`).
- **N2.** Page up and down, home, end, next and previous tab, as named actions.
- **N3.** A selection outside its scrolling frame is scrolled into view.
- **N4.** Pan, pinch and long press on a `GuiObject`. Today only `UserInputService` has them.

Gate: one input trace gives the same selections twice, in a virtual list of a million rows too.

## L: layout and direction

- **L1.** Alignment by start and end, and mirroring that a tree opts into. Text direction already works, the layout is
  not mirrored. Never mirror a tree that did not ask.
- **L2.** Smallest and largest size of a touch target in millimetres, from the display profile.
- **L3.** A note in Studio when two layout modifiers fight or one appears twice.
- **L4.** A choice to snap to whole pixels.
- **L5.** Script properties for the grid and the measured heights of a virtual collection.
- **L6.** Not checked: a cap on all GUI instances and collectors of one world.

## B: binding

`UIBinding` reads one text attribute into `Text` (`mono.engine/gui/src/Binding.cpp:170`). Virtual templates already
fill colours, images and transparency from row fields. Missing for ordinary trees:

- typed targets beyond `Text`, and sources that are a property path, number, colour or bool
- declared conversions and one bounded format expression
- two-way binding for inputs, where a write carries the revision it came from so that it cannot echo

A binding names its source and its authority. It cannot write what the viewer may not write. A cycle is refused with
its path, and a missing source shows the declared fallback.

## S: styles and animation

- **S1.** Values are colours and numbers only, for six properties (background, text and image colour and transparency).
  Add fonts, text size, insets, corners, strokes and images by name.
- **S2.** Script access to tokens, rules and animation tracks. Today only Studio can make them.
- **S3.** Changes between states can take time, as presentation only, and are cut short under reduced motion.
- **S4.** Markers fire an event after the frame's answers are published, once for each crossing.
- **S5.** A control can be marked invalid by a script, with a message for the semantic tree.

## E: effects and nested views

- **E1.** Blur, shadow, blend and colour effects on a canvas group, from a fixed list and with a cap on area and count.
- **E2.** Masks from an image's alpha. Today a mask is a rounded rectangle, at most 8 deep.
- **E3.** A `ViewportFrame` inside another is skipped. If it is ever drawn, one frame late and counted in the same
  budget.
- **E4.** Pointers into the small world of a `ViewportFrame`. Needs a review first of who owns what it touches.

## D: Studio

- **D1. Canvas tools.** Today: move, and resize by one corner, for one element. Missing: all handles, several elements
  at once, snapping, guides, rulers, align and distribute, anchor, rotation and padding handles.
- **D2. Overlays.** Flex lines, clips, scroll areas and focus order.
- **D3. Language checks.** Two locales side by side, made-up longer text, and a list of unused keys.
- **D4. Importers.** Figma, through the checked UI document. It lists what it cannot carry. HTML never becomes the
  runtime model.
- **D5. Studio's own panels on this system.** None moved yet. One at a time, and only once retained controls match:
  tables, editing, docking, focus and accessibility. Each move deletes its old path, so no panel has two widget systems.

Gate for D1: every drag is one undo step and edits the real tree, and Play shows the same result.

## Order

T2, A1 to A3 and N1 to N3 first: they touch every game with a menu. Then T1. Then L1, S and B. E and D follow demand.

## Open decisions

- Which packaged faces join the first-party fonts (T1).
- Which Studio panel moves first (D5). It should use tables, focus, editing and docking, and be small.
- Whether a small static HTML import is worth its upkeep, once Figma import has proved the path.

## Refused

- A browser, a DOM or a general CSS engine as the game's interface.
- A second, immediate-mode interface API beside the instance tree.
- Platform fonts as a silent substitute.
- Shaders, masks, blur or nested views without a cap.
- Sending pictures of an interface in place of its instances.
- Turning every Studio panel over at once.
- `Next`, `Previous` and `JumpTo` on `UIPageLayout`. Setting `CurrentPage` does the same and can be saved and sent.
