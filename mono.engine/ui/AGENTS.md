# ui - module invariants

L12, `client` tier. The Dear ImGui integration, and the only target that links it.
It is the editor's toolkit. A game's interface is `gui`.

## Boundaries

- Nothing in `mono.engine` depends on `ui`. It implements
  `render::FrameOverlayHook`, and `render` does not know about it. The tier check
  does not catch a `client` module reaching for it.
- Studio keeps Dear ImGui until `gui` can draw a property grid. Do not move half of
  the editor over.
- `gui` and `ui` share validated font bytes and shaped glyph positions, not layout.
  `PaintGui` takes a `gui::DrawList` and an `ImDrawList`, with no store and no tree.
  It may be coarser than the client painter, but never disagree about where an
  element is.
- `EncodedImages` finds the draws of textures the device decodes from sRGB and draws them
  with a pipeline that encodes them again. Marked draw data is recorded through its
  `RecordDrawData` only, detached windows too.
- Do not port `render::OverlayImage`'s panels here. They must work when the renderer
  is broken, and ImGui is drawn by that renderer.

## The frame

- Make `ImGui::` calls only between `Interface::Begin` and `Interface::End`.
  Outside, they use consumed frame data and crash somewhere else.
- The renderer calls `Prepare` and `Record` after `End`. Do not call them yourself.
- Uploads go in `Prepare` and draws in `Record`. SDL refuses a copy pass inside a
  render pass, and a mistake shows only when a buffer first grows.
- `Initialise` refuses without a window. That is normal for a headless program, so
  never turn it into an abort.
- Shaped glyphs go into one atlas region reserved before the first frame. Do not
  repack the atlas while vertices are being recorded.

## State

- Selection, scroll and panel state stay here. They never go in a store, a bus or a
  snapshot.
- A panel reads what the store owns every frame. A cached name is wrong after a
  rename.
- `MemoryGraphPanel` and `FlameBars` are for every program's profilers. They draw what they
  are given and read no world, renderer or clock.
- Studio chrome is its own presentation layer. Its signature may dirty the Studio
  composition and never a viewport's scene image or the game's compiled interface.
- The signature covers commands and resources, not texture handles whose number can
  change with the same pixels.

## Style

- Colours live in `Theme.cpp`. Use no literal colour at a point of use.
- Ask for a font by role (`Typeface::Monospace`). The families are one table,
  `FAMILIES`.
- Scope a `ScopedFont` to the run of text, inside its window. One still pushed at
  `ImGui::End` asserts at the end of the frame and names neither window nor font.
