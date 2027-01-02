---
name: atomic-ui
description: Game interfaces in the Atomic engine - screen, surface and billboard GUI, layouts, flex, styles, bindings, virtual lists, text, fonts, safe areas, viewport frames and localization. Use when building, testing or debugging a game's interface or translating it.
---

# Interfaces

The game's interface is the instance tree of the `gui` module. A server authors a `ScreenGui`
and replicates it, and each client lays out and draws its own `PlayerGui` copy. The `ui` module
is Studio's Dear ImGui toolkit: do not build game interfaces with it.

## Where an interface goes

| You want | Use | Facts |
|---|---|---|
| On the screen | `ScreenGui` in `StarterGui`, or in `PlayerGui` from a client | `ResetOnSpawn` recopies it. `DisplayOrder` orders screens, `ZIndexBehavior` orders inside one. |
| On a face of a part | `SurfaceGui` (`Adornee`, `Face`) | `SizingMode`: `FixedSize` with `CanvasSize`, or `PixelsPerStud`. Also `MaxDistance`, `LightInfluence`, `Brightness`, `AlwaysOnTop`. |
| Facing the camera over a thing | `BillboardGui` | `Size`, `StudsOffset`, `ExtentsOffset`, `SizeOffset`, `DistanceStep`, `PlayerToHideFrom`, `CurrentDistance`. |
| Scale to the screen | `ScaleMode` (`Stretch`, `Fit`, `Fill`, `Integer`, `None`) with `ReferenceResolution` | On every `LayerCollector`, the base of the three above. |
| Safe areas and notches | `ScreenGui.ScreenInsets` (`None`, `DeviceSafeInsets`, `CoreUISafeInsets`, `TopbarSafeInsets`) | Also `IgnoreGuiInset`, `ClipToDeviceSafeArea`, `SafeAreaCompatibility`; `GuiService:GetInsetArea`, `GetGuiInset`, `TopbarInset`, `IsTenFootInterface`. |

## Elements

| Class | For | Facts |
|---|---|---|
| `Frame`, `CanvasGroup` | Box. The group fades and tints as one. | `GroupTransparency`, `GroupColor3`. |
| `TextLabel`, `TextButton`, `TextBox` | Read, press, type | `TextBox`: `PlaceholderText`, `Password`, `MultiLine`, `CursorPosition`, `SelectionStart`, `CaptureFocus`, `FocusLost(enterPressed)`. |
| `ImageLabel`, `ImageButton` | Pictures | `ScaleType` (`Stretch`, `Slice`, `Tile`, `Fit`, `Crop`), `SliceCenter`, `ImageRectOffset`, `HoverImage`, `PressedImage`, `ResampleMode`, `IsLoaded`, `Shader`. |
| `ScrollingFrame` | Scrolling | `CanvasSize` or `AutomaticCanvasSize`, `CanvasPosition`, `ElasticBehavior`, `AbsoluteCanvasSize`, `AbsoluteWindowSize`. |
| `ViewportFrame` | 3D inside the interface | `CurrentCamera`, a `WorldModel` child, `Ambient`, `LightColor`, `LightDirection`, `UpdateMode` (`OnChange`, `EveryFrame`, `FixedRate`, `Manual`), `ResolutionScale`, `PhysicsEnabled`. |
| `VideoFrame` | Video | See `atomic-audio-video`. |
| `ParticleEmitter2D` | Particles in pixels | [Interface particles](../../docs/engine/INTERFACE_PARTICLES.md). |

All elements are `GuiObject`: `Position`, `Size`, `AnchorPoint`, `AutomaticSize`, `Rotation`
(drawing only), `ClipsDescendants`, `ZIndex`, `LayoutOrder`, `Interactable`, `GuiState`.
Buttons are `GuiButton` (`Activated`, `AutoButtonColor`, `Modal`, `Selected`).
`GuiBase`, `GuiBase2d` (`AbsolutePosition`, `AbsoluteSize`), `GuiLabel`, `LayerCollector`,
`UIBase`, `UIComponent`, `UILayout` and `UIConstraint` are abstract bases.

## Layout and modifiers (children of the element)

| Child | Does |
|---|---|
| `UIListLayout` | Row or column: `Padding`, alignments, `Wraps`, `HorizontalFlex`, `VerticalFlex`, `ItemLineAlignment`. |
| `UIGridLayout` | Equal cells: `CellSize`, `CellPadding`, `FillDirectionMaxCells`, `StartCorner`. |
| `UITableLayout` | Rows and cells: `FillEmptySpaceColumns`, `FillEmptySpaceRows`. |
| `UIPageLayout` | One page at a time: set `CurrentPage`; `Animated`, `Circular`, `TweenTime`. No `Next` or `JumpTo`. |
| `UIFlexItem` | On the item: `FlexMode` (`None`, `Grow`, `Shrink`, `Fill`, `Custom`), `GrowRatio`, `ShrinkRatio`. |
| `UIPadding`, `UIScale` | Inner space; scales the element with its text. |
| `UIAspectRatioConstraint`, `UISizeConstraint`, `UITextSizeConstraint` | Ratio, pixel limits, limits for scaled text. |
| `UICorner`, `UIStroke`, `UIGradient` | Rounding, outline (`ApplyStrokeMode` `Contextual` or `Border`), color and transparency ramp. |
| `UIMask` | Clips the element and its children to a rounded rectangle. |
| `UIDragDetector` | Drag: `DragStyle` (plane, line, rotate, `Scriptable`), `BoundingUI`, `ResponseStyle`; `DragStart`, `DragContinue`, `DragEnd`. |
| `UIModalScope` | While `Enabled`, input stays inside the parent. |

