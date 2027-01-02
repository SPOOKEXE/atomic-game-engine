#include "LabelShaping.hpp"
#include "LayoutScratch.hpp"
#include "NodeCanvasChrome.hpp"
#include "TextShapeCache.hpp"
#include "Utf8.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/RichText.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/VirtualCollection.hpp>
#include <engine/gui/WorldLocalization.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::gui {

	namespace {
		using core::Rect;
		using core::Vector2;
		using ecs::ClassId;
		using ecs::Entity;
		using ecs::Store;

		// How deep this file will descend before deciding it is looking at a
		// cycle rather than at a UI.
		//
		// `Store::SetParent` refuses to make a cycle, so nothing should ever
		// reach this. It is here for the reason `ecs/Instances.cpp` gives about
		// its own limit: a hang with a growing allocation behind it is the worst
		// way to find out.
		constexpr int MAXIMUM_DEPTH = 256;

		// How far past the fill axis a child may land before a wrapped list
		// breaks the line.
		//
		// Three children at a third of the parent each can sum a ULP over the
		// span, and wrapping the last one onto its own line for that is the
		// bug an author cannot see. A quarter pixel is invisible at any scale
		// a UI draws at.
		constexpr float WRAP_TOLERANCE = 0.25f;

		// The class ids this pass tests against, looked up once per process.
		//
		// **LayoutIds and not names.** `Store::IsA` is an ancestor scan over a handful
		// of integers; building a `core::Name` per node per frame would take the
		// process-wide registry's mutex once per element, which is the exact
		// cost `scene`'s `NormalIdEnum` comment measures.
		struct LayoutIds {
			ClassId Object;
			ClassId Collector;
			ClassId ScreenGui;
			ClassId SurfaceGui;
			ClassId BillboardGui;
			ClassId ViewportFrame;

			LayoutIds() {
				RegisterGuiClasses();
				Object = GuiClass("GuiObject");
				Collector = GuiClass("LayerCollector");
				ScreenGui = GuiClass("ScreenGui");
				SurfaceGui = GuiClass("SurfaceGui");
				BillboardGui = GuiClass("BillboardGui");
				ViewportFrame = GuiClass("ViewportFrame");
			}
		};

		const LayoutIds &LayoutClasses() {
			static const LayoutIds ids;
			return ids;
		}

		// The containers a collector may draw from, by name.
		//
		// **Names rather than class ids, and that is this module's existing
		// arrangement rather than a shortcut.** `Workspace`, `StarterGui` and a
		// player's `PlayerGui` are `scene`'s services, and `gui/AGENTS.md`
		// refuses an edge to `scene` - the same refusal that made
		// `SurfaceGui::Face` re-declare `NormalId`'s six members here, "pinned
		// by a test at each end, which is the arrangement `DefaultMaterial`'s
		// duplicated 'Plastic' already uses".
		//
		// So these three strings are duplicated from `scene/Services.cpp` and
		// `gui/tests/Layout.cpp` pins them against it. A rename on either side
		// fails a test rather than silently drawing nothing, which is the
		// failure this shape is chosen to make loud.
		struct LayoutContainers {
			core::Name Workspace{WORKSPACE};
			core::Name StarterGui{STARTER_GUI};
			core::Name PlayerGui{PLAYER_GUI};
			core::Name PluginGuiService{PLUGIN_GUI_SERVICE};
		};

		const LayoutContainers &LayoutRoots() {
			static const LayoutContainers names;
			return names;
		}

		// Whether a collector sits somewhere it is allowed to draw from.
		//
		// **Roblox's rule, and it is a containment rule rather than a style
		// one.** A `ScreenGui` parented to a `Part` draws nothing - not because
		// it is invisible but because nothing is looking at that part of the
		// tree - and an engine that drew it anyway would let an author ship a
		// game whose interface appears in the studio and not in the client.
		//
		//   - a `ScreenGui` draws from **`StarterGui`** or from a player's
		//     **`PlayerGui`**. The studio shows the first; a client shows the
		//     second, which is the copy Roblox makes when a player spawns.
		//   - a `SurfaceGui` or a `BillboardGui` draws from those *and* from
		//     **`Workspace`**, because both are attached to something in the
		//     world and the world is where that something lives, and from a
		//     plugin's **`PluginGuiService`** tree, which is never saved.
		//   - a `ScreenGui` also draws from `PluginGuiService` when no other
		//     collector holds it: that is a plugin's overlay on the viewport,
		//     Roblox's `CoreGui`. One inside a dock widget belongs to the widget.
		//   - nothing draws from inside a `ViewportFrame`. Its parts are in a
		//     scene of their own, so a nameplate on a character copied into one
		//     would hang in the world where nobody stands.
		//
		// Walked upward rather than tested against the immediate parent: a
		// `ScreenGui` inside a `Folder` inside `StarterGui` is contained, and
		// authors nest.
		//
		// @param collector The `LayerCollector` being considered.
		// @param spatial   Whether `Workspace` counts, which is true for the
		//        two collectors that hang off something in the world.
		bool Contained(const Store &store, Entity collector, bool spatial) {
			const LayoutContainers &roots = LayoutRoots();
			bool nested = false;

			for (Entity above = store.ParentOf(collector); above != ecs::NULL_ENTITY;
				 above = store.ParentOf(above)) {
				if (store.IsA(above, LayoutClasses().ViewportFrame)) return false;
				const core::Name name = store.InstanceNameOf(above);

				if (name == roots.StarterGui || name == roots.PlayerGui) {
					return true;
				}
				if (spatial && (name == roots.Workspace || name == roots.PluginGuiService)) {
					return true;
				}
				if (name == roots.PluginGuiService && store.ParentOf(above) == ecs::NULL_ENTITY) {
					return !nested;
				}
				nested = nested || store.IsA(above, LayoutClasses().Collector);
			}

			return false;
		}

		Rect FromCorner(const Vector2 &topLeft, const Vector2 &size) {
			return Rect{topLeft, Vector2{topLeft.X + size.X, topLeft.Y + size.Y}};
		}

		// The parent extents a `UDim2` resolves against, per `SizeConstraint`.
		//
		// `RelativeXX` feeding the parent's *width* to both axes is what keeps
		// a square element square as its parent changes shape - which is the
		// whole reason the property exists, and is easy to write backwards.
		Vector2 Basis(SizeConstraint constraint, const Vector2 &parent) {
			switch (constraint) {
			case SizeConstraint::RelativeXY:
				return parent;
			case SizeConstraint::RelativeXX:
				return Vector2{parent.X, parent.X};
			case SizeConstraint::RelativeYY:
				return Vector2{parent.Y, parent.Y};
			}
			return parent;
		}

		// `UDim` and `UDim2` against `span`, with the pixels grown by the `UIScale`s above.
		// The fraction is not: `span` already has them in it.
		float Pixels(const core::UDim &value, float span, float scale) {
			return value.Scale * span + value.Offset * scale;
		}

		Vector2 Pixels(const core::UDim2 &value, const Vector2 &span, float scale) {
			return Vector2{Pixels(value.X, span.X, scale), Pixels(value.Y, span.Y, scale)};
		}

		// One element's answer, asked for between two layouts.
		struct Reading {
			// The elements from the collector's child down to the one asked for.
			std::span<const Entity> Path;
			Resolved Answer;
			ScrollState Scroll;
			bool Found = false;
		};

		// What one walk of a collector carries all the way down.
		struct Pass {
			const TextResolutionRequest &Text;

			// Where the answers are written, or null for a walk that only reads.
			Store *Output = nullptr;

			// Set when the walk follows one path and writes nothing.
			Reading *Read = nullptr;

			// The element the walk must reach `depth` levels down, or null when it
			// visits every one.
			Entity Wanted(int depth) const {
				if (Read == nullptr) return ecs::NULL_ENTITY;
				const auto index = static_cast<size_t>(depth - 1);
				return index < Read->Path.size() ? Read->Path[index] : ecs::NULL_ENTITY;
			}

			bool Skips(Entity instance, int depth) const {
				return Read != nullptr && (Read->Found || Wanted(depth) != instance);
			}

			bool Answers(Entity instance) const {
				return Read != nullptr && Read->Path.back() == instance;
			}

			// Stores one element's rectangle, or keeps it when it is the one asked for.
			void Write(Entity instance, const Resolved &value) const {
				if (Output != nullptr) {
					Output->Set(instance, value);
				} else if (Answers(instance)) {
					Read->Answer = value;
					Read->Found = true;
				}
			}
		};

		// Everything the layout of a container needs from its modifiers.
		struct Modifiers {
			const Padding *Inset = nullptr;
			const ListLayout *List = nullptr;
			const GridLayout *Grid = nullptr;

			// Constraints under the `UIGridLayout` itself, which shape its cells.
			const AspectRatio *CellAspect = nullptr;
			const SizeLimits *CellLimits = nullptr;
			const TableLayout *Table = nullptr;
			const PageLayout *Page = nullptr;

			// **Which instance `Page` came off, because the motion lives
			// there.** Every other modifier is read and thrown away; this one
			// has state beside it - `PageMotion` - and `AdvancePages` writes
			// that onto the `UIPageLayout` rather than onto the container it
			// modifies. Carrying the handle is what stops `RunPages` looking
			// for it on the parent and quietly finding nothing, which is
			// exactly the shape the first draft of this had: an animation that
			// resolved correctly, was never read, and left every existing case
			// passing.
			ecs::Entity PageOn;
			const AspectRatio *Aspect = nullptr;

			// Values rather than pointers, because the element's own limits are put
			// together from a mode and what was authored.
			std::optional<SizeLimits> Limits;
			std::optional<TextSizeLimits> TextLimits;
			const Scale *Factor = nullptr;
			const PresentationState *Presentation = nullptr;

			// Read by the *parent's* list layout rather than by this node's
			// own placement - a `UIFlexItem` describes how its parent trades
			// size for the line's spare room.
			const FlexItem *Flex = nullptr;
			const VirtualCollection *Collection = nullptr;
			ecs::Entity CollectionTemplate;
		};

		// Everything one walk of a node's child list produces.
		//
		// **The walk is the expensive thing in this file, so there is exactly
		// one of them per element.** `Store::EachChild` follows an intrusive
		// `FirstChild`/`NextSibling` chain through a `std::function`, which is a
		// type-erased call and a pointer chase into another table per child -
		// and both halves of laying a node out want that list. Measuring it
		// needs its scale, aspect and limits; placing it needs its padding, its
		// layout, and the children themselves.
		//
		// Splitting those into two walks was the last structural cost in
		// `engine.gui.bench.interface`: every element in the tree was chasing
		// its child chain twice per frame, once from its parent's measure loop
		// and once from its own `Place`. Producing both answers at once is the
		// whole of this struct.
		struct Scan {
			const Pass *Walk = nullptr;

			// The modifier children, which are the ones with no `Element`.
			Modifiers Mods;

			// Every `UIScale` from the collector down to this node, multiplied
			// together. What the pixels of its padding, layout and children grow by.
			float Scale = 1.0f;

			// Where this node's `GuiObject` children sit in the arena, as an
			// index and a count rather than pointers or a span.
			//
			// **Indices, because the arena grows while this is held.** Measuring
			// a sibling appends that sibling's children, which may reallocate -
			// so anything holding a pointer into it would dangle halfway through
			// the measure loop, on trees large enough to force a reallocation
			// and not on the small ones a test builds.
			size_t ChildFirst = 0;
			uint32_t ChildCount = 0;
		};

		// One child of a container, with what the layout needs to place it.
		struct Item {
			Entity Node;
			Vector2 Size;
			int32_t Order = 0;

			// Only filled in when the container sorts by name.
			//
			// **`InstanceNameOf` reaches the process-wide name registry**, which
			// is a shared lock and a hash lookup - and `SortOrder::Name` is the
			// rarest of the three. Fetching it for every child of every
			// container on every frame paid that cost for a field two sort
			// orders never read.
			core::Name Label;

			// What measuring this child found, carried through to placing it.
			Scan Found;
		};

		// The `GuiObject` children of every node currently being laid out.
		//
		// **A stack, and the discipline is exact.** `Place` on a node marks the
		// arena, measures each of its children - which appends each child's own
		// children - places them in turn, and then releases back to the mark.
		// A child's run therefore outlives the whole measure loop, which is what
		// it has to do: the run is read when that child is *placed*, long after
		// its siblings were measured on top of it.
		//
		// `thread_local` for `ScratchAt`'s reason: a `Store` binds its owning
		// thread, so two worlds laying out at once are two threads.
		std::vector<Entity> &ChildArena() {
			static thread_local std::vector<Entity> arena;
			return arena;
		}

		// Returns the arena to where it was, however the scope exits.
		//
		// **RAII rather than a `resize` at the end, because the alternative
		// fails silently and unboundedly.** `Place` already has three early
		// returns and will grow more; one of them added below the mark and above
		// the release would leak a child run per element per frame, for the life
		// of the process. Nothing would crash, no test would fail, and the only
		// symptom would be a session that slowly ate memory - which is the worst
		// way to find out, and the same reasoning `MAXIMUM_DEPTH` gives a few
		// lines above about hangs.
		//
		// The destructor cannot be skipped, so the invariant holds by
		// construction rather than by every future edit remembering it.
		class ArenaScope {
		  public:
			explicit ArenaScope(std::vector<Entity> &arena) : Storage(arena), Mark(arena.size()) {}

			~ArenaScope() {
				Storage.resize(Mark);
			}

			ArenaScope(const ArenaScope &) = delete;
			ArenaScope &operator=(const ArenaScope &) = delete;
			ArenaScope(ArenaScope &&) = delete;
			ArenaScope &operator=(ArenaScope &&) = delete;

		  private:
			std::vector<Entity> &Storage;
			size_t Mark;
		};

		// What the element carries itself, which is read before its children.
		Modifiers OwnModifiers(const Store &store, Entity instance) {
			Modifiers out;
			const ElementModifiers *own = store.Get<ElementModifiers>(instance);
			if (own == nullptr) return out;

			if (own->Padded != PaddingMode::None) out.Inset = &own->Inset;
			if (own->Arrange == ArrangeMode::Grid) {
				out.Grid = &own->Grid;
			} else if (own->Arrange != ArrangeMode::None) {
				out.List = &own->List;
			}
			if (own->Shape != AspectMode::None) out.Aspect = &own->Aspect;
			if (own->Limits != SizeLimitMode::None) {
				SizeLimits limits = own->Size;
				if (own->Limits == SizeLimitMode::Minimum) limits.Max = SizeLimits{}.Max;
				if (own->Limits == SizeLimitMode::Maximum) limits.Min = SizeLimits{}.Min;
				out.Limits = limits;
			}
			const Label *label = store.Get<Label>(instance);
			if (label != nullptr && label->Scaled && (own->Text.Min > 1 || own->Text.Max > 0)) {
				out.TextLimits = own->Text;
				if (own->Text.Max <= 0) out.TextLimits->Max = std::numeric_limits<int32_t>::max();
			}
			if (own->Zoom.Factor != 1.0f) out.Factor = &own->Zoom;
			return out;
		}

		// Walks one node's children once, sorting them into the two things any
		// caller wants: the modifiers, and the `GuiObject`s a layout arranges.
		//
		// **The split is `Element`, and that is a rule rather than a shortcut.**
		// A `UIPadding` under a frame is a child in the tree, and a list layout
		// that stacked it would leave a blank row where the modifier was. "Does
		// it have an `Element`" is exactly what makes something a `GuiObject`,
		// so the same test that finds the children rules out all eight modifier
		// lookups for each of them - which matters because the common container
		// is a frame full of frames and eight misses against one hit is the
		// ratio in every real interface.
		Scan ScanChildren(const Store &store, Entity instance, std::vector<Entity> &arena) {
			Scan found;
			found.ChildFirst = arena.size();
			found.Mods = OwnModifiers(store, instance);

			// An element that arranges its own children ignores a layout child.
			const bool arranged = found.Mods.List != nullptr || found.Mods.Grid != nullptr;

			// One reference fits the callable wrapper without allocating per node.
			struct ChildScanContext {
				const Store &Host;
				std::vector<Entity> &Children;
				Scan &Result;
				bool Arranged;
			} context{store, arena, found, arranged};

			{
				ENGINE_HEAP_SCOPE("gui child scan");
				store.EachChild(instance, [&context](Entity child) {
					const Store &childStore = context.Host;
					// Every walk starts under a collector that is not a source, so only
					// the child itself can be one.
					if (const auto *source = childStore.Get<PlayerGuiSource>(child);
						source != nullptr && source->Active)
						return;
					std::vector<Entity> &children = context.Children;
					Scan &scan = context.Result;
					if (childStore.Get<Element>(child) != nullptr) {
						children.push_back(child);
						return;
					}

					if (scan.Mods.Inset == nullptr) {
						scan.Mods.Inset = childStore.Get<Padding>(child);
					}
					if (scan.Mods.List == nullptr && !context.Arranged) {
						scan.Mods.List = childStore.Get<ListLayout>(child);
					}
					if (scan.Mods.Grid == nullptr && !context.Arranged) {
						scan.Mods.Grid = childStore.Get<GridLayout>(child);
						if (scan.Mods.Grid != nullptr) {
							childStore.EachChild(child, [&](Entity shaping) {
								if (scan.Mods.CellAspect == nullptr)
									scan.Mods.CellAspect = childStore.Get<AspectRatio>(shaping);
								if (scan.Mods.CellLimits == nullptr)
									scan.Mods.CellLimits = childStore.Get<SizeLimits>(shaping);
							});
						}
					}
					if (scan.Mods.Table == nullptr && !context.Arranged) {
						scan.Mods.Table = childStore.Get<TableLayout>(child);
					}
					if (scan.Mods.Page == nullptr && !context.Arranged) {
						scan.Mods.Page = childStore.Get<PageLayout>(child);
						if (scan.Mods.Page != nullptr) {
							scan.Mods.PageOn = child;
						}
					}
					if (scan.Mods.Aspect == nullptr) {
						scan.Mods.Aspect = childStore.Get<AspectRatio>(child);
					}
					if (!scan.Mods.Limits) {
						if (const auto *limits = childStore.Get<SizeLimits>(child))
							scan.Mods.Limits = *limits;
					}
					if (!scan.Mods.TextLimits) {
						if (const auto *limits = childStore.Get<TextSizeLimits>(child))
							scan.Mods.TextLimits = *limits;
					}
					if (scan.Mods.Factor == nullptr) {
						scan.Mods.Factor = childStore.Get<Scale>(child);
					}
					if (scan.Mods.Presentation == nullptr) {
						scan.Mods.Presentation = childStore.Get<PresentationState>(child);
					}
					if (scan.Mods.Flex == nullptr) {
						scan.Mods.Flex = childStore.Get<FlexItem>(child);
					}
					if (scan.Mods.Collection == nullptr) {
						scan.Mods.Collection = childStore.Get<VirtualCollection>(child);
						if (scan.Mods.Collection != nullptr) {
							childStore.EachChild(child, [&](Entity candidate) {
								if (scan.Mods.CollectionTemplate == ecs::NULL_ENTITY &&
									childStore.Get<Element>(candidate) != nullptr) {
									scan.Mods.CollectionTemplate = candidate;
								}
							});
						}
					}
				});
			}

			found.ChildCount = static_cast<uint32_t>(arena.size() - found.ChildFirst);
			return found;
		}

		const PresentationOverride *Override(const Modifiers &modifiers, PresentationProperty property) {
			return modifiers.Presentation != nullptr && modifiers.Presentation->Active
					   ? modifiers.Presentation->Overrides.Find(property)
					   : nullptr;
		}

		core::UDim2 PresentationSize(const Element &element, const Modifiers &modifiers) {
			const PresentationOverride *override = Override(modifiers, PresentationProperty::Size);
			return override != nullptr && override->Value.Type == PresentationValueType::UDim2
					   ? override->Value.UDim2
					   : element.Size;
		}

		core::UDim2 PresentationPosition(const Element &element, const Modifiers &modifiers) {
			const PresentationOverride *override = Override(modifiers, PresentationProperty::Position);
			return override != nullptr && override->Value.Type == PresentationValueType::UDim2
					   ? override->Value.UDim2
					   : element.Position;
		}

		// What a container's padding takes out of each edge.
		//
		// Split out of `ContentArea` because the measure phase needs the same
		// four numbers and has no `Rect` yet - an automatically sized container
		// is being asked how big to be, so its rectangle is the answer rather
		// than the input. One function, so the two phases cannot disagree about
		// what a scale padding resolves against.
		struct Insets {
			float Left = 0.0f;
			float Right = 0.0f;
			float Top = 0.0f;
			float Bottom = 0.0f;
		};

		Insets InsetsOf(const Padding *padding, const Vector2 &size, float scale) {
			Insets out;
			if (padding != nullptr) {
				out.Left = Pixels(padding->Left, size.X, scale);
				out.Right = Pixels(padding->Right, size.X, scale);
				out.Top = Pixels(padding->Top, size.Y, scale);
				out.Bottom = Pixels(padding->Bottom, size.Y, scale);
			}
			return out;
		}

		// Declared here and defined below, because a scrolling frame's automatic
		// canvas measures its children with the same function an automatically
		// sized element does - and that function needs the layout helpers this
		// one sits above. One declaration is cheaper than moving either.
		Vector2 ContentExtent(
			const Store &store, const Scan &scan, const Vector2 &basis, int depth, std::vector<Entity> &arena
		);

		// Whether a bar's strip is taken out of the window.
		//
		// Three answers rather than two, and the third is the one worth having:
		// `Always` reserves the strip whether or not a bar is showing, which is
		// what stops a list jumping sideways the moment it grows past the frame.
		float BarInset(ScrollBarInset mode, bool showing, float thickness) {
			switch (mode) {
			case ScrollBarInset::None:
				return 0.0f;
			case ScrollBarInset::ScrollBar:
				return showing ? thickness : 0.0f;
			case ScrollBarInset::Always:
				return thickness;
			}
			return 0.0f;
		}

		// One thumb's rectangle along a track.
		//
		// **The length is the window's share of the canvas and the position is
		// the scroll's share of the travel**, which is the only pair of rules
		// under which a thumb at the bottom of its track means the canvas is at
		// the end of its range. Floored at the bar's own thickness so a very long
		// canvas still leaves something grabbable, or at the whole track where the
		// frame is smaller than that.
		//
		// @return The offset along the track and the thumb's length.
		std::pair<float, float>
		ThumbAlong(float track, float window, float canvas, float scrolled, float thickness) {
			const float length = canvas > 0.0f
									 ? std::clamp(track * window / canvas, std::min(thickness, track), track)
									 : track;
			const float travel = std::max(track - length, 0.0f);
			const float range = std::max(canvas - window, 0.0f);
			const float offset = range > 0.0f ? travel * std::clamp(scrolled / range, 0.0f, 1.0f) : 0.0f;
			return {offset, length};
		}

		// The rectangle a container's children are placed inside.
		//
		// The container's own rectangle less its padding, or for a scrolling frame
		// the canvas less its padding, moved by the scroll. The bars sit on the
		// frame's own edges and the padding scrolls with the content.
		//
		// **It also produces the frame's `ScrollState`, and that is deliberate
		// rather than convenient.** The canvas extent, the window after the bars
		// are inset, and the two thumb rectangles are all the same arithmetic
		// this function already does to place the children - and three consumers
		// need them: a script, the compile's bars and the router's drag. Working
		// them out a second time somewhere else is the failure `Resolved` exists
		// to refuse, and here it shows up as a thumb you can see and cannot grab.
		//
		// @param state Filled when `instance` scrolls, untouched otherwise.
		// @return Whether `state` was written.
		bool ContentArea(
			const Store &store,
			Entity instance,
			const Rect &own,
			const Modifiers &modifiers,
			const Scan &scan,
			int depth,
			std::vector<Entity> &arena,
			Rect &out,
			ScrollState &state
		) {
			const Vector2 frame = own.Size();
			const Vector2 origin = own.Min;
			const Insets insets = InsetsOf(modifiers.Inset, frame, scan.Scale);
			const Vector2 inset{insets.Left, insets.Top};
			const Vector2 padding{insets.Left + insets.Right, insets.Top + insets.Bottom};

			const Scrolling *scrolling = store.Get<Scrolling>(instance);
			if (scrolling == nullptr) {
				out = FromCorner(origin + inset, frame - padding);
				return false;
			}

			const auto axes = static_cast<uint8_t>(scrolling->Direction);
			const bool scrollsX = (axes & static_cast<uint8_t>(ScrollingDirection::X)) != 0;
			const bool scrollsY = (axes & static_cast<uint8_t>(ScrollingDirection::Y)) != 0;
			const float thickness = static_cast<float>(std::max(scrolling->BarThickness, 0));
			const bool growsX = scrolling->AutomaticCanvas == AutomaticSize::X ||
								scrolling->AutomaticCanvas == AutomaticSize::XY;
			const bool growsY = scrolling->AutomaticCanvas == AutomaticSize::Y ||
								scrolling->AutomaticCanvas == AutomaticSize::XY;

			// Twice: once to find out which bars show, once with their strips
			// taken out. A third pass would change nothing - taking a strip out
			// can only make a bar *more* necessary, never less, so the second
			// answer is stable. The content is measured again only when a strip
			// made the window narrower, because wrapped text then grows taller.
			Vector2 window = frame;
			Vector2 canvas;
			Vector2 automatic;
			Vector2 measuredAt{-1.0f, -1.0f};
			for (int pass = 0; pass < 2; pass++) {
				canvas = Pixels(scrolling->CanvasSize, window, scan.Scale);
				if ((growsX || growsY) && depth < MAXIMUM_DEPTH && measuredAt != window) {
					automatic = ContentExtent(store, scan, window - padding, depth + 1, arena) + padding;
					measuredAt = window;
				}
				// The authored canvas is the least it may be.
				if (growsX) {
					canvas.X = std::max(canvas.X, automatic.X);
				}
				if (growsY) {
					canvas.Y = std::max(canvas.Y, automatic.Y);
				}
				if (const VirtualCollection *collection = scan.Mods.Collection;
					collection != nullptr && ValidateVirtualCollection(*collection)) {
					const Vector2 virtualExtent = VirtualCanvasExtent(*collection) + padding;
					canvas.X = std::max(canvas.X, virtualExtent.X);
					canvas.Y = std::max(canvas.Y, virtualExtent.Y);
				}

				const bool showsY = scrollsY && canvas.Y > window.Y;
				const bool showsX = scrollsX && canvas.X > window.X;
				window = Vector2{
					frame.X - BarInset(scrolling->VerticalInset, showsY, thickness),
					frame.Y - BarInset(scrolling->HorizontalInset, showsX, thickness),
				};
			}

			window = Vector2{std::max(window.X, 0.0f), std::max(window.Y, 0.0f)};

			// **Clamped here and not written back.** Roblox clamps
			// `CanvasPosition` on assignment; this module has no setter to hook -
			// the class table writes the field - so the clamp lives at the one
			// reader that offsets by it, and `Router::Update` clamps what *it*
			// writes. A script that assigns past the end therefore reads back
			// what it wrote and still sees the canvas stop where it should.
			//
			// **The rubber band is added after the clamp and not folded into
			// it**, which is the whole point of it: the clamp is where the
			// canvas is *allowed* to stop and the overshoot is how far past
			// that a hand has dragged it. Adding it here rather than widening
			// the clamp means a script still reads `CanvasPosition` back inside
			// the range while the frame is visibly past its end - which is
			// Roblox's behaviour and the only one that keeps a script's idea of
			// the canvas from lurching every time somebody flicks it.
			Vector2 pull;
			if (const ScrollMotion *motion = store.Get<ScrollMotion>(instance)) {
				pull = motion->Overshoot;
			}

			const Vector2 scrolled{
				std::clamp(scrolling->CanvasPosition.X, 0.0f, std::max(canvas.X - window.X, 0.0f)) + pull.X,
				std::clamp(scrolling->CanvasPosition.Y, 0.0f, std::max(canvas.Y - window.Y, 0.0f)) + pull.Y,
			};

			state = ScrollState{};
			state.CanvasSize = canvas;
			state.WindowSize = window;

			const bool showsY = scrollsY && canvas.Y > window.Y && thickness > 0.0f;
			const bool showsX = scrollsX && canvas.X > window.X && thickness > 0.0f;
			const Vector2 corner{origin.X, origin.Y};

			if (showsY) {
				const auto [offset, length] =
					ThumbAlong(std::max(window.Y, 0.0f), window.Y, canvas.Y, scrolled.Y, thickness);
				const float left =
					scrolling->VerticalBar == BarPosition::Left ? corner.X : corner.X + frame.X - thickness;
				state.VerticalThumb = Rect{
					Vector2{left, corner.Y + offset},
					Vector2{left + thickness, corner.Y + offset + length},
				};
			}

			if (showsX) {
				const auto [offset, length] =
					ThumbAlong(std::max(window.X, 0.0f), window.X, canvas.X, scrolled.X, thickness);
				const float shift = scrolling->VerticalBar == BarPosition::Left && showsY ? thickness : 0.0f;
				state.HorizontalThumb = Rect{
					Vector2{corner.X + shift + offset, corner.Y + frame.Y - thickness},
					Vector2{corner.X + shift + offset + length, corner.Y + frame.Y},
				};
			}

			// The canvas is at least the window, so a frame whose content does
			// not fill it still places children against the whole rectangle.
			out = FromCorner(
				origin + inset - scrolled,
				Vector2{std::max(canvas.X, window.X), std::max(canvas.Y, window.Y)} - padding
			);
			return true;
		}

		// A clamp that a minimum over the maximum cannot break: the minimum wins.
		float Limited(float value, float low, float high) {
			return std::max(std::min(value, high), low);
		}

		// Applies the constraints that reshape a resolved size.
		//
		// Order is load-bearing: the aspect ratio reshapes what the `UDim2` and
		// the scale said, and the size limits clamp the result. Clamping before
		// the aspect ratio would produce a rectangle that obeys neither, which is
		// the arrangement that reads as "the constraint does not work".
		Vector2 Constrain(Vector2 size, const AspectRatio *aspect, const SizeLimits *limits) {
			if (aspect != nullptr && aspect->Ratio > 0.0f) {
				// `FitWithinMaxSize` is the largest shape inside the resolved size, so
				// only `ScaleWithParentSize` asks which axis is the one to keep.
				const bool keepWidth = aspect->Type == AspectType::ScaleWithParentSize
										   ? aspect->Dominant == DominantAxis::Width
										   : size.X / aspect->Ratio <= size.Y;
				if (keepWidth) {
					size.Y = size.X / aspect->Ratio;
				} else {
					size.X = size.Y * aspect->Ratio;
				}
			}

			if (limits != nullptr) {
				size.X = Limited(size.X, limits->Min.X, limits->Max.X);
				size.Y = Limited(size.Y, limits->Min.Y, limits->Max.Y);
			}

			return size;
		}

		// The size every cell of a grid gets.
		Vector2 CellOf(const Modifiers &modifiers, const Vector2 &span, float scale) {
			return Constrain(
				Pixels(modifiers.Grid->CellSize, span, scale), modifiers.CellAspect, modifiers.CellLimits
			);
		}

		// How far a collector that clips nothing lets its subtree reach.
		//
		// **A number rather than an infinity**, because the clip is intersected
		// on the way down and a `Rect` holding infinities produces a NaN the
		// first time one is subtracted from another. A canvas is measured in
		// pixels and no interface is a million of them across in either
		// direction, so this cuts nothing an author meant to draw and stays
		// arithmetic every reader can do.
		constexpr float UNCLIPPED_REACH = 1.0e6f;

		// The text a label actually draws.
		//
		// **After the markup is stripped and after the visible limit**, because
		// both change what a reader sees and `TextScaled` fits what a reader
		// sees. A label whose text is mostly tags would otherwise shrink to fit
		// a string nobody is shown.
		//
		// Keeping this strip step in one place makes automatic sizing and fitted
		// text shape the same visible content as compile emits.
		std::string DrawnText(const Label &label, std::string_view source) {
			std::string plain;
			std::vector<DrawSpan> spans;
			std::string_view text = source;
			if (label.Rich) {
				ParseRichText(source, label, plain, spans);
				text = plain;
			}
			return std::string(FirstCharacters(text, label.MaxVisible));
		}

		float ShapedAdvance(
			const FontPackage *fonts,
			const Label &label,
			const detail::ResolvedShaping &shaping,
			std::string_view text,
			float size
		) {
			if (fonts != nullptr) {
				return detail::ShapedAdvanceCached(
					*fonts,
					TextShapeRequest{text, label.Font, shaping.Direction, size, shaping.Features.View()}
				);
			}
			return static_cast<float>(Characters(text)) * AVERAGE_ADVANCE * size;
		}

		// How tall `lines` lines are: one em each, `LineHeight` apart.
		float BlockHeight(size_t lines, float size, float lineHeight) {
			return LINE_SPACING * size * (1.0f + static_cast<float>(lines - 1) * std::max(lineHeight, 0.0f));
		}

		// How much room a label's text takes at `size`.
		//
		// @param width What a wrapped label breaks its lines at. Zero or less is a
		//        width nothing has decided yet, and only the breaks the text
		//        carries count.
		// @param whole When given, receives whether every word stayed in one piece.
		Vector2 TextExtent(
			const FontPackage *fonts,
			const Label &label,
			const detail::ResolvedShaping &shaping,
			std::string_view text,
			float size,
			float width,
			bool *whole = nullptr
		) {
			if (whole != nullptr) *whole = true;
			const float advance = ShapedAdvance(fonts, label, shaping, text, size);
			auto lines = static_cast<size_t>(std::count(text.begin(), text.end(), '\n')) + 1;
			float widest = advance;
			if (detail::WrapsText(label) && width > 0.0f && advance > width + detail::TEXT_WIDTH_SLACK) {
				if (fonts != nullptr) {
					const ShapedText laid = detail::LayoutTextCached(
						*fonts,
						TextShapeRequest{text, label.Font, shaping.Direction, size, shaping.Features.View()},
						width + detail::TEXT_WIDTH_SLACK,
						true,
						TextTruncate::None,
						label.LineHeight
					);
					lines = std::max(lines, laid.Lines.size());
					widest = 0.0f;
					for (const ShapedLine &line : laid.Lines) {
						widest = std::max(widest, line.Advance);
						if (whole != nullptr && line.SourceEnd < text.size() &&
							text[line.SourceEnd] != '\n' &&
							!std::binary_search(
								laid.LineBreakBoundaries.begin(),
								laid.LineBreakBoundaries.end(),
								line.SourceEnd
							)) {
							*whole = false;
						}
					}
				} else {
					// Without fonts every character is as wide as the next, so the
					// same greedy wrap runs over counts.
					const auto room = static_cast<size_t>(
						std::max(width / (AVERAGE_ADVANCE * std::max(size, 1.0f)) + 0.001f, 1.0f)
					);
					lines = 1;
					size_t used = 0;
					for (size_t begin = 0; begin <= text.size();) {
						const size_t end = std::min(text.find_first_of(" \n", begin), text.size());
						const size_t word = Characters(text.substr(begin, end - begin));
						if (word > room && whole != nullptr) *whole = false;
						if (used > 0 && used + word > room) {
							lines++;
							used = 0;
						}
						// A word longer than a line is split over as many as it takes.
						const size_t split = word > 0 ? (word - 1) / room : 0;
						lines += split;
						used += word - split * room + 1;
						if (end < text.size() && text[end] == '\n') {
							lines++;
							used = 0;
						}
						begin = end + 1;
					}
					widest = width;
				}
			}
			return Vector2{widest, BlockHeight(lines, size, label.LineHeight)};
		}

		// The size a label is drawn at.
		//
		// `TextScaled` wraps the text and takes the largest size, up to the
		// authored one, at which the lines fit and no word is split.
		//
		// @param visible What the reader sees, from `DrawnText`.
		// @param box     The element's rectangle inside its padding.
		// @param factor  `UIScale`'s multiplier, or one where there is none.
		int32_t FittedTextSize(
			const Label &label,
			const detail::ResolvedShaping &shaping,
			std::string_view visible,
			const Vector2 &box,
			const TextSizeLimits *limits,
			float factor,
			const FontPackage *fonts
		) {
			// `UIScale` grows the glyphs as well as the box. Floored, because a
			// size that rounds up is a size that does not fit.
			auto fitted = static_cast<int32_t>(
				std::floor(static_cast<float>(label.Size) * (factor > 0.0f ? factor : 1.0f))
			);

			// The limits are authored in the pixels the text ends up at, so they
			// are not scaled.
			const auto limited = [&](int32_t size) {
				if (limits != nullptr) size = std::max(std::min(size, limits->Max), limits->Min);
				// Never zero: a label drawn at nothing is indistinguishable from one
				// that failed to lay out.
				return std::max(size, 1);
			};
			fitted = limited(fitted);
			if (!label.Scaled || visible.empty()) return fitted;

			const auto fits = [&](int32_t size) {
				bool whole = true;
				const Vector2 extent = TextExtent(
					fonts, label, shaping, visible, static_cast<float>(size), std::max(box.X, 1.0f), &whole
				);
				return whole && extent.X <= box.X + detail::TEXT_WIDTH_SLACK &&
					   extent.Y <= box.Y + detail::TEXT_WIDTH_SLACK;
			};

			int32_t low = limited(1);
			// One line is `LINE_SPACING` of its size, so the box bounds the search.
			int32_t high = std::min(
				fitted, std::max(static_cast<int32_t>(box.Y / LINE_SPACING + detail::TEXT_WIDTH_SLACK), low)
			);
			if (fits(high)) return high;
			while (low + 1 < high) {
				const int32_t middle = low + (high - low) / 2;
				(fits(middle) ? low : high) = middle;
			}
			return low;
		}

		size_t Place(
			const Store &store,
			Entity instance,
			const Rect &area,
			const Rect &clip,
			int depth,
			float rotation,
			const Scan &scan,
			bool virtualTemplate = false
		);

		Vector2 Measure(
			const Store &store,
			Entity instance,
			const Vector2 &parent,
			int depth,
			Scan &scan,
			std::vector<Entity> &arena,
			const Pass &walk,
			float inherited
		);

		// How many cells a grid puts on one line.
		//
		// Shared by the placement and by the measure, because a grid that
		// wrapped at one count while being sized and another while being placed
		// would produce a container the wrong number of rows tall - which reads
		// as the last row falling off the bottom rather than as an arithmetic
		// disagreement between two functions.
		int32_t CellsPerLine(const GridLayout &layout, float track, float cell, float gap) {
			if (layout.MaxCells > 0) {
				return layout.MaxCells;
			}

			// As many as fit, at least one. Zero would divide by nothing below
			// and is the value Roblox's own default carries.
			const float step = cell + gap;
			const int32_t fits = step > 0.0f ? static_cast<int32_t>((track + gap) / step) : 1;
			return std::max(fits, 1);
		}

		// How much room what is inside a container actually takes.
		//
		// **The second phase `AutomaticSize` needs, and the only one in this
		// file.** Everything else here is a single top-down sweep; a container
		// that grows to its content cannot be, because its size is a function of
		// its children's sizes and theirs are a function of its.
		//
		// Accumulated rather than collected: the extent of a stack is a sum and a
		// maximum, and of a grid a count - all of them single-pass. So this
		// measures each child, folds the answer in, and keeps no list, which is
		// what stops an automatically sized container allocating per frame.
		//
		// @param basis  What the children resolve their `UDim2` against - the
		//        container's own size with the automatic axes already zeroed and
		//        the padding already taken out.
		// @return The extent inside the padding. The caller adds it back.
		Vector2 ContentExtent(
			const Store &store, const Scan &scan, const Vector2 &basis, int depth, std::vector<Entity> &arena
		) {
			// **Marked here, after this node's own child run was appended.**
			// Measuring a child appends that child's children, and none of those
			// runs outlive this function - the placement pass measures again with
			// the final rectangle and produces its own. Without the release the
			// arena would carry a whole discarded generation per automatic
			// container per frame.
			const ArenaScope scope(arena);

			const Modifiers &modifiers = scan.Mods;

			if (modifiers.Grid != nullptr) {
				// **The cell decides both axes, so no child is measured at all**
				// - the same reason `RunGrid` does not consult `Measure`. What is
				// needed is the count, and how the count wraps.
				const Vector2 cell = CellOf(modifiers, basis, scan.Scale);
				const Vector2 gap = Pixels(modifiers.Grid->CellPadding, basis, scan.Scale);
				const bool horizontal = modifiers.Grid->Direction == FillDirection::Horizontal;

				int32_t counted = 0;
				for (uint32_t index = 0; index < scan.ChildCount; index++) {
					const Element *child = store.Get<Element>(arena[scan.ChildFirst + index]);
					if (child != nullptr && child->Visible) {
						counted++;
					}
				}

				if (counted == 0) {
					return Vector2::Zero;
				}

				const int32_t perLine = CellsPerLine(
					*modifiers.Grid,
					horizontal ? basis.X : basis.Y,
					horizontal ? cell.X : cell.Y,
					horizontal ? gap.X : gap.Y
				);
				const int32_t onLine = std::min(counted, perLine);
				const int32_t lines = (counted + perLine - 1) / perLine;

				const float along = static_cast<float>(onLine) *
										((horizontal ? cell.X : cell.Y) + (horizontal ? gap.X : gap.Y)) -
									(horizontal ? gap.X : gap.Y);
				const float across = static_cast<float>(lines) *
										 ((horizontal ? cell.Y : cell.X) + (horizontal ? gap.Y : gap.X)) -
									 (horizontal ? gap.Y : gap.X);

				return horizontal ? Vector2{along, across} : Vector2{across, along};
			}

			const bool stacked = modifiers.List != nullptr;
			const bool horizontal = stacked && modifiers.List->Direction == FillDirection::Horizontal;

			// A wrapped list only wraps against a real span - a container
			// growing along its own fill axis has no edge to wrap at, so its
			// children stay one line, which is also what resolves the
			// circularity of "wrap against the width the wrapping decides".
			const float gap =
				stacked ? Pixels(modifiers.List->Padding, horizontal ? basis.X : basis.Y, scan.Scale) : 0.0f;
			const float lineGap =
				stacked ? Pixels(modifiers.List->Padding, horizontal ? basis.Y : basis.X, scan.Scale) : 0.0f;
			const float wrapSpan = horizontal ? basis.X : basis.Y;
			const bool wraps = stacked && modifiers.List->Wraps && wrapSpan > 0.0f;

			// The line being filled, and the lines already closed. For an
			// unwrapped list everything lands on the first line and the totals
			// reduce to the plain sum-and-maximum this always was.
			float lineAlong = 0.0f;
			float lineAcross = 0.0f;
			uint32_t lineCounted = 0;
			float widestLine = 0.0f;
			float closedAcross = 0.0f;
			uint32_t lines = 0;

			float along = 0.0f;
			float across = 0.0f;

			// Free positioning accumulates a bounding box instead, which is what
			// `along` and `across` hold when `stacked` is false.
			for (uint32_t index = 0; index < scan.ChildCount; index++) {
				const Entity node = arena[scan.ChildFirst + index];

				const Element *child = store.Get<Element>(node);
				if (child == nullptr || !child->Visible) {
					continue;
				}

				Scan found;
				const Vector2 size = Measure(store, node, basis, depth, found, arena, *scan.Walk, scan.Scale);

				if (stacked) {
					const float mainSize = horizontal ? size.X : size.Y;
					const float extended = lineAlong + (lineCounted > 0 ? gap : 0.0f) + mainSize;

					// The same break `ScanLine` makes, against the same span,
					// or the measured height and the placed height disagree by
					// one line - the wrap arithmetic lives in two passes and
					// this is the half that sizes.
					if (wraps && lineCounted > 0 && extended > wrapSpan + WRAP_TOLERANCE) {
						widestLine = std::max(widestLine, lineAlong);
						closedAcross += lineAcross;
						lines++;
						lineAlong = mainSize;
						lineAcross = horizontal ? size.Y : size.X;
						lineCounted = 1;
						continue;
					}

					lineAlong = extended;
					lineAcross = std::max(lineAcross, horizontal ? size.Y : size.X);
					lineCounted++;
					continue;
				}

				// **The far edge, not the size**, because a child placed at an
				// offset needs room for the offset as well - and the near edge is
				// deliberately ignored: a child at a negative position hangs out
				// of its parent rather than pushing the parent's origin, which is
				// what keeps this a growth rule and not a reflow.
				const Vector2 anchored = Pixels(PresentationPosition(*child, found.Mods), basis, scan.Scale);
				along = std::max(along, anchored.X + (1.0f - child->AnchorPoint.X) * size.X);
				across = std::max(across, anchored.Y + (1.0f - child->AnchorPoint.Y) * size.Y);
			}

			if (!stacked) {
				return Vector2{std::max(along, 0.0f), std::max(across, 0.0f)};
			}

			if (lineCounted > 0) {
				widestLine = std::max(widestLine, lineAlong);
				closedAcross += lineAcross;
				lines++;
			}

			along = widestLine;
			across = closedAcross;
			if (lines > 1) {
				across += lineGap * static_cast<float>(lines - 1);
			}

			return horizontal ? Vector2{along, across} : Vector2{across, along};
		}

		bool Grows(AutomaticSize automatic, bool horizontal) {
			if (automatic == AutomaticSize::XY) {
				return true;
			}
			return automatic == (horizontal ? AutomaticSize::X : AutomaticSize::Y);
		}

		// Resolves one node's size against the rectangle it sits in.
		//
		// Split from `Place` because a container running a list or a grid layout
		// has to know how big its children are *before* it can decide where they
		// go - which is the one thing that cannot be done in a single top-down
		// sweep and is why this function exists at all.
		//
		// @param scan Filled in with the whole of what the walk found - the
		//        modifiers this uses, and the child run `Place` will - so that
		//        placing the node afterwards costs no second walk.
		// @param inherited The `Scan::Scale` of the node this one sits in.
		Vector2 Measure(
			const Store &store,
			Entity instance,
			const Vector2 &parent,
			int depth,
			Scan &scan,
			std::vector<Entity> &arena,
			const Pass &walk,
			float inherited
		) {
			const Element *element = store.Get<Element>(instance);
			if (element == nullptr) {
				return Vector2::Zero;
			}

			scan = ScanChildren(store, instance, arena);
			scan.Walk = &walk;
			const TextResolutionRequest &text = walk.Text;
			const float factor = scan.Mods.Factor != nullptr ? scan.Mods.Factor->Factor : 1.0f;
			scan.Scale = inherited * factor;
			Vector2 size =
				Pixels(PresentationSize(*element, scan.Mods), Basis(element->Constraint, parent), inherited) *
				factor;

			// Width decides how tall wrapped content is, so a limit on an axis that
			// does not grow counts before the other one is measured.
			const SizeLimits *limits = scan.Mods.Limits ? &*scan.Mods.Limits : nullptr;
			const bool automatic = element->Automatic != AutomaticSize::None && depth < MAXIMUM_DEPTH;
			if (automatic && limits != nullptr) {
				if (!Grows(element->Automatic, true)) size.X = Limited(size.X, limits->Min.X, limits->Max.X);
				if (!Grows(element->Automatic, false)) size.Y = Limited(size.Y, limits->Min.Y, limits->Max.Y);
			}

			// **Automatic sizing and TextScaled use the same measurement path as
			// the resolved text bounds.** A validated font package supplies
			// canonical shaped advances; callers without one use the bounded
			// `AVERAGE_ADVANCE` fallback. Backends consume the resulting glyph
			// positions and `Resolved::TextSize` without measuring again, so
			// layout, hit testing and painting share one answer.
			//
			// **`TextScaled` stays a no-op on a grown axis, by construction
			// rather than by a special case.** `FittedTextSize` divides the box
			// by exactly the product this multiplies, so it recovers the size it
			// started from: an author who sets both gets the size they asked for
			// in a box that holds it, which is the only reading under which the
			// pair means anything.
			//
			if (automatic) {
				const bool growX = Grows(element->Automatic, true);
				const bool growY = Grows(element->Automatic, false);

				// **The growing axes are zero for everything inside**, which is
				// the circularity this feature cannot avoid and Roblox's answer
				// to it: a child sized `{1, 0}` inside a parent sized by its
				// content is asking to be as wide as the thing it is deciding the
				// width of. Resolving that scale against zero makes the child
				// contribute nothing rather than diverging - so a scale-sized
				// child in an automatic parent measures as empty here, and then
				// fills the grown parent when it is placed.
				const Vector2 own{growX ? 0.0f : size.X, growY ? 0.0f : size.Y};

				const Insets insets = InsetsOf(scan.Mods.Inset, own, scan.Scale);
				const Vector2 inner{
					own.X - insets.Left - insets.Right,
					own.Y - insets.Top - insets.Bottom,
				};

				// **`Scrolling` is not consulted, on purpose.** A scrolling
				// frame's canvas is larger than the frame by definition, and a
				// frame that grew to its own canvas would have nothing left to
				// scroll. Roblox splits the two properties for the same reason.
				Vector2 content = ContentExtent(store, scan, inner, depth + 1, arena);

				// A button with an icon and a caption inside it holds its own
				// text as well, so the larger of the two decides.
				if (const Label *label = store.Get<Label>(instance)) {
					bool rightToLeft = false;
					const std::string resolved = ResolveText(store, instance, *label, text, &rightToLeft);
					const std::string visible = DrawnText(*label, resolved);
					if (!visible.empty() || scan.ChildCount == 0) {
						const float scale = (text.LayoutScale > 0.0f ? text.LayoutScale : 1.0f) * scan.Scale;
						// Text that grows sideways wraps where a size limit stops it.
						const bool bounded = limits != nullptr && limits->Max.X < SizeLimits{}.Max.X;
						const float wrapAt = !growX ? inner.X
											 : bounded
												 ? std::max(limits->Max.X - insets.Left - insets.Right, 1.0f)
												 : 0.0f;
						const Vector2 written = TextExtent(
							text.Fonts,
							*label,
							detail::ShapingOf(store, instance, rightToLeft),
							visible,
							static_cast<float>(label->Size) * scale,
							wrapAt
						);
						content = Vector2{std::max(content.X, written.X), std::max(content.Y, written.Y)};
					}
				}

				// The authored size is the least it may be.
				if (growX) {
					size.X = std::max({size.X, content.X + insets.Left + insets.Right, 0.0f});
				}
				if (growY) {
					size.Y = std::max({size.Y, content.Y + insets.Top + insets.Bottom, 0.0f});
				}
			}

			// After the growth rather than before it, so a `UISizeConstraint` on
			// an automatic container is a bound on what it grows to - which is
			// the only reading under which putting both on one element means
			// anything.
			size = Constrain(size, scan.Mods.Aspect, limits);

			// A canvas zooms its own content, which is laid out at its own size.
			if (store.Get<NodeCanvas>(instance) != nullptr) scan.Scale = 1.0f;
			return size;
		}

		// The item list one level of the walk uses, reused across frames.
		//
		// **The recursion is depth first, so exactly one list is live at each
		// depth at any moment**: `Place` at depth *n* holds its children while
		// it recurses into one of them at depth *n+1*, and that child's own list
		// is a different level. One vector per level therefore serves the whole
		// walk, and because they keep their capacity between frames, a tree
		// whose shape has settled stops allocating entirely. Before this, every
		// container heap-allocated an item list on every frame.
		//
		// Sized to `MAXIMUM_DEPTH` once rather than grown on demand, because
		// growing it would reallocate the outer vector and dangle the reference
		// an outer level of the recursion is still holding - a bug that would
		// appear only on trees deeper than whatever the pool happened to have
		// reached.
		//
		// `thread_local` because a `Store` binds its owning thread, so two
		// worlds laying out at once are two threads and must not share this.
		std::vector<Item> &ScratchAt(int depth) {
			static thread_local std::vector<std::vector<Item>> pool(static_cast<size_t>(MAXIMUM_DEPTH) + 2);
			return pool[static_cast<size_t>(std::clamp(depth, 0, MAXIMUM_DEPTH + 1))];
		}

		// Measures the children this node's own scan already found.
		//
		// **No walk here, which is the point.** The child run was collected when
		// this node was measured; all that is left is to read it and measure
		// each entry, which is what appends the *grandchildren* for the level
		// below.
		//
		// @param scan  What scanning this node produced. Its child run is read
		//        by index rather than held as a span, because measuring each
		//        child appends to the same arena and may reallocate it.
		// @param named Whether the container's sort order reads `Item::Label`.
		//        Only `SortOrder::Name` does, and the lookup is a trip through
		//        the process-wide name registry - so it is asked for rather than
		//        taken.
		// @param items Cleared and filled. Owned by the caller so that the
		//        per-level scratch above can be handed in.
		void ChildItems(
			const Store &store,
			const Scan &scan,
			const Vector2 &area,
			int depth,
			bool named,
			std::vector<Item> &items,
			std::vector<Entity> &arena
		) {
			items.clear();
			items.reserve(scan.ChildCount);

			for (uint32_t index = 0; index < scan.ChildCount; index++) {
				const Entity child = arena[scan.ChildFirst + index];

				const Element *element = store.Get<Element>(child);
				if (element == nullptr || !element->Visible) {
					continue;
				}
				Item item;
				item.Node = child;
				item.Order = element->LayoutOrder;
				if (named) {
					item.Label = store.InstanceNameOf(child);
				}
				item.Size = Measure(store, child, area, depth, item.Found, arena, *scan.Walk, scan.Scale);
				items.push_back(item);
			}
		}

		// Whether a container's sort order needs each child's name.
		bool SortsByName(const Modifiers &modifiers) {
			if (modifiers.List != nullptr) {
				return modifiers.List->Order == SortOrder::Name;
			}
			if (modifiers.Grid != nullptr) {
				return modifiers.Grid->Order == SortOrder::Name;
			}
			if (modifiers.Table != nullptr) {
				return modifiers.Table->Order == SortOrder::Name;
			}
			if (modifiers.Page != nullptr) {
				return modifiers.Page->Order == SortOrder::Name;
			}
			// A container with neither runs no sort at all - its children are
			// placed by their own `UDim2` - so no name is read.
			return false;
		}

		void Sort(std::vector<Item> &items, SortOrder order) {
			// `std::stable_sort`, so children that compare equal keep their
			// insertion order - which is what `Custom` means and is also the
			// only sensible tiebreak for the other two.
			switch (order) {
			case SortOrder::Name:
				std::stable_sort(items.begin(), items.end(), [](const Item &left, const Item &right) {
					return left.Label.Text() < right.Label.Text();
				});
				break;
			case SortOrder::LayoutOrder:
				std::stable_sort(items.begin(), items.end(), [](const Item &left, const Item &right) {
					return left.Order < right.Order;
				});
				break;
			case SortOrder::Custom:
				break;
			}
		}

		float AlignedStart(float span, float content, int alignment) {
			switch (alignment) {
			case 1:
				return (span - content) * 0.5f;
			case 2:
				return span - content;
			default:
				return 0.0f;
			}
		}

		// The grow and shrink weights one child brings to its line.
		struct FlexFactors {
			float Grow = 0.0f;
			float Shrink = 0.0f;
		};

		// What a child flexes as, from its own `UIFlexItem` else the layout.
		//
		// **A `FlexItem` overrides the layout even at `None`** - Roblox reads
		// that member as "unaffected", which is what lets one fixed button sit
		// in a `Fill` row. Without one, `Fill` on the fill axis means every
		// child grows and shrinks alike; the spacing members size nothing.
		FlexFactors FactorsFor(const FlexItem *flex, FlexAlignment mainFlex) {
			if (flex == nullptr) {
				return mainFlex == FlexAlignment::Fill ? FlexFactors{1.0f, 1.0f} : FlexFactors{};
			}

			switch (flex->Mode) {
			case FlexMode::None:
				return {};
			case FlexMode::Grow:
				return {1.0f, 0.0f};
			case FlexMode::Shrink:
				return {0.0f, 1.0f};
			case FlexMode::Fill:
				return {1.0f, 1.0f};
			case FlexMode::Custom:
				// Clamped because a negative ratio would grow on shrink and
				// shrink on grow, which no author means and CSS also refuses.
				return {std::max(flex->GrowRatio, 0.0f), std::max(flex->ShrinkRatio, 0.0f)};
			}
			return {};
		}

		// Where a child sits across its line, after every override has spoken:
		// its own `UIFlexItem` first, the layout's `ItemLineAlignment` second,
		// and `Automatic` falls through to the cross alignment - or to
		// `Stretch` when the cross axis is flexed at all, which is Roblox's
		// documented reading of `Automatic`.
		ItemLineAlignment LineAlignmentFor(
			const FlexItem *flex, const ListLayout &layout, FlexAlignment crossFlex, int crossAlign
		) {
			if (flex != nullptr && flex->ItemLine != ItemLineAlignment::Automatic) {
				return flex->ItemLine;
			}
			if (layout.ItemLine != ItemLineAlignment::Automatic) {
				return layout.ItemLine;
			}
			if (crossFlex != FlexAlignment::None) {
				return ItemLineAlignment::Stretch;
			}
			// The alignments and `ItemLineAlignment` agree on start/centre/end
			// order, one ordinal apart - `Automatic` occupies zero.
			return static_cast<ItemLineAlignment>(crossAlign + 1);
		}

		// The lead-in and the extra gap spare room becomes under one flex
		// spacing mode. `aligned` is where plain alignment would put the
		// block, which is the answer whenever no spacing mode applies.
		struct Spacing {
			float Lead = 0.0f;
			float Between = 0.0f;
		};

		Spacing SpacingFor(FlexAlignment flex, float spare, size_t count, float aligned) {
			if (spare <= 0.0f || count == 0) {
				return {aligned, 0.0f};
			}

			switch (flex) {
			case FlexAlignment::SpaceBetween:
				// One item has no between, and CSS parks it at the start.
				return count > 1 ? Spacing{0.0f, spare / static_cast<float>(count - 1)} : Spacing{};
			case FlexAlignment::SpaceAround: {
				const float share = spare / static_cast<float>(count);
				return {share * 0.5f, share};
			}
			case FlexAlignment::SpaceEvenly: {
				const float share = spare / static_cast<float>(count + 1);
				return {share, share};
			}
			case FlexAlignment::None:
			case FlexAlignment::Fill:
				break;
			}
			return {aligned, 0.0f};
		}

		// One line of a list, found by walking forward from `first`.
		//
		// Recomputed rather than stored: the walk below needs every line twice
		// - once to total the cross extents, once to place - and scanning a
		// range again is cheaper than a per-frame vector of lines at every
		// depth of the recursion, which is the allocation `ScratchAt` exists
		// to avoid.
		struct LineRun {
			// One past the last item on the line.
			size_t End = 0;

			// Basis sizes plus the authored gaps.
			float MainExtent = 0.0f;

			// The tallest basis cross size on the line.
			float CrossExtent = 0.0f;

			// The line's grow total, and its shrink total weighted by basis -
			// CSS's weighting, so a wide child gives up more than a narrow one.
			float Grow = 0.0f;
			float ShrinkWeight = 0.0f;
		};

		LineRun ScanLine(
			const std::vector<Item> &items,
			size_t first,
			bool horizontal,
			float gap,
			float mainSpan,
			bool wraps,
			FlexAlignment mainFlex
		) {
			LineRun line;
			size_t index = first;

			for (; index < items.size(); index++) {
				const float mainSize = horizontal ? items[index].Size.X : items[index].Size.Y;
				const float extended = line.MainExtent + (index > first ? gap : 0.0f) + mainSize;

				// The first item always lands, however big, or the walk would
				// never advance past a child wider than the container.
				if (wraps && index > first && extended > mainSpan + WRAP_TOLERANCE) {
					break;
				}

				line.MainExtent = extended;
				line.CrossExtent =
					std::max(line.CrossExtent, horizontal ? items[index].Size.Y : items[index].Size.X);

				const FlexFactors factors = FactorsFor(items[index].Found.Mods.Flex, mainFlex);
				line.Grow += factors.Grow;
				line.ShrinkWeight += factors.Shrink * mainSize;
			}

			line.End = index;
			return line;
		}

		// Places a container's children in a stack - one line, or several once
		// `Wraps` or a flex alignment is involved.
		size_t RunList(
			const Store &store,
			const ListLayout &layout,
			std::vector<Item> &items,
			const Rect &area,
			const Rect &clip,
			int depth,
			float rotation,
			float scale
		) {
			Sort(items, layout.Order);

			const Vector2 span = area.Size();
			const bool horizontal = layout.Direction == FillDirection::Horizontal;
			const float mainSpan = horizontal ? span.X : span.Y;
			const float crossSpan = horizontal ? span.Y : span.X;

			// One `Padding` serves both axes, resolved against each: the gap
			// between items along a line, and between lines across them.
			const float gap = Pixels(layout.Padding, mainSpan, scale);
			const float lineGap = Pixels(layout.Padding, crossSpan, scale);

			// The flex pair is named by axis and the layout runs by role, so
			// which one is "along the fill" depends on the direction.
			const FlexAlignment mainFlex = horizontal ? layout.HorizontalFlex : layout.VerticalFlex;
			const FlexAlignment crossFlex = horizontal ? layout.VerticalFlex : layout.HorizontalFlex;
			const int mainAlign =
				horizontal ? static_cast<int>(layout.Horizontal) : static_cast<int>(layout.Vertical);
			const int crossAlign =
				horizontal ? static_cast<int>(layout.Vertical) : static_cast<int>(layout.Horizontal);

			// Pass one: every line, because the cross-axis arithmetic - where
			// the block of lines starts, and what `Fill` stretches each line by
			// - has to see all of them before the first is placed.
			size_t lineCount = 0;
			float linesExtent = 0.0f;
			for (size_t first = 0; first < items.size();) {
				const LineRun line =
					ScanLine(items, first, horizontal, gap, mainSpan, layout.Wraps, mainFlex);
				linesExtent += line.CrossExtent;
				lineCount++;
				first = line.End;
			}
			if (lineCount > 1) {
				linesExtent += lineGap * static_cast<float>(lineCount - 1);
			}

			// `Fill` across the lines is CSS's `align-content: stretch`: the
			// spare room grows every line equally and the block starts at the
			// top. The spacing members spend the same room between the lines.
			const float crossFree = crossSpan - linesExtent;
			float lineStretch = 0.0f;
			Spacing crossSpacing;
			if (crossFlex == FlexAlignment::Fill) {
				lineStretch =
					lineCount > 0 ? std::max(crossFree, 0.0f) / static_cast<float>(lineCount) : 0.0f;
			} else {
				crossSpacing = SpacingFor(
					crossFlex, crossFree, lineCount, AlignedStart(crossSpan, linesExtent, crossAlign)
				);
			}

			size_t placed = 0;
			float crossPos = (horizontal ? area.Min.Y : area.Min.X) + crossSpacing.Lead;

			for (size_t first = 0; first < items.size();) {
				const LineRun line =
					ScanLine(items, first, horizontal, gap, mainSpan, layout.Wraps, mainFlex);
				const float lineCross = line.CrossExtent + lineStretch;
				const size_t count = line.End - first;

				// Spare room feeds growth first; only what the growers leave is
				// spent as spacing. Shrinking is the same trade under overflow,
				// weighted by basis so a wide child gives up more - and a line
				// that cannot shrink overflows from its aligned start, exactly
				// as the single unwrapped line always has.
				const float freeRoom = mainSpan - line.MainExtent;
				float growUnit = 0.0f;
				float shrinkUnit = 0.0f;
				float effectiveExtent = line.MainExtent;
				if (freeRoom > 0.0f && line.Grow > 0.0f) {
					growUnit = freeRoom / line.Grow;
					effectiveExtent = mainSpan;
				} else if (freeRoom < 0.0f && line.ShrinkWeight > 0.0f) {
					shrinkUnit = freeRoom / line.ShrinkWeight;
					effectiveExtent = mainSpan;
				}

				const Spacing mainSpacing = SpacingFor(
					mainFlex,
					mainSpan - effectiveExtent,
					count,
					AlignedStart(mainSpan, effectiveExtent, mainAlign)
				);

				float along = (horizontal ? area.Min.X : area.Min.Y) + mainSpacing.Lead;

				for (size_t index = first; index < line.End; index++) {
					const Item &item = items[index];
					const FlexFactors factors = FactorsFor(item.Found.Mods.Flex, mainFlex);

					float mainSize = horizontal ? item.Size.X : item.Size.Y;
					mainSize += growUnit * factors.Grow + shrinkUnit * factors.Shrink * mainSize;

					// A ratio large enough to shrink past zero is clamped and
					// the loss is not redistributed - a second pass could hand
					// it to the survivors, and one pass that leaves a pixel
					// short beats two that can disagree.
					mainSize = std::max(mainSize, 0.0f);

					float crossSize = horizontal ? item.Size.Y : item.Size.X;
					const ItemLineAlignment lineAlign =
						LineAlignmentFor(item.Found.Mods.Flex, layout, crossFlex, crossAlign);

					float crossOffset = 0.0f;
					if (lineAlign == ItemLineAlignment::Stretch) {
						crossSize = lineCross;
					} else {
						// `Start`, `Center`, `End` are one past the alignment
						// ordinals `AlignedStart` reads.
						crossOffset = AlignedStart(lineCross, crossSize, static_cast<int>(lineAlign) - 1);
					}

					const Vector2 size =
						horizontal ? Vector2{mainSize, crossSize} : Vector2{crossSize, mainSize};
					const Vector2 corner = horizontal ? Vector2{along, crossPos + crossOffset}
													  : Vector2{crossPos + crossOffset, along};

					placed +=
						Place(store, item.Node, FromCorner(corner, size), clip, depth, rotation, item.Found);
					along += mainSize + gap + mainSpacing.Between;
				}

				crossPos += lineCross + lineGap + crossSpacing.Between;
				first = line.End;
			}

			return placed;
		}

		// Places a container's children on a grid.
		size_t RunGrid(
			const Store &store,
			const GridLayout &layout,
			const Modifiers &modifiers,
			std::vector<Item> &items,
			const Rect &area,
			const Rect &clip,
			int depth,
			float rotation,
			float scale
		) {
			Sort(items, layout.Order);

			const Vector2 span = area.Size();
			const Vector2 cell = CellOf(modifiers, span, scale);
			const Vector2 gap = Pixels(layout.CellPadding, span, scale);

			// The cell replaces the size the child asked for. The child's own
			// `UIScale` and constraints still apply to it, as in Roblox.
			const bool horizontal = layout.Direction == FillDirection::Horizontal;
			const float track = horizontal ? span.X : span.Y;
			const float step = (horizontal ? cell.X : cell.Y) + (horizontal ? gap.X : gap.Y);

			const int32_t perLine =
				CellsPerLine(layout, track, horizontal ? cell.X : cell.Y, horizontal ? gap.X : gap.Y);

			const bool fromRight =
				layout.Corner == StartCorner::TopRight || layout.Corner == StartCorner::BottomRight;
			const bool fromBottom =
				layout.Corner == StartCorner::BottomLeft || layout.Corner == StartCorner::BottomRight;

			const auto lines = static_cast<int32_t>(
				(items.size() + static_cast<size_t>(perLine) - 1) / static_cast<size_t>(perLine)
			);

			const float usedAcross = horizontal ? static_cast<float>(lines) * (cell.Y + gap.Y) - gap.Y
												: static_cast<float>(lines) * (cell.X + gap.X) - gap.X;

			const float alignAcross =
				horizontal ? AlignedStart(span.Y, usedAcross, static_cast<int>(layout.Vertical))
						   : AlignedStart(span.X, usedAcross, static_cast<int>(layout.Horizontal));

			size_t placed = 0;
			for (size_t index = 0; index < items.size(); index++) {
				const auto line = static_cast<int32_t>(index) / perLine;
				auto slot = static_cast<int32_t>(index) % perLine;

				// How many are on *this* line, so a short final line aligns
				// against its own width rather than against a full one.
				const auto onLine = static_cast<int32_t>(std::min<size_t>(
					static_cast<size_t>(perLine),
					items.size() - static_cast<size_t>(line) * static_cast<size_t>(perLine)
				));

				const float usedAlong = static_cast<float>(onLine) * step - (horizontal ? gap.X : gap.Y);
				const float alignAlong =
					horizontal ? AlignedStart(span.X, usedAlong, static_cast<int>(layout.Horizontal))
							   : AlignedStart(span.Y, usedAlong, static_cast<int>(layout.Vertical));

				// The along axis is X for a horizontal fill and Y for a
				// vertical one, so which corner flag reverses which index
				// depends on the direction. Written out rather than folded into
				// one expression, because the folded version was wrong and read
				// as correct.
				if (horizontal ? fromRight : fromBottom) {
					slot = onLine - 1 - slot;
				}

				auto row = line;
				if (horizontal ? fromBottom : fromRight) {
					row = lines - 1 - line;
				}

				const float alongOffset = alignAlong + static_cast<float>(slot) * step;
				const float acrossOffset =
					alignAcross + static_cast<float>(row) * ((horizontal ? cell.Y + gap.Y : cell.X + gap.X));

				const Vector2 corner = horizontal
										   ? Vector2{area.Min.X + alongOffset, area.Min.Y + acrossOffset}
										   : Vector2{area.Min.X + acrossOffset, area.Min.Y + alongOffset};

				const Modifiers &own = items[index].Found.Mods;
				const float factor = own.Factor != nullptr ? own.Factor->Factor : 1.0f;
				placed += Place(
					store,
					items[index].Node,
					FromCorner(
						corner, Constrain(cell * factor, own.Aspect, own.Limits ? &*own.Limits : nullptr)
					),
					clip,
					depth,
					rotation,
					items[index].Found
				);
			}

			return placed;
		}

		// Lays the parent's children out as rows and their children as cells.
		//
		// **The only layout here that reaches two levels down**, because a
		// column has to be one width in every row or the thing is not a table.
		// `gui::TableLayout` carries the argument; what follows is its two
		// consequences.
		//
		// **A row's `Resolved` is written here rather than through `Place`**, and
		// that is not a shortcut: `Place` would go on to lay the row's children
		// out by *their* own rules, and this function is about to place them by
		// the table's. Running both would place every cell twice and leave the
		// arena's per-level scratch being written by two levels at once.
		//
		// **The cell lists are local vectors rather than the per-level scratch**,
		// for the same collision: `Place` on a cell uses the scratch at the depth
		// this function would want. A table is a handful of rows, so an
		// allocation per row per rebuild is a cost nobody will find - and a
		// rebuild is not a frame.
		size_t RunTable(
			const Store &store,
			const TableLayout &layout,
			std::vector<Item> &rows,
			const Rect &area,
			const Rect &clip,
			int depth,
			float rotation,
			float scale,
			std::vector<Entity> &arena
		) {
			Sort(rows, layout.Order);

			const bool stacked = layout.Direction == FillDirection::Vertical;
			const Vector2 span = area.Size();
			const Vector2 gap = Pixels(layout.Padding, span, scale);
			const bool named = layout.Order == SortOrder::Name;

			// Along a row and across the rows. For a horizontal table the two
			// swap, which is the whole of what `FillDirection` does here.
			const auto along = [&](const Vector2 &value) { return stacked ? value.X : value.Y; };
			const auto across = [&](const Vector2 &value) { return stacked ? value.Y : value.X; };

			std::vector<std::vector<Item>> table;
			table.reserve(rows.size());

			std::vector<float> cellExtent;
			std::vector<float> lineExtent;
			lineExtent.reserve(rows.size());

			for (const Item &row : rows) {
				std::vector<Item> cells;
				ChildItems(store, row.Found, row.Size, depth + 1, named, cells, arena);
				Sort(cells, layout.Order);

				float line = across(row.Size);
				for (size_t index = 0; index < cells.size(); index++) {
					if (index >= cellExtent.size()) {
						cellExtent.push_back(0.0f);
					}
					cellExtent[index] = std::max(cellExtent[index], along(cells[index].Size));
					line = std::max(line, across(cells[index].Size));
				}

				lineExtent.push_back(line);
				table.push_back(std::move(cells));
			}

			const auto total = [](const std::vector<float> &extents, float between) {
				float sum = 0.0f;
				for (const float extent : extents) {
					sum += extent;
				}
				return extents.empty() ? 0.0f : sum + between * static_cast<float>(extents.size() - 1);
			};

			// **Spare room is shared evenly, not proportionally.** Roblox fills
			// the empty space; an even share is the reading under which two
			// columns of very different content end up the same width, which is
			// what a table with a header row looks like.
			const auto fill = [](std::vector<float> &extents, float slack) {
				if (extents.empty() || !(slack > 0.0f)) {
					return;
				}
				const float each = slack / static_cast<float>(extents.size());
				for (float &extent : extents) {
					extent += each;
				}
			};

			if (layout.FillEmptySpaceColumns) {
				fill(cellExtent, along(span) - total(cellExtent, along(gap)));
			}
			if (layout.FillEmptySpaceRows) {
				fill(lineExtent, across(span) - total(lineExtent, across(gap)));
			}

			const float usedAlong = total(cellExtent, along(gap));
			const float usedAcross = total(lineExtent, across(gap));

			const float startAlong = AlignedStart(
				along(span),
				usedAlong,
				stacked ? static_cast<int>(layout.Horizontal) : static_cast<int>(layout.Vertical)
			);
			const float startAcross = AlignedStart(
				across(span),
				usedAcross,
				stacked ? static_cast<int>(layout.Vertical) : static_cast<int>(layout.Horizontal)
			);

			const auto corner = [&](float alongAt, float acrossAt) {
				return stacked ? Vector2{area.Min.X + alongAt, area.Min.Y + acrossAt}
							   : Vector2{area.Min.X + acrossAt, area.Min.Y + alongAt};
			};
			const auto extent = [&](float alongAt, float acrossAt) {
				return stacked ? Vector2{alongAt, acrossAt} : Vector2{acrossAt, alongAt};
			};

			size_t placed = 0;
			float acrossAt = startAcross;

			for (size_t line = 0; line < rows.size(); line++) {
				if (rows[line].Found.Walk->Skips(rows[line].Node, depth)) {
					acrossAt += lineExtent[line] + across(gap);
					continue;
				}
				const Rect rowRect =
					FromCorner(corner(startAlong, acrossAt), extent(usedAlong, lineExtent[line]));

				Resolved value;
				value.AbsolutePosition = rowRect.Min;
				value.AbsoluteSize = rowRect.Size();
				value.AbsoluteRotation = rotation;
				value.Clip = clip;
				value.Depth = depth;
				value.Scale = rows[line].Found.Scale;
				value.Rendered = true;
				rows[line].Found.Walk->Write(rows[line].Node, value);
				placed++;

				const Element *rowElement = store.Get<Element>(rows[line].Node);
				const Rect inner =
					rowElement != nullptr && rowElement->ClipsDescendants ? clip.Intersection(rowRect) : clip;

				float alongAt = startAlong;
				for (size_t column = 0; column < table[line].size(); column++) {
					const Rect cellRect =
						FromCorner(corner(alongAt, acrossAt), extent(cellExtent[column], lineExtent[line]));
					placed += Place(
						store,
						table[line][column].Node,
						cellRect,
						inner,
						depth + 1,
						rotation,
						table[line][column].Found
					);
					alongAt += cellExtent[column] + along(gap);
				}

				acrossAt += lineExtent[line] + across(gap);
			}

			return placed;
		}

		// How hard the rubber band pulls back, as a time constant in seconds.
		//
		// **An exponential decay rather than a spring integration.** A spring
		// needs a velocity and a step; a decay is a closed form, which is what
		// makes the recovery a function of elapsed time - frame-rate
		// independent by construction, and a thing a suite states rather than
		// steps a hundred frames to reach.
		constexpr float ELASTIC_SPRING_SECONDS = 0.12f;

		// Below this the canvas is back and the state is dropped, so a settled
		// frame stops folding a new number every tick.
		constexpr float ELASTIC_SETTLED_PIXELS = 0.5f;

		// Resolves every scrolling frame's rubber band against the clock, once.
		//
		// Held: the canvas sits where the drag put it. Let go: it comes back
		// along a decay whose zero is the end of the canvas.
		//
		// @param store   The world.
		// @param seconds The caller's clock. Only differences are read.
		void AdvanceScrolling(Store &store, double seconds, Entity collector = ecs::NULL_ENTITY) {
			std::vector<Entity> frames;
			store.Each<const ScrollMotion>([&](Entity entity, const ScrollMotion &) {
				if (!IsPlayerGuiSource(store, entity) &&
					(collector == ecs::NULL_ENTITY || store.IsDescendantOf(entity, collector))) {
					frames.push_back(entity);
				}
			});

			for (const Entity entity : frames) {
				const ScrollMotion *had = store.Get<ScrollMotion>(entity);
				if (had == nullptr) {
					continue;
				}
				ScrollMotion motion = *had;

				if (motion.Held) {
					// A held canvas is wherever the hand put it, and the spring
					// has not been let go of yet.
					motion.Overshoot = motion.Pull;
					motion.ReleasedAt = -1.0;
					store.Set(entity, motion);
					continue;
				}

				// **Stamped here rather than by the router**, which is what
				// keeps the clock in one place. The router says "this was let
				// go of"; the first layout after that says when.
				if (motion.ReleasedAt < 0.0) {
					motion.Released = motion.Pull;
					motion.Pull = core::Vector2{};
					motion.ReleasedAt = seconds;
				}

				const auto since = static_cast<float>(seconds - motion.ReleasedAt);
				const float decay = std::exp(-std::max(since, 0.0f) / ELASTIC_SPRING_SECONDS);
				motion.Overshoot = core::Vector2{motion.Released.X * decay, motion.Released.Y * decay};

				if (std::abs(motion.Overshoot.X) < ELASTIC_SETTLED_PIXELS &&
					std::abs(motion.Overshoot.Y) < ELASTIC_SETTLED_PIXELS) {
					// Settled. Everything back to rest, so the fold below stops
					// moving and the list stops rebuilding.
					motion = ScrollMotion{};
				}

				store.Set(entity, motion);
			}
		}

		// Resolves every page layout's slide against the clock, once.
		//
		// **Before the walk rather than inside it, and that is the whole design
		// of this feature.** `Place` is recursive and reached from five run
		// functions; threading a clock through all of them to serve one caller
		// would put a time argument on every layout in the module. One pass
		// over a packed column beforehand leaves the recursion exactly as
		// clock-free as it was, and leaves `Alpha` - a number - as the only
		// thing `RunPages` has to read.
		//
		// @param store   The world.
		// @param seconds The caller's clock. Only differences are read.
		void AdvancePages(Store &store, double seconds, Entity collector = ecs::NULL_ENTITY) {
			// **Collected before anything is written**, for the reason the
			// collector walk gives: `store.Set` can move a row between
			// archetypes, and moving one out from under the query walking it is
			// what `Store::Each`'s deferral exists to prevent.
			std::vector<Entity> layouts;
			store.Each<const PageLayout>([&](Entity entity, const PageLayout &) {
				if (!IsPlayerGuiSource(store, entity) &&
					(collector == ecs::NULL_ENTITY || store.IsDescendantOf(entity, collector))) {
					layouts.push_back(entity);
				}
			});

			for (const Entity entity : layouts) {
				const PageLayout *layout = store.Get<PageLayout>(entity);
				if (layout == nullptr) {
					continue;
				}

				PageMotion motion;
				if (const PageMotion *had = store.Get<PageMotion>(entity)) {
					motion = *had;
				}

				// **The first sight of a layout adopts its page rather than
				// sliding to it**, and that distinction is the whole difference
				// between an interface that opens and one that swings into
				// place every time it is shown. A `UIPageLayout` authored with
				// `CurrentPage` already set is describing where it *starts*; a
				// script assigning the same property later is asking for a
				// jump, and only the second is motion.
				//
				// `StartedAt` is the marker, which is why it is written here
				// even when nothing moved: negative means this layout has never
				// been resolved.
				if (motion.StartedAt < 0.0) {
					motion.From = layout->CurrentPage;
					motion.To = layout->CurrentPage;
					motion.StartedAt = seconds;
					motion.Alpha = 1.0f;
				} else if (motion.To != layout->CurrentPage) {
					// **A jump is noticed rather than announced.** There is no
					// `JumpTo` to hook and no setter this module owns - the
					// class table writes `CurrentPage` straight into the
					// component - so the difference between what is wanted and
					// what was wanted last time is the event.
					motion.From = motion.To;
					motion.To = layout->CurrentPage;
					motion.StartedAt = seconds;
					motion.Alpha = 0.0f;
				}

				const bool moving = motion.From != motion.To && motion.StartedAt >= 0.0;
				const bool tweens = moving && layout->Animated && layout->TweenTime > 0.0f;

				if (!moving) {
					motion.Alpha = 1.0f;
				} else if (!tweens) {
					// **`Animated` off and a zero `TweenTime` both cut**, and
					// they are still two properties: one says this layout does
					// not animate and the other says it animates over no time.
					motion.From = motion.To;
					motion.Alpha = 1.0f;
				} else {
					const double elapsed = seconds - motion.StartedAt;
					const float through = static_cast<float>(elapsed / layout->TweenTime);
					motion.Alpha = core::TweenInfo::Ease(through, layout->Easing, layout->EasingWay);

					// **Settled by collapsing `From` onto `To`**, which is what
					// stops the signature moving once the slide is over. A
					// layout left "animating at alpha 1" would fold a different
					// number every frame and rebuild the whole list forever.
					if (through >= 1.0f) {
						motion.From = motion.To;
						motion.Alpha = 1.0f;
					}
				}

				store.Set(entity, motion);
			}
		}

		// Shows one of the parent's children and slides the rest aside.
		//
		// Every page is the parent's own size and sits one step further along
		// than the one before it, so the strip moves under the container rather
		// than the pages moving inside it.
		//
		// **The slide is a fractional page index rather than an integer one.**
		// `AdvancePages` has already turned the clock into `PageMotion::Alpha`,
		// so all this does is put the strip between two pages instead of on one
		// - which is why nothing here reads a time and why an overshooting
		// curve needs no special case.
		size_t RunPages(
			const Store &store,
			Entity owner,
			const PageLayout &layout,
			std::vector<Item> &items,
			const Rect &area,
			const Rect &clip,
			int depth,
			float rotation,
			float scale
		) {
			Sort(items, layout.Order);

			const Vector2 span = area.Size();
			const bool horizontal = layout.Direction == FillDirection::Horizontal;
			const float step =
				(horizontal ? span.X : span.Y) + Pixels(layout.Padding, horizontal ? span.X : span.Y, scale);

			// Which page is under the container. An unset or stale `CurrentPage`
			// is the first one, which is what an author who set nothing means and
			// what a page destroyed while it was showing leaves behind.
			const auto indexOf = [&items](Entity page) {
				for (size_t index = 0; index < items.size(); index++) {
					if (items[index].Node == page) {
						return static_cast<float>(index);
					}
				}
				return 0.0f;
			};

			const auto count = static_cast<int32_t>(items.size());

			// **Wrapping is applied to the *distance* as well as to each page's
			// offset**, and it has to be: a three-page carousel jumping from the
			// last page to the first should slide one step forward, not two
			// steps back past everything. Without this the loop reads as a
			// rewind, which is the one thing `Circular` exists to prevent.
			const auto shortest = [&](float from, float to) {
				float delta = to - from;
				if (layout.Circular && count > 0) {
					const auto whole = static_cast<float>(count);
					if (delta > whole * 0.5f) {
						delta -= whole;
					} else if (delta < -whole * 0.5f) {
						delta += whole;
					}
				}
				return delta;
			};

			float current = indexOf(layout.CurrentPage);
			if (const PageMotion *motion = store.Get<PageMotion>(owner);
				motion != nullptr && motion->From != motion->To) {
				const float from = indexOf(motion->From);
				current = from + shortest(from, indexOf(motion->To)) * motion->Alpha;
			}

			size_t placed = 0;

			for (size_t index = 0; index < items.size(); index++) {
				float offset = static_cast<float>(index) - current;

				// **Wrapped to the nearer side**, which is what makes a circular
				// strip read as a loop: the page before the first is drawn just
				// off the near edge rather than at the far end of everything.
				if (layout.Circular && count > 0) {
					const auto whole = static_cast<float>(count);
					if (offset > whole * 0.5f) {
						offset -= whole;
					} else if (offset < -whole * 0.5f) {
						offset += whole;
					}
				}

				const float slide = offset * step;
				const Vector2 corner = horizontal ? Vector2{area.Min.X + slide, area.Min.Y}
												  : Vector2{area.Min.X, area.Min.Y + slide};

				placed += Place(
					store,
					items[index].Node,
					FromCorner(corner, span),
					clip,
					depth,
					rotation,
					items[index].Found
				);
			}

			return placed;
		}

		// Places one element by its own position and anchor.
		size_t Free(
			const Store &store,
			const Element &element,
			Entity instance,
			const Scan &found,
			const Vector2 &size,
			const Rect &area,
			const Rect &clip,
			int depth,
			float rotation,
			float scale
		) {
			const Vector2 anchored = Pixels(PresentationPosition(element, found.Mods), area.Size(), scale);
			const Vector2 corner{
				area.Min.X + anchored.X - element.AnchorPoint.X * size.X,
				area.Min.Y + anchored.Y - element.AnchorPoint.Y * size.Y,
			};
			return Place(store, instance, FromCorner(corner, size), clip, depth, rotation, found);
		}

		// Places what is inside a container, by its layout modifier or freely.
		// Serves an element and a collector alike.
		//
		// @param owner What the modifiers sit under.
		// @param area  The container's rectangle inside its padding.
		// @param depth The container's own depth; its children are one deeper.
		size_t Arrange(
			const Store &store,
			Entity owner,
			const Scan &scan,
			const Rect &area,
			const Rect &inner,
			int depth,
			float total,
			std::vector<Entity> &arena
		) {
			const Modifiers &modifiers = scan.Mods;
			size_t placed = 0;

			// This level's scratch. Live only until the loops below finish with
			// it: every recursive call uses the next level's, and by the time
			// this one returns nothing is reading it.
			std::vector<Item> &items = ScratchAt(depth);

			ChildItems(store, scan, area.Size(), depth, SortsByName(modifiers), items, arena);

			// **One layout wins and the order is the declaration order.** Two on
			// one container is an authoring mistake with no sensible reading -
			// there is no arrangement that is both a grid and a page strip - so
			// the first found decides rather than the two fighting per frame.
			// Which of the four won is invisible afterwards, and an author who
			// added the second one sees the first one's arrangement with nothing
			// mentioning the one that was ignored.
			if (const int arrangements = (modifiers.List != nullptr) + (modifiers.Grid != nullptr) +
										 (modifiers.Table != nullptr) + (modifiers.Page != nullptr);
				arrangements > 1) {
				ENGINE_WARN_EVERY(
					5.0,
					"entity {} carries {} layout modifiers; {} wins and the rest are ignored",
					owner.Id,
					arrangements,
					modifiers.List != nullptr	 ? "list"
					: modifiers.Grid != nullptr	 ? "grid"
					: modifiers.Table != nullptr ? "table"
												 : "page"
				);
			}

			if (modifiers.List != nullptr) {
				placed += RunList(store, *modifiers.List, items, area, inner, depth + 1, total, scan.Scale);
			} else if (modifiers.Grid != nullptr) {
				placed += RunGrid(
					store, *modifiers.Grid, modifiers, items, area, inner, depth + 1, total, scan.Scale
				);
			} else if (modifiers.Table != nullptr) {
				placed += RunTable(
					store, *modifiers.Table, items, area, inner, depth + 1, total, scan.Scale, arena
				);
			} else if (modifiers.Page != nullptr) {
				placed += RunPages(
					store, modifiers.PageOn, *modifiers.Page, items, area, inner, depth + 1, total, scan.Scale
				);
			} else {
				for (const Item &item : items) {
					const Element *child = store.Get<Element>(item.Node);
					placed += Free(
						store,
						*child,
						item.Node,
						item.Found,
						item.Size,
						area,
						inner,
						depth + 1,
						total,
						scan.Scale
					);
				}
			}

			// A hidden element takes no room in the arrangement and is not drawn, but
			// a script may still ask where it would be.
			if (const Entity wanted = scan.Walk->Wanted(depth + 1);
				wanted != ecs::NULL_ENTITY && !scan.Walk->Read->Found) {
				if (const Element *hidden = store.Get<Element>(wanted);
					hidden != nullptr && !hidden->Visible) {
					Scan found;
					const Vector2 size =
						Measure(store, wanted, area.Size(), depth, found, arena, *scan.Walk, scan.Scale);
					placed +=
						Free(store, *hidden, wanted, found, size, area, inner, depth + 1, total, scan.Scale);
				}
			}

			return placed;
		}

		// Writes one node's `Resolved` and descends.
		//
		// `rect` is where this node goes and is already final - a list layout
		// decided it, or the caller resolved the node's own `UDim2`. Splitting
		// the decision out is what lets one function serve both.
		// @param known The node's modifiers when the caller already walked for
		//        them - which every recursive caller has, because measuring a
		//        child is what produced its size. Null at the roots, where
		//        nothing has measured anything yet.
		size_t Place(
			const Store &store,
			Entity instance,
			const Rect &rect,
			const Rect &clip,
			int depth,
			float rotation,
			const Scan &scan,
			bool virtualTemplate
		) {
			const Pass &walk = *scan.Walk;
			if (walk.Skips(instance, depth)) return 0;
			if (depth > MAXIMUM_DEPTH) {
				// `Store::SetParent` refuses a cycle, so reaching this means
				// something built a tree deeper than any interface is, or built
				// one another way. Either is a subtree that stops being placed
				// while everything above it keeps drawing.
				ENGINE_WARN_EVERY(
					5.0,
					"layout stopped at depth {} under entity {}; the subtree is not placed",
					depth,
					instance.Id
				);
				return 0;
			}

			const Element *element = store.Get<Element>(instance);
			if (element == nullptr) {
				return 0;
			}

			// Not marked unrendered here - every `Resolved` was cleared before
			// the walk began, so a subtree the walk does not enter is already
			// saying it is not on screen. That is one pass over a packed column
			// instead of a recursion per hidden node, and it cannot miss a
			// branch the way a hook on every parenting path can.
			if (!element->Visible && !virtualTemplate && walk.Read == nullptr) {
				return 0;
			}

			const Modifiers &modifiers = scan.Mods;

			const float total = rotation + element->Rotation;

			Resolved value;
			value.AbsolutePosition = rect.Min;
			value.AbsoluteSize = rect.Size();
			value.AbsoluteRotation = total;
			value.Clip = clip;
			value.Depth = depth;
			value.Scale = scan.Scale;
			value.Rendered = true;

			if (const Label *label = store.Get<Label>(instance)) {
				bool rightToLeft = false;
				const std::string text = ResolveText(store, instance, *label, walk.Text, &rightToLeft);
				const detail::ResolvedShaping shaping = detail::ShapingOf(store, instance, rightToLeft);
				const std::string visible = DrawnText(*label, text);
				const Insets insets = InsetsOf(modifiers.Inset, rect.Size(), scan.Scale);
				value.TextMin = Vector2{insets.Left, insets.Top};
				value.TextMax = Vector2{rect.Width() - insets.Right, rect.Height() - insets.Bottom};
				const Vector2 box = value.TextMax - value.TextMin;
				value.TextSize = FittedTextSize(
					*label,
					shaping,
					visible,
					box,
					modifiers.TextLimits ? &*modifiers.TextLimits : nullptr,
					scan.Scale * walk.Text.LayoutScale,
					walk.Text.Fonts
				);
				value.TextBounds = TextExtent(
					walk.Text.Fonts, *label, shaping, visible, static_cast<float>(value.TextSize), box.X
				);
				value.TextFits = value.TextBounds.X <= box.X + detail::TEXT_WIDTH_SLACK &&
								 value.TextBounds.Y <= box.Y + detail::TEXT_WIDTH_SLACK;
			}

			walk.Write(instance, value);

			// **The clip is intersected here and inherited downwards**, so a
			// node clipped by three ancestors costs three intersections in
			// total rather than three per descendant.
			// A NodeCanvas's content lives in its own panned and zoomed space,
			// where the canvas rectangle and anything clipping it are not where
			// they look: its children are laid out unclipped, and the compile
			// clips what it draws to the canvas on screen after the transform.
			// A CanvasGroup is one picture the size of its rectangle, so it
			// cuts whatever its transparency is and whatever it was told.
			const bool cuts = element->ClipsDescendants || store.Get<Group>(instance) != nullptr;
			const Vector2 middle = rect.Center();
			const Rect inner =
				store.Get<NodeCanvas>(instance) != nullptr
					? Rect{middle - Vector2{UNCLIPPED_REACH, UNCLIPPED_REACH}, middle + Vector2{UNCLIPPED_REACH, UNCLIPPED_REACH}}
				: cuts ? clip.Intersection(rect)
					   : clip;

			// **Marked before the children are measured and released after they
			// are placed.** Measuring each child appends that child's own
			// children, and every one of those runs has to survive until its
			// owner is placed - which is after all of its siblings were measured
			// on top of it. Releasing to the mark at the end drops the whole
			// generation at once, so the arena's high-water mark is the widest
			// path through the tree rather than the tree.
			//
			// **Opened before the content area rather than after it**, because
			// `AutomaticCanvas` measures the children to size the canvas and that
			// measure appends to the same arena.
			std::vector<Entity> &arena = ChildArena();
			const ArenaScope scope(arena);

			Rect area;
			ScrollState scrolled;
			if (ContentArea(store, instance, rect, modifiers, scan, depth, arena, area, scrolled)) {
				if (walk.Output != nullptr) {
					walk.Output->Set(instance, scrolled);
				} else if (walk.Answers(instance)) {
					walk.Read->Scroll = scrolled;
				}
			}
			if (walk.Answers(instance)) return 1;
			size_t placed = 1;
			if (modifiers.Collection != nullptr && modifiers.CollectionTemplate != ecs::NULL_ENTITY &&
				modifiers.Collection->FixedExtent > 0.0f) {
				// A collection's strides are pixels on screen, so its cells are too.
				Scan templateScan;
				const Vector2 templateSize = Measure(
					store,
					modifiers.CollectionTemplate,
					area.Size(),
					depth + 1,
					templateScan,
					arena,
					walk,
					1.0f
				);
				const Vector2 pageOffset =
					VirtualCellPosition(*modifiers.Collection, modifiers.Collection->Page.First);
				const Vector2 placedSize = modifiers.Collection->LayoutPolicy == VirtualLayoutPolicy::Grid
											   ? modifiers.Collection->GridCellStride
											   : templateSize;
				placed += Place(
					store,
					modifiers.CollectionTemplate,
					FromCorner(area.Min + pageOffset, placedSize),
					inner,
					depth + 1,
					total,
					templateScan,
					true
				);
			}

			return placed + Arrange(store, instance, scan, area, inner, depth, total, arena);
		}

		bool ValidDisplay(const Screen &screen) {
			const auto extent = [](float value) { return std::isfinite(value) && value >= 0.0f; };
			const auto scale = [](float value) { return std::isfinite(value) && value > 0.0f; };
			const auto insets = [&extent](const DisplayInsets &value) {
				return extent(value.Left) && extent(value.Top) && extent(value.Right) && extent(value.Bottom);
			};
			return extent(screen.Width) && extent(screen.Height) && scale(screen.FramebufferScale) &&
				   scale(screen.DevicePixelRatio) && scale(screen.TextScale) &&
				   scale(screen.InterfaceScale) && extent(screen.TopInset) && insets(screen.SafeArea) &&
				   insets(screen.Occluded);
		}

		Screen CollectorProfile(const Screen &screen) {
			Screen logical = screen;
			const float inverse = 1.0f / screen.InterfaceScale;
			logical.Width *= inverse;
			logical.Height *= inverse;
			logical.SafeArea.Left *= inverse;
			logical.SafeArea.Top *= inverse;
			logical.SafeArea.Right *= inverse;
			logical.SafeArea.Bottom *= inverse;
			logical.Occluded.Left *= inverse;
			logical.Occluded.Top *= inverse;
			logical.Occluded.Right *= inverse;
			logical.Occluded.Bottom *= inverse;
			logical.TopInset *= inverse;
			logical.InterfaceScale = 1.0f;
			return logical;
		}

		// The rectangle one collector's roots lay out inside.
		//
		// @param clip Filled with the rectangle the subtree is cut to, which is
		//        `out` for a collector that clips and a very large rectangle for
		//        one that does not. **Two outputs rather than one**, because a
		//        `SurfaceGui` with `ClipsDescendants` off still lays its children
		//        out against the canvas and merely draws them past its edge - the
		//        two rectangles answer different questions and folding them into
		//        one would make an unclipped surface resolve every `UDim2` scale
		//        against a million pixels.
		// @return `false` for a collector that has no world-owned canvas. A
		//         `PluginGui` instead enters through `LayoutCollector` with the
		//         rectangle its host chose.
		bool ApplyCollectorScale(
			const Layer *layer,
			bool screenCollector,
			const Screen &screen,
			Rect &out,
			Rect &clip,
			CanvasTransform &transform
		) {
			const float displayScale = screenCollector ? screen.InterfaceScale : 1.0f;
			transform.Origin = Vector2::Zero;
			transform.Scale = Vector2{displayScale, displayScale};
			if (layer == nullptr || !std::isfinite(layer->ReferenceResolution.X) ||
				!std::isfinite(layer->ReferenceResolution.Y) || !(layer->ReferenceResolution.X > 0.0f) ||
				!(layer->ReferenceResolution.Y > 0.0f)) {
				return true;
			}

			const Vector2 available = out.Size();
			if (!(available.X > 0.0f) || !(available.Y > 0.0f)) {
				return false;
			}
			Vector2 scale{1.0f, 1.0f};
			switch (layer->ScaleMode) {
			case CollectorScaleMode::Stretch:
				scale = Vector2{
					available.X / layer->ReferenceResolution.X, available.Y / layer->ReferenceResolution.Y
				};
				break;
			case CollectorScaleMode::Fit:
			case CollectorScaleMode::Fill:
			case CollectorScaleMode::Integer: {
				const float fit = std::min(
					available.X / layer->ReferenceResolution.X, available.Y / layer->ReferenceResolution.Y
				);
				const float uniform = layer->ScaleMode == CollectorScaleMode::Fill
										  ? std::max(
												available.X / layer->ReferenceResolution.X,
												available.Y / layer->ReferenceResolution.Y
											)
									  : layer->ScaleMode == CollectorScaleMode::Integer
										  ? std::max(std::floor(fit), 1.0f)
										  : fit;
				if (std::isfinite(uniform) && uniform > 0.0f) scale = Vector2{uniform, uniform};
				break;
			}
			case CollectorScaleMode::None:
				break;
			}

			const Vector2 fitted{
				layer->ReferenceResolution.X * scale.X, layer->ReferenceResolution.Y * scale.Y
			};
			const Vector2 localOrigin{
				out.Min.X + (available.X - fitted.X) * 0.5f,
				out.Min.Y + (available.Y - fitted.Y) * 0.5f,
			};
			const auto inverse = [&](Vector2 point) {
				return Vector2{(point.X - localOrigin.X) / scale.X, (point.Y - localOrigin.Y) / scale.Y};
			};
			clip = Rect{inverse(clip.Min), inverse(clip.Max)};
			out = Rect{Vector2::Zero, layer->ReferenceResolution};
			transform.Origin = localOrigin * displayScale;
			transform.Scale = Vector2{scale.X * displayScale, scale.Y * displayScale};
			return true;
		}

		bool CanvasFor(
			const Store &store,
			Entity collector,
			const Screen &screen,
			Canvas &canvas,
			Rect &clip,
			CanvasTransform &transform
		) {
			const LayoutIds &ids = LayoutClasses();
			Rect &out = canvas.Area;
			canvas = {};

			const auto unclipped = [](const Rect &canvas) {
				const Vector2 centre{
					(canvas.Min.X + canvas.Max.X) * 0.5f,
					(canvas.Min.Y + canvas.Max.Y) * 0.5f,
				};
				return Rect{
					Vector2{centre.X - UNCLIPPED_REACH, centre.Y - UNCLIPPED_REACH},
					Vector2{centre.X + UNCLIPPED_REACH, centre.Y + UNCLIPPED_REACH},
				};
			};

			if (store.IsA(collector, ids.ScreenGui)) {
				if (!ValidDisplay(screen)) {
					return false;
				}
				const Layer *layer = store.Get<Layer>(collector);
				const Layer authored = layer != nullptr ? *layer : Layer{};
				out = InsetArea(screen, authored.SafeInsets);

				// **A screen gui always clips**, to the screen or to the part of it
				// no cutout covers, and not to its own canvas: an element placed past
				// the canvas's edge shows under a top bar, as on Roblox.
				const Rect whole = InsetArea(screen, ScreenInsets::None);
				const Rect safe = InsetArea(screen, ScreenInsets::DeviceSafeInsets);
				const bool cut = authored.ClipToDeviceSafeArea && authored.SafeInsets != ScreenInsets::None;
				clip = cut ? safe : whole;
				if (!ApplyCollectorScale(layer, true, screen, out, clip, transform)) return false;

				const auto inCanvas = [&](const Rect &rect) {
					const auto point = [&](Vector2 at) {
						return Vector2{
							(at.X * screen.InterfaceScale - transform.Origin.X) / transform.Scale.X,
							(at.Y * screen.InterfaceScale - transform.Origin.Y) / transform.Scale.Y,
						};
					};
					return Rect{point(rect.Min), point(rect.Max)};
				};
				canvas.Screen = inCanvas(whole);
				if (authored.Compatibility == SafeAreaCompatibility::FullscreenExtension && !(safe == whole))
					canvas.Covered = inCanvas(safe);
				return true;
			}

			// **What a host resolved wins, and its absence is not a failure.**
			// `SpatialCanvas` is written by whoever holds the camera and the
			// world - the multiplication `D00022` said belongs to whoever has
			// both operands - and a world nobody is drawing simply has none. The
			// authored fallbacks below are then the answer rather than a
			// degraded one: a `SurfaceGui` in `FixedSize` mode wanted its pixel
			// size all along, and a headless test asserting a layout wants a
			// number that does not depend on where a camera happens to be.
			const SpatialCanvas *resolved = store.Get<SpatialCanvas>(collector);
			if (resolved != nullptr && !resolved->Visible) {
				return false;
			}

			if (const Surface *surface = store.Get<Surface>(collector);
				surface != nullptr && store.IsA(collector, ids.SurfaceGui)) {
				out = Rect{Vector2::Zero, resolved != nullptr ? resolved->Size : surface->CanvasSize};
				clip = surface->ClipsDescendants ? out : unclipped(out);
				return ApplyCollectorScale(store.Get<Layer>(collector), false, screen, out, clip, transform);
			}

			if (const Billboard *billboard = store.Get<Billboard>(collector);
				billboard != nullptr && store.IsA(collector, ids.BillboardGui)) {
				// Offset only when nothing resolved one - a billboard's scale is
				// in studs against the screen it is projected onto, so without a
				// camera there is no number to multiply it by.
				out = Rect{
					Vector2::Zero,
					resolved != nullptr ? resolved->Size
										: Vector2{billboard->Size.X.Offset, billboard->Size.Y.Offset},
				};
				clip = billboard->ClipsDescendants ? out : unclipped(out);
				return ApplyCollectorScale(store.Get<Layer>(collector), false, screen, out, clip, transform);
			}

			return false;
		}

		// Places a collector's tree inside its canvas. Layout, padding and scale
		// modifiers directly under the collector work as they do under a frame.
		size_t PlaceCollector(
			const Store &store,
			Entity collector,
			const Canvas &placement,
			const Rect &clip,
			const CanvasTransform &transform,
			const Pass &walk
		) {
			const Rect &canvas = placement.Area;
			// The collector's own child run stays on the arena while its tree is
			// placed, and every handle is released on return or throw.
			std::vector<Entity> &arena = ChildArena();
			const ArenaScope scope(arena);
			Scan scan = ScanChildren(store, collector, arena);
			scan.Walk = &walk;
			scan.Scale = scan.Mods.Factor != nullptr ? scan.Mods.Factor->Factor : 1.0f;
			const Insets insets = InsetsOf(scan.Mods.Inset, canvas.Size(), scan.Scale);

			if (walk.Output != nullptr) {
				walk.Output->Set(collector, placement);
				walk.Output->Set(collector, transform);

				Resolved value;
				value.AbsolutePosition = canvas.Min;
				value.AbsoluteSize = canvas.Size();
				value.Clip = clip;
				value.Rendered = true;
				walk.Output->Set(collector, value);
			}

			const Rect area{
				canvas.Min + Vector2{insets.Left, insets.Top},
				canvas.Max - Vector2{insets.Right, insets.Bottom}
			};
			return Arrange(store, collector, scan, area, clip, 0, 0.0f, arena);
		}

		void ReportPlaced(size_t placed) {
			if (placed == 0) {
				return;
			}
			core::Metrics::Count("gui.layout.placed", static_cast<double>(placed));
			core::FrameGraph::Count(
				"gui elements placed", core::ProfileCategory::Interface, static_cast<double>(placed)
			);
			ENGINE_TRACE("laid out {} element(s)", placed);
		}
	}

	namespace detail {
		ChildArenaScratch ReadChildArenaScratch() {
			const auto &arena = ChildArena();
			return {arena.size(), arena.capacity(), arena.capacity() * sizeof(Entity)};
		}
	}

	void ReconcileVirtualCollectionAnchors(Store &store, Entity collector) {
		std::vector<Entity> collections;
		store.Each<const VirtualCollection>([&](Entity entity, const VirtualCollection &) {
			if (!IsPlayerGuiSource(store, entity) &&
				(collector == ecs::NULL_ENTITY || store.IsDescendantOf(entity, collector)))
				collections.push_back(entity);
		});
		for (const Entity entity : collections) {
			const VirtualCollection *source = store.Get<VirtualCollection>(entity);
			const VirtualAnchorState *previous = store.Get<VirtualAnchorState>(entity);
			const Entity frame = store.ParentOf(entity);
			const Scrolling *scrolling = store.Get<Scrolling>(frame);
			if (source == nullptr || previous == nullptr || scrolling == nullptr ||
				previous->Revision == source->Revision || !ValidateVirtualCollection(*source))
				continue;
			if (!previous->Key.empty()) {
				if (const VirtualRecord *record = FindVirtualRecord(*source, previous->Key);
					record != nullptr) {
					const uint32_t index =
						source->Page.First + static_cast<uint32_t>(record - source->Page.Records.data());
					Scrolling adjusted = *scrolling;
					adjusted.CanvasPosition.Y =
						std::max(0.0f, VirtualExtentBefore(*source, index) - previous->OffsetY);
					store.Set(frame, adjusted);
				}
			}
			VirtualAnchorState updated = *previous;
			updated.Revision = source->Revision;
			store.Set(entity, updated);
		}
	}

	namespace {
		void RefreshVirtualCollectionAnchors(Store &store, Entity collector) {
			std::vector<Entity> collections;
			store.Each<const VirtualCollection>([&](Entity entity, const VirtualCollection &) {
				if (!IsPlayerGuiSource(store, entity) &&
					(collector == ecs::NULL_ENTITY || store.IsDescendantOf(entity, collector)))
					collections.push_back(entity);
			});
			for (const Entity entity : collections) {
				const VirtualCollection *source = store.Get<VirtualCollection>(entity);
				const Entity frame = store.ParentOf(entity);
				const Scrolling *scrolling = store.Get<Scrolling>(frame);
				const ScrollState *window = store.Get<ScrollState>(frame);
				if (source == nullptr || scrolling == nullptr || window == nullptr ||
					!ValidateVirtualCollection(*source))
					continue;
				const float top = std::clamp(
					scrolling->CanvasPosition.Y,
					0.0f,
					std::max(window->CanvasSize.Y - window->WindowSize.Y, 0.0f)
				);
				float recordTop = VirtualExtentBefore(*source, source->Page.First);
				VirtualAnchorState anchor;
				anchor.Revision = source->Revision;
				for (const VirtualRecord &record : source->Page.Records) {
					const float bottom = recordTop + VirtualExtentOf(*source, record);
					if (bottom > top && recordTop < top + window->WindowSize.Y) {
						anchor.Key = record.Key;
						anchor.OffsetY = recordTop - top;
						break;
					}
					recordTop = bottom;
				}
				const VirtualAnchorState *old = store.Get<VirtualAnchorState>(entity);
				if (old == nullptr || old->Revision != anchor.Revision || old->Key != anchor.Key ||
					old->OffsetY != anchor.OffsetY)
					store.Set(entity, anchor);
			}
		}
	}

	namespace {
		template <class... T> uint64_t SumVersions(const Store &store) {
			return (store.ComponentMutationVersion(ecs::Components::Of<T>()) + ...);
		}

		// A number that moves when anything a layout reads is written. Every term
		// only grows, so the sum repeats only while nothing changed.
		uint64_t LayoutVersions(const Store &store) {
			return SumVersions<
				ecs::Hierarchy,
				Element,
				Label,
				LabelPresentation,
				LabelShaping,
				LabelLocalizationArguments,
				LocalizationScope,
				LocalizationCache,
				Scrolling,
				ScrollMotion,
				VirtualCollection,
				Layer,
				Surface,
				Billboard,
				SpatialCanvas,
				Padding,
				ListLayout,
				GridLayout,
				TableLayout,
				PageLayout,
				PageMotion,
				PresentationState,
				AspectRatio,
				SizeLimits,
				TextSizeLimits,
				Scale,
				ElementModifiers,
				FlexItem>(store);
		}

		void Remember(Store &store, Entity panel, const Screen &screen, const TextResolutionRequest &text) {
			if (store.Resource<LayoutMemory>() == nullptr) store.SetResource(LayoutMemory{});
			LayoutMemory &memory = *store.ResourceMutable<LayoutMemory>();
			if (panel == ecs::NULL_ENTITY) {
				memory.Display = screen;
			} else {
				std::erase_if(memory.Panels, [&](const auto &entry) {
					return entry.first == panel || !store.Alive(entry.first);
				});
				memory.Panels.emplace_back(panel, screen);
			}
			memory.Fonts = text.Fonts != nullptr ? *text.Fonts : FontPackage{};
			memory.Locale = text.Locale;
			memory.StudioMissingLocalizationMarker = text.StudioMissingLocalizationMarker;
			// A panel is one collector, so it says nothing about the rest.
			if (panel == ecs::NULL_ENTITY) {
				memory.Versions = LayoutVersions(store);
				memory.Passes++;
			}
		}

		// Resolves one element without writing. Returns whether it has a place.
		bool ResolveOne(const Store &store, const LayoutMemory &memory, Entity instance, Reading &reading) {
			const LayoutIds &ids = LayoutClasses();
			std::vector<Entity> path;
			Entity collector = instance;
			while (collector != ecs::NULL_ENTITY && !store.IsA(collector, ids.Collector)) {
				if (store.Get<Element>(collector) == nullptr || path.size() > MAXIMUM_DEPTH) return false;
				path.push_back(collector);
				collector = store.ParentOf(collector);
			}
			if (collector == ecs::NULL_ENTITY || IsPlayerGuiSource(store, collector)) return false;
			std::reverse(path.begin(), path.end());

			const auto panel =
				std::find_if(memory.Panels.begin(), memory.Panels.end(), [&](const auto &entry) {
					return entry.first == collector;
				});
			const Screen &screen = panel != memory.Panels.end() ? panel->second : memory.Display;
			if (!ValidDisplay(screen)) return false;
			Canvas canvas;
			Rect clip;
			CanvasTransform transform;
			if (panel != memory.Panels.end()) {
				const Screen logical = CollectorProfile(screen);
				canvas.Area = Rect{Vector2::Zero, Vector2{logical.Width, logical.Height}};
				clip = canvas.Area;
				if (!ApplyCollectorScale(
						store.Get<Layer>(collector), true, screen, canvas.Area, clip, transform
					))
					return false;
			} else {
				const bool spatial =
					store.IsA(collector, ids.SurfaceGui) || store.IsA(collector, ids.BillboardGui);
				if (!Contained(store, collector, spatial) ||
					!CanvasFor(store, collector, screen, canvas, clip, transform))
					return false;
			}
			if (path.empty()) {
				reading.Answer.AbsolutePosition = canvas.Area.Min;
				reading.Answer.AbsoluteSize = canvas.Area.Size();
				return true;
			}

			const LocalizationCache *words = store.Resource<LocalizationCache>();
			const TextResolutionRequest text{
				words != nullptr ? words->Catalogue.get() : nullptr,
				memory.Locale,
				memory.StudioMissingLocalizationMarker,
				screen.TextScale,
				memory.Fonts.Faces().empty() ? nullptr : &memory.Fonts
			};
			reading.Path = path;
			PlaceCollector(store, collector, canvas, clip, transform, Pass{.Text = text, .Read = &reading});
			return reading.Found;
		}
	}

	Resolved ReadResolved(const Store &store, Entity instance, ScrollState *scroll) {
		const Resolved *row = store.Get<Resolved>(instance);
		const ScrollState *window = store.Get<ScrollState>(instance);
		const auto stored = [&] {
			if (scroll != nullptr) *scroll = window != nullptr ? *window : ScrollState{};
			return row != nullptr ? *row : Resolved{};
		};
		const LayoutMemory *memory = store.Resource<LayoutMemory>();
		if (memory == nullptr) return stored();
		const uint64_t versions = LayoutVersions(store);
		if (row != nullptr && row->Rendered && versions == memory->Versions) return stored();

		// Answers worked out since the last change, so a script that asks about
		// every element of a hidden panel, or a watcher that asks each tick, pays
		// for each one once.
		struct Remembered {
			const Store *World = nullptr;
			uint64_t Versions = 0;
			Screen Display;
			std::unordered_map<uint64_t, std::pair<Resolved, ScrollState>> Answers;
		};
		static thread_local Remembered known;
		const Vector2 size{memory->Display.Width, memory->Display.Height};
		if (known.World != &store || known.Versions != versions || known.Display.Width != size.X ||
			known.Display.Height != size.Y) {
			known = Remembered{&store, versions, memory->Display, {}};
		}
		auto found = known.Answers.find(instance.Id);
		if (found == known.Answers.end()) {
			Reading reading;
			if (!ResolveOne(store, *memory, instance, reading)) return stored();
			reading.Answer.Rendered = row != nullptr && row->Rendered;
			found = known.Answers.emplace(instance.Id, std::pair{reading.Answer, reading.Scroll}).first;
		}
		if (scroll != nullptr) *scroll = found->second.second;
		return found->second.first;
	}

	namespace detail {
		void ConfirmLayout(Store &store) {
			const LayoutMemory *memory = store.Resource<LayoutMemory>();
			if (memory == nullptr) return;
			const uint64_t versions = LayoutVersions(store);
			if (memory->Versions != versions) store.ResourceMutable<LayoutMemory>()->Versions = versions;
		}
	}

	bool IsPluginOverlay(const Store &store, Entity collector) {
		const LayoutIds &ids = LayoutClasses();
		if (!store.Alive(collector) || !store.IsA(collector, ids.ScreenGui)) return false;
		const LayoutContainers &roots = LayoutRoots();
		bool nested = false;
		for (Entity above = store.ParentOf(collector); above != ecs::NULL_ENTITY;
			 above = store.ParentOf(above)) {
			const core::Name name = store.InstanceNameOf(above);
			if (name == roots.StarterGui || name == roots.PlayerGui) return false;
			if (name == roots.PluginGuiService && store.ParentOf(above) == ecs::NULL_ENTITY) return !nested;
			nested = nested || store.IsA(above, ids.Collector);
		}
		return false;
	}

	Rect InsetArea(const Screen &screen, ScreenInsets insets) {
		if (!ValidDisplay(screen)) return {};
		const Screen logical = CollectorProfile(screen);
		if (insets == ScreenInsets::None) return Rect{Vector2::Zero, Vector2{logical.Width, logical.Height}};

		float left = logical.SafeArea.Left;
		float top = logical.SafeArea.Top;
		float right = logical.SafeArea.Right;
		float bottom = logical.SafeArea.Bottom;
		const float bar = logical.TopInset > 0.0f ? logical.TopInset : top + TOPBAR_HEIGHT;
		if (insets != ScreenInsets::DeviceSafeInsets) {
			left = std::max(left, logical.Occluded.Left);
			right = std::max(right, logical.Occluded.Right);
		}
		if (insets == ScreenInsets::CoreUISafeInsets) {
			// A cutout, a bar and a keyboard can reserve the same edge. They do not
			// stack: each describes the first usable pixel, so the largest wins.
			top = std::max({logical.TopInset, top, logical.Occluded.Top});
			bottom = std::max(bottom, logical.Occluded.Bottom);
		}

		Rect area{
			Vector2{std::clamp(left, 0.0f, logical.Width), std::clamp(top, 0.0f, logical.Height)},
			Vector2{
				std::clamp(logical.Width - right, 0.0f, logical.Width),
				insets == ScreenInsets::TopbarSafeInsets
					? std::clamp(bar, 0.0f, logical.Height)
					: std::clamp(logical.Height - bottom, 0.0f, logical.Height),
			},
		};
		area.Max.X = std::max(area.Min.X, area.Max.X);
		area.Max.Y = std::max(area.Min.Y, area.Max.Y);
		return area;
	}

	namespace {
		// Tells scripts what screen the interface is on, through the `GuiService`.
		void PublishScreen(Store &store, const Screen &screen) {
			const Entity service = GuiServiceOf(store);
			if (service == ecs::NULL_ENTITY) return;
			ScreenAreas areas;
			for (size_t index = 0; index < std::size(areas.Areas); index++)
				areas.Areas[index] = InsetArea(screen, static_cast<ScreenInsets>(index));
			const auto *told = store.Get<ScreenAreas>(service);
			if (told == nullptr || !std::equal(std::begin(areas.Areas), std::end(areas.Areas), told->Areas))
				store.Set(service, areas);
		}
	}

	namespace {
		// Every collector, or the ones in `changed` when it is given.
		size_t LayoutWorld(
			Store &store,
			const Screen &screen,
			double seconds,
			const TextResolutionRequest &text,
			bool pluginOverlays,
			const std::span<const Entity> *changed
		) {
			ENGINE_PROFILE_CAT("gui layout", engine::core::ProfileCategory::Interface);
			ENGINE_DELTA("gui.layout.place");

			// Forces the class table up before the first `IsA` below, which is
			// what makes a store that has never seen this module still lay out.
			LayoutClasses();
			PublishScreen(store, screen);
			// Node canvases place their `Rows` ports and widgets before anything
			// resolves. A compile has already done so; a host laying out alone has not.
			detail::ArrangeNodeCanvases(store);
			TextResolutionRequest scaledText = text;
			if (ValidDisplay(screen)) {
				scaledText.LayoutScale *= screen.TextScale;
			}

			// **The only two places in this module that read the clock, and both
			// are here rather than in the walk.** Each turns elapsed seconds into a
			// number - a page's `Alpha`, a canvas's spring - so everything below
			// places rectangles exactly as it did before any of this existed.
			ReconcileVirtualCollectionAnchors(store, ecs::NULL_ENTITY);
			AdvancePages(store, seconds);
			AdvanceScrolling(store, seconds);
			AdvancePresentationAnimations(store, seconds);

			// **Cleared first, then set by the walk.** Anything the walk does not
			// reach is an orphan - an element a script created and has not
			// parented, one under a `Part`, one beneath a disabled collector or an
			// invisible ancestor - and Roblox draws none of those.
			//
			// A sweep rather than a hook on every parenting path, which is
			// `scene::Visibility`'s argument in as many words: ancestry is not
			// local, and the path that gets missed is the one where an element
			// draws after being detached. One pass over a packed column, against a
			// recursion per hidden subtree.
			//
			// **Only the flag is cleared.** The rectangles stay, so an element
			// scrolled out of view is distinguishable from one never laid out -
			// `Resolved`'s own comment gives the reason.
			//
			// Plugin overlays left out of this pass keep their flags too: another
			// view of this world lays them out and draws them.
			std::vector<Entity> keptOverlays;
			if (!pluginOverlays) {
				store.Each<const Layer>([&](Entity entity, const Layer &) {
					if (IsPluginOverlay(store, entity)) keptOverlays.push_back(entity);
				});
			}
			const auto kept = [&](Entity entity) {
				return std::any_of(keptOverlays.begin(), keptOverlays.end(), [&](Entity overlay) {
					return entity == overlay || store.IsDescendantOf(entity, overlay);
				});
			};
			const auto hide = [&](Entity entity, Resolved &resolved) {
				if (!IsPlayerGuiSource(store, entity) && (keptOverlays.empty() || !kept(entity)))
					resolved.Rendered = false;
			};
			if (changed == nullptr) {
				store.Each<Resolved>(hide);
			} else {
				const auto hideRow = [&](Entity entity) {
					if (Resolved *resolved = store.GetMutable<Resolved>(entity)) hide(entity, *resolved);
				};
				for (const Entity collector : *changed) {
					hideRow(collector);
					store.EachDescendant(collector, hideRow);
				}
			}

			// **Collected before anything is written.** `Place` writes `Resolved`,
			// which can move a row between archetypes the first time a node gets
			// one - and moving a row out from under the query walking it is exactly
			// what `Store::Each`'s deferral exists to prevent. A vector of handles
			// costs one allocation per frame against a class of bug that only
			// appears once a UI is big enough to span two archetypes.
			std::vector<Entity> collectors;
			{
				ENGINE_HEAP_SCOPE("gui collector handle snapshot");
				store.Each<const Layer>([&](Entity entity, const Layer &) {
					if (changed != nullptr && std::ranges::find(*changed, entity) == changed->end()) return;
					if (!IsPlayerGuiSource(store, entity)) collectors.push_back(entity);
				});
				// Draw order, and stable so two collectors sharing a `DisplayOrder`
				// keep the order the store held them in rather than swapping between
				// frames as archetypes reshuffle.
				std::stable_sort(collectors.begin(), collectors.end(), [&](Entity left, Entity right) {
					const Layer *a = store.Get<Layer>(left);
					const Layer *b = store.Get<Layer>(right);
					return (a != nullptr ? a->DisplayOrder : 0) < (b != nullptr ? b->DisplayOrder : 0);
				});
			}

			size_t placed = 0;

			const LayoutIds &ids = LayoutClasses();
			const Pass walk{.Text = scaledText, .Output = &store};

			for (const Entity collector : collectors) {
				const Layer *layer = store.Get<Layer>(collector);
				Canvas canvas;
				Rect clip;
				CanvasTransform transform;

				// **Where it sits decides whether it draws at all**, before
				// anything asks how big it is. A `SurfaceGui` or a `BillboardGui`
				// hangs off something in the world, so `Workspace` is a legal home
				// for it; a `ScreenGui` is the viewer's own overlay and is not in
				// the world at all, so it is not.
				const bool spatial =
					store.IsA(collector, ids.SurfaceGui) || store.IsA(collector, ids.BillboardGui);

				const bool drawn = layer != nullptr && layer->Enabled &&
								   Contained(store, collector, spatial) &&
								   (pluginOverlays || !IsPluginOverlay(store, collector)) &&
								   CanvasFor(store, collector, screen, canvas, clip, transform);

				if (!drawn) {
					continue;
				}

				placed += PlaceCollector(store, collector, canvas, clip, transform, walk);
			}

			// Per layout pass rather than per frame: `Compiled::Rebuild` only calls
			// this when the signature moved, so the rate reads as work done rather
			// than as a number multiplied by the frame rate.
			//
			// **Nothing at all when nothing was placed**, because a client with no
			// interface lays out zero elements on every frame and neither the
			// counter's lock nor the line is worth paying for that.
			RefreshVirtualCollectionAnchors(store, ecs::NULL_ENTITY);
			Remember(store, ecs::NULL_ENTITY, screen, text);
			ReportPlaced(placed);
			return placed;
		}
	}

	size_t Layout(
		Store &store,
		const Screen &screen,
		double seconds,
		const TextResolutionRequest &text,
		bool pluginOverlays
	) {
		return LayoutWorld(store, screen, seconds, text, pluginOverlays, nullptr);
	}

	namespace detail {
		size_t LayoutChanged(
			Store &store,
			const Screen &screen,
			double seconds,
			const TextResolutionRequest &text,
			bool pluginOverlays,
			std::span<const Entity> changed
		) {
			return LayoutWorld(store, screen, seconds, text, pluginOverlays, &changed);
		}
	}

	size_t LayoutCollector(
		Store &store,
		Entity collector,
		const Screen &screen,
		double seconds,
		const TextResolutionRequest &text
	) {
		ENGINE_PROFILE_CAT("gui collector layout", engine::core::ProfileCategory::Interface);

		const LayoutIds &ids = LayoutClasses();
		if (!store.Alive(collector) || IsPlayerGuiSource(store, collector) ||
			!store.IsA(collector, ids.Collector)) {
			return 0;
		}

		ENGINE_DELTA("gui.collectors.place");
		detail::ArrangeNodeCanvases(store);
		ReconcileVirtualCollectionAnchors(store, collector);
		AdvancePages(store, seconds, collector);
		AdvanceScrolling(store, seconds, collector);
		AdvancePresentationAnimations(store, seconds, collector);

		if (Resolved *resolved = store.GetMutable<Resolved>(collector); resolved != nullptr) {
			resolved->Rendered = false;
		}
		store.EachDescendant(collector, [&](Entity descendant) {
			if (Resolved *resolved = store.GetMutable<Resolved>(descendant); resolved != nullptr) {
				resolved->Rendered = false;
			}
		});

		const Layer *layer = store.Get<Layer>(collector);
		if (layer == nullptr || !layer->Enabled || !ValidDisplay(screen) || screen.Width <= 0.0f ||
			screen.Height <= 0.0f) {
			return 0;
		}

		const Screen logical = CollectorProfile(screen);
		TextResolutionRequest scaledText = text;
		scaledText.LayoutScale *= screen.TextScale;
		Canvas canvas;
		canvas.Area = Rect{Vector2::Zero, Vector2{logical.Width, logical.Height}};
		Rect clip = canvas.Area;
		CanvasTransform transform;
		if (!ApplyCollectorScale(layer, true, screen, canvas.Area, clip, transform)) return 0;
		const Pass walk{.Text = scaledText, .Output = &store};
		const size_t placed = PlaceCollector(store, collector, canvas, clip, transform, walk);
		RefreshVirtualCollectionAnchors(store, collector);
		Remember(store, collector, screen, text);
		ReportPlaced(placed);
		return placed;
	}

	Vector2 ScreenPresentationSize(const Screen &screen) {
		if (!ValidDisplay(screen)) return Vector2::Zero;
		return Vector2{screen.Width, screen.Height};
	}
}