A `GuiObject` can carry most of these itself, behind a mode: `ArrangeMode` (list or grid),
`PaddingMode`, `CornerMode` (`Rounded`, `Pill`), `OutlineMode`, `SizeLimitMode`, `AspectMode`,
`ScaleFactor`. The element's own setting wins over a matching child.

## Styles, bindings, animation, virtual lists

| You want | Use | Facts |
|---|---|---|
| Shared colors and numbers | `UITheme` chosen by `ScreenGui.Theme`, `UIStyle` rules under elements | Order: theme, class rules, local rule, direct property. Rules can require hover, press, focus, selected, disabled or invalid. Tokens have no script property: author them in Studio's UI Authoring panel. |
| Text that follows an attribute | `UIBinding` under a label | `SourcePath` is instance names from the top (`Workspace/Post`), `Attribute` a string attribute, `Target` only `Text`, `Fallback`; read `Valid`, `Value`. |
| A saved interface animation | `UIAnimation` | Scripts set `Playing` and `StartTime` only; tracks are authored in Studio. At most 16 tracks of 16 keys. |
| Tween from code | `TweenService`, `TweenPosition`, `TweenSize` | |
| A very long list or grid | `UIVirtualCollection` under a `ScrollingFrame`, `SetVirtualPage(first, extentBefore, records, revision)` | First GuiObject child is the row template. A page holds up to 4096 records, 64 fields each, 1 MiB. In the template, `UIBinding.SourcePath = "$item.Field"` also drives `TextColor3`, `BackgroundColor3`, `Image` and their transparencies. Grid and measured heights are authored, not script properties. |

## Text and fonts

| You want | Use |
|---|---|
| Faces | `Font`: `Regular`, `Bold`, `Italic`, `Code`. Four packaged faces: Latin, Greek and Cyrillic. Other scripts show missing glyphs. |
| Fit | `TextScaled`, or `TextFitMode` (`Overflow`, `Wrap`, `Scale`) with `TextFitMin`, `TextFitMax`; `TextWrapped`, `TextTruncate`; read `TextFits`, `TextBounds`. |
| Rich text | `RichText` with `<b> <i> <u> <s> <br/> <font color size transparency face>`. Bad markup shows literally. `ContentText` is the plain result. |
| Typewriter | `MaxVisibleGraphemes` |
| Shaping and direction | `OpenTypeFeatures` (errors in `OpenTypeFeaturesError`), `TextDirection` (`Auto`, `LeftToRight`, `RightToLeft`). |

## Translation

| You want | Use |
|---|---|
| The words | A `LocalizationTable` under `ReplicatedStorage` or `LocalizationService`: `SetEntries`, `SetEntry`, `SetEntryValue`, `GetEntries`, `SourceLocaleId`, CSV in `Value`. |
| A translated label | `LocalizationKey`, or its own `Text` is looked up (`AutoLocalize`). `SetLocalizedNumberArgument` and the date and string forms fill `{name}`. |
| Words in a script | `LocalizationService:GetTranslatorForPlayerAsync` or `GetTranslatorForLocaleAsync` gives a `Translator`: `FormatByKey` (raises on a missing key), `Translate`. |
| The player's language | `LocalizationService.LocaleId`, written by a client script only. |
| A table of its own for one screen | `RootLocalizationTable` |

Plural, select, number and date forms, and limits: [LOCALIZATION.md](../../docs/engine/LOCALIZATION.md).

## Rules that catch mistakes

- GUI input signals reach the client only. A server `Script` that connects one gets a warning.
- Read `AbsoluteSize` after layout. `UIListLayout` and `UIGridLayout` have no `AbsoluteContentSize`: use `AutomaticSize`.
- There is no `TextService`. Measure with `TextBounds` and `TextFits`.
- A server's later write to `TextBox.Text` does not reach a client that already joined.
- The `Virtual*` methods (`VirtualLeftClick`, `VirtualDragContinue`, `VirtualText`, `VirtualScroll`, `VirtualHover`) raise the input for tests. A virtual drag fires signals and does not move the element.
- To test as a player would, with a real pointer path, use `AutomationService`: see `atomic-studio-plugins`.

## Checking an interface

| Command | What it does |
|---|---|
| `just ui-lab` | Opens the `UiLab` demo in the client. |
| `just ui-check` | Captures client UI output and compares it. |
| `just ui-test` | The UI lab contract suite. |
| `just ui-live-check` | Drives the lab through native desktop input. |

In Studio, the device emulator shows screens and safe areas, and UI Authoring edits styles,
bindings and animation.

## Examples

- [Menu.client.luau](examples/Menu.client.luau), with its scene [Menu.luau](examples/Menu.luau): list, flex, modifiers, input raised from script.
- [VirtualList.luau](examples/VirtualList.luau): 10000 rows from one template.
- [WorldSigns.luau](examples/WorldSigns.luau): surface and billboard signs, translation, a binding.

## Read next

- Demos: `Interface` (world panels, billboards, viewport), `InterfaceEffects`, `UiLab`, `UiTextVisual` (text rendering fixture), `Localization` (five languages).
- Source: `mono.engine/gui/AGENTS.md`, headers in `mono.engine/gui/include/engine/gui`.
- Related: `atomic-studio-plugins` (dock widgets use these classes).
