#include "ElementModifiers.hpp"
#include "LabelShaping.hpp"
#include "NodeCanvasChrome.hpp"
#include "NodeCanvasPaint.hpp"
#include "TextShapeCache.hpp"
#include "Utf8.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Binding.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Localization.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/RichText.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/TextResolution.hpp>
#include <engine/gui/Video.hpp>
#include <engine/gui/VirtualCollection.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <numbers>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::gui {

	namespace {
		using core::Color3;
		using core::Rect;
		using core::UDim;
		using core::UDim2;
		using core::Vector2;
		using core::Vector3;
		using ecs::ClassId;
		using ecs::Entity;
		using ecs::Hierarchy;
		using ecs::InstanceName;
		using ecs::Store;

		// Entities at or below an active PlayerGuiSource, gathered once per
		// compile. Every row filter in the scan and flatten asks this, so the
		// answer is a search instead of an ancestor walk per row per type.
		class SourceRows {
		  public:
			explicit SourceRows(Store &store) {
				store.Each<const PlayerGuiSource>([&](Entity entity, const PlayerGuiSource &source) {
					if (!source.Active) return;
					Hidden.push_back(entity.Id);
					store.EachDescendant(entity, [&](Entity below) { Hidden.push_back(below.Id); });
				});
				std::sort(Hidden.begin(), Hidden.end());
				Hidden.erase(std::unique(Hidden.begin(), Hidden.end()), Hidden.end());
			}

			bool Contains(Entity entity) const {
				return !Hidden.empty() && std::binary_search(Hidden.begin(), Hidden.end(), entity.Id);
			}

		  private:
			std::vector<uint64_t> Hidden;
		};

		// The set installed for the compile running on this thread, if any.
		thread_local const SourceRows *CompileSourceRows = nullptr;

		// Installs a set for one compile; an outer installation stays in force.
		class SourceRowsScope {
		  public:
			explicit SourceRowsScope(Store &store) {
				if (CompileSourceRows != nullptr) return;
				Owned.emplace(store);
				CompileSourceRows = &*Owned;
			}
			~SourceRowsScope() {
				if (Owned) CompileSourceRows = nullptr;
			}
			SourceRowsScope(const SourceRowsScope &) = delete;
			SourceRowsScope &operator=(const SourceRowsScope &) = delete;

		  private:
			std::optional<SourceRows> Owned;
		};

		// `IsPlayerGuiSource`, answered from the installed set when there is one.
		bool SourceRow(const Store &store, Entity entity) {
			return CompileSourceRows != nullptr ? CompileSourceRows->Contains(entity)
												: IsPlayerGuiSource(store, entity);
		}

		// --- the fold --------------------------------------------------------
		//
		// `studio/Hierarchy.cpp`'s, kept identical on purpose: the same
		// constants, the same finaliser, the same order dependence. Two
		// signatures in one repository that mix differently are two things a
		// reviewer has to hold separately, and neither is more correct.

		constexpr uint64_t GOLDEN = 0x9E3779B97F4A7C15ull;

		// splitmix64's finaliser: the cheapest mix that avalanches every input
		// bit across all sixty-four output ones.
		//
		// **Not `std::hash`.** The standard says nothing about what it
		// produces, so two builds of this program may disagree. Nothing here
		// crosses a process - the comparison is this frame against the last -
		// but a hash whose value is a property of the compiler is one nobody
		// can write a test for, and the test is what keeps the field list
		// honest.
		constexpr uint64_t Scramble(uint64_t value) {
			value ^= value >> 30;
			value *= 0xBF58476D1CE4E5B9ull;
			value ^= value >> 27;
			value *= 0x94D049BB133111EBull;
			value ^= value >> 31;
			return value;
		}

		// A fill whose side rounds up to one pixel is drawn one pixel wide, as on
		// Roblox: a hairline under a `UIScale` below one would otherwise fall
		// between pixel centres and vanish.
		core::Rect AtLeastAPixel(core::Rect bounds, bool turned) {
			const auto widen = [turned](float &low, float &high) {
				const float side = high - low;
				if (side < 0.5f || side >= 1.0f) return;
				const float middle = (low + high) * 0.5f;
				low = turned ? middle - 0.5f : std::floor(middle);
				high = low + 1.0f;
			};
			widen(bounds.Min.X, bounds.Max.X);
			widen(bounds.Min.Y, bounds.Max.Y);
			return bounds;
		}

		// Folds one term in, order included.
		//
		// **Order-dependent deliberately**, since one row's fields trade places
		// with each other all the time. Whole rows are put together by `RowTerm`,
		// which has no order.
		constexpr uint64_t Fold(uint64_t running, uint64_t term) {
			return (running ^ Scramble(term)) * GOLDEN;
		}

		// What one finished row adds to a stamp of many.
		//
		// **A sum, so the order rows stand in is nobody's change.** A row moves
		// within its table whenever any component joins or leaves it, and a camera
		// flying past name tags had every one of them signed as new. The row's own
		// fold holds its entity and every field, and it is scrambled whole before it
		// is added, so two sums meet by chance as rarely as two folds do.
		constexpr uint64_t RowTerm(uint64_t row) {
			return Scramble(row ^ GOLDEN);
		}

		// **Floats fold by their bits, not by their value.** `std::bit_cast`
		// rather than a cast to an integer, which would round - so a position
		// moving by half a pixel would hash the same and the panel would keep
		// the old rectangle. It also means `-0.0` and `0.0` fold differently
		// and cost one rebuild, which is the safe direction.
		uint64_t Fold(uint64_t running, float value) {
			return Fold(running, static_cast<uint64_t>(std::bit_cast<uint32_t>(value)));
		}

		uint64_t Fold(uint64_t running, double value) {
			return Fold(running, std::bit_cast<uint64_t>(value));
		}

		uint64_t Fold(uint64_t running, bool value) {
			// **1 and 2, not 1 and 0.** A zero term folds to a value that
			// depends only on the running total, so a `false` next to a
			// missing field would be indistinguishable - and the whole job here
			// is telling those apart.
			return Fold(running, static_cast<uint64_t>(value ? 1 : 2));
		}

		uint64_t Fold(uint64_t running, int32_t value) {
			return Fold(running, static_cast<uint64_t>(static_cast<uint32_t>(value)));
		}

		uint64_t Fold(uint64_t running, const core::Name &value) {
			// The interned id, not the text. Two different strings never share
			// an id within a process, and the comparison never leaves one.
			return Fold(running, static_cast<uint64_t>(value.Id()));
		}

		// **Every byte, because an owned string has no id to stand in for it.**
		// That is the cost of `Label::Text` no longer interning, and it is the
		// right one to pay here: this hash is what stops the list being rebuilt,
		// and a label whose text changed by one character has to be seen to have
		// changed. Folding the length alone would keep a stale rectangle on
		// screen for a score that went from 19 to 91.
		//
		// The length is folded first so that "ab" and "a" + "b" in adjacent
		// fields cannot collide.
		uint64_t Fold(uint64_t running, const std::string &value) {
			running = Fold(running, static_cast<uint64_t>(value.size()));
			for (const char letter : value) {
				running = Fold(running, static_cast<uint64_t>(static_cast<unsigned char>(letter)));
			}
			return running;
		}

		uint64_t Fold(uint64_t running, Entity value) {
			return Fold(running, static_cast<uint64_t>(value.Id));
		}

		uint64_t Fold(uint64_t running, const Vector2 &value) {
			return Fold(Fold(running, value.X), value.Y);
		}

		uint64_t Fold(uint64_t running, const Vector3 &value) {
			return Fold(Fold(Fold(running, value.X), value.Y), value.Z);
		}

		uint64_t Fold(uint64_t running, const Color3 &value) {
			return Fold(Fold(Fold(running, value.R), value.G), value.B);
		}

		uint64_t FoldStyleSet(uint64_t running, const StyleSet &set) {
			for (const StyleDeclaration &declaration : set.Declarations()) {
				running = Fold(running, declaration.Name);
				running = Fold(running, static_cast<uint64_t>(declaration.Value.Type));
				running = declaration.Value.Type == StyleValueType::Color
							  ? Fold(running, declaration.Value.Color)
							  : Fold(running, declaration.Value.Number);
			}
			return running;
		}

		uint64_t Fold(uint64_t running, const StyleClass &value) {
			for (const core::Name name : value.Names.Names()) {
				running = Fold(running, name);
			}
			return running;
		}

		uint64_t Fold(uint64_t running, const UIStyle &value) {
			running = Fold(running, value.Rule.Class);
			running = Fold(running, static_cast<uint64_t>(value.Rule.State));
			return FoldStyleSet(running, value.Rule.Declarations);
		}

		uint64_t Fold(uint64_t running, const ThemeBinding &value) {
			return Fold(running, value.Theme);
		}

		const StyleValue *
		StyleValueFor(const ResolvedStyle &style, std::string_view name, StyleValueType type);
		const ecs::AttributeValue *VirtualBindingValue(
			const Store &store,
			ecs::Entity instance,
			ecs::Entity collectionOn,
			std::string_view key,
			std::string_view target
		);

		uint64_t Fold(uint64_t running, const UDim &value) {
			return Fold(Fold(running, value.Scale), value.Offset);
		}

		uint64_t Fold(uint64_t running, const UDim2 &value) {
			return Fold(Fold(running, value.X), value.Y);
		}

		uint64_t Fold(uint64_t running, const Rect &value) {
			return Fold(Fold(running, value.Min), value.Max);
		}

		// Every enum in this module, by its stored ordinal.
		template <class E>
			requires std::is_enum_v<E>
		uint64_t Fold(uint64_t running, E value) {
			return Fold(running, static_cast<uint64_t>(static_cast<uint8_t>(value)));
		}

		// --- one fold per component ------------------------------------------
		//
		// **Every field of every one, in declaration order.** The table in
		// `Compile.hpp` states the rule and `gui/tests/Compile.cpp` enforces it
		// by writing every declared property and asserting the signature moved
		// - which is what makes this a check rather than a comment.
		//
		// `Resolved` is deliberately absent: it is what the compile *produces*,
		// so folding it in would make the signature depend on its own output.

		uint64_t Fold(uint64_t running, const Element &value) {
			running = Fold(running, value.Position);
			running = Fold(running, value.Size);
			running = Fold(running, value.AnchorPoint);
			running = Fold(running, value.Rotation);
			running = Fold(running, value.ZIndex);
			running = Fold(running, value.LayoutOrder);
			running = Fold(running, value.Visible);
			running = Fold(running, value.ClipsDescendants);
			running = Fold(running, value.Active);
			running = Fold(running, value.Selectable);
			running = Fold(running, value.Interactable);
			running = Fold(running, value.Constraint);
			return Fold(running, value.Automatic);
		}

		// **The service's row, because the selection decides what is drawn.**
		// A highlight that appeared only when something *else* changed would be
		// the stale-list failure `Compile.hpp`'s table exists to prevent, one
		// component further out than the usual case.
		uint64_t Fold(uint64_t running, const GuiServiceState &value) {
			running = Fold(running, value.SelectedObject);
			running = Fold(running, value.FocusedTextBox);
			running = Fold(running, value.MenuIsOpen);
			return Fold(running, value.AutoSelectGuiEnabled);
		}

		uint64_t Fold(uint64_t running, const TextCompositionState &value) {
			running = Fold(running, value.TextBox);
			running = Fold(running, value.Text);
			running = Fold(running, value.Start);
			running = Fold(running, value.Length);
			return Fold(running, value.Revision);
		}

		uint64_t Fold(uint64_t running, const Selection &value) {
			running = Fold(running, value.NextUp);
			running = Fold(running, value.NextDown);
			running = Fold(running, value.NextLeft);
			running = Fold(running, value.NextRight);
			running = Fold(running, value.ImageObject);
			return Fold(running, value.Order);
		}

		uint64_t Fold(uint64_t running, const Background &value) {
			running = Fold(running, value.Color);
			running = Fold(running, value.Transparency);
			running = Fold(running, value.BorderColor);
			running = Fold(running, value.BorderSizePixel);
			return Fold(running, value.Border);
		}

		uint64_t Fold(uint64_t running, const Label &value) {
			running = Fold(running, value.Text);
			running = Fold(running, value.Color);
			running = Fold(running, value.Transparency);
			running = Fold(running, value.Size);
			running = Fold(running, value.Font);
			running = Fold(running, value.XAlignment);
			running = Fold(running, value.YAlignment);
			running = Fold(running, value.Wrapped);
			running = Fold(running, value.Scaled);
			running = Fold(running, value.Truncate);
			running = Fold(running, value.StrokeColor);
			running = Fold(running, value.StrokeTransparency);
			running = Fold(running, value.LineHeight);
			running = Fold(running, value.MaxVisible);
			return Fold(running, value.Rich);
		}

		uint64_t Fold(uint64_t running, const LabelPresentation &value) {
			return Fold(running, value.LocalizationKey);
		}

		uint64_t Fold(uint64_t running, const LabelShaping &value) {
			return Fold(Fold(running, value.Direction), value.OpenTypeFeatures);
		}

		uint64_t Fold(uint64_t running, const LocalizationScope &value) {
			return Fold(Fold(running, value.RootLocalizationTable), value.AutoLocalize);
		}

		uint64_t Fold(uint64_t running, const LabelLocalizationArguments &value) {
			running = Fold(running, value.Count);
			const size_t count = std::min<size_t>(value.Count, value.Values.size());
			for (size_t index = 0; index < count; index++) {
				const LabelLocalizationArgument &argument = value.Values[index];
				running = Fold(running, argument.Name);
				running = Fold(running, argument.Type);
				running = Fold(running, argument.String);
				running = Fold(running, argument.Number);
				running = Fold(running, static_cast<uint64_t>(argument.UnixSeconds));
			}
			return running;
		}

		uint64_t Fold(uint64_t running, const BindingOutput &value) {
			return Fold(Fold(running, value.Value), value.Valid);
		}

		uint64_t Fold(uint64_t running, const VirtualCollection &value) {
			// The source page is variable-width authored data. Its canonical wire
			// representation is the one stable complete view, so fold those bytes
			// instead of maintaining a second partial field list here.
			core::ByteWriter bytes;
			if (!WriteVirtualCollection(bytes, value)) {
				return Fold(running, static_cast<uint64_t>(0));
			}
			for (const std::byte byte : bytes.Bytes()) {
				running = Fold(running, static_cast<uint8_t>(byte));
			}
			return running;
		}

		bool ValidCompileRequest(const CompileRequest &request) {
			return request.Locale.size() <= LocalizationCatalogue::MAXIMUM_LOCALE_BYTES;
		}

		void BuildCollectorRanges(DrawList &list) {
			list.CollectorRanges.clear();
			for (size_t first = 0; first < list.Commands.size();) {
				const DrawCommand &command = list.Commands[first];
				size_t end = first + 1;
				while (end < list.Commands.size() && list.Commands[end].Collector == command.Collector &&
					   list.Commands[end].Spatial == command.Spatial) {
					end++;
				}
				list.CollectorRanges.push_back({command.Collector, first, end - first, command.Spatial});
				first = end;
			}
		}

		bool Finite(const Rect &rect) {
			return std::isfinite(rect.Min.X) && std::isfinite(rect.Min.Y) && std::isfinite(rect.Max.X) &&
				   std::isfinite(rect.Max.Y);
		}

		// A draw command's clipping is an axis-aligned scissor applied after its
		// geometry turns. Damage therefore turns the command's conservative AABB
		// first, then intersects the same scissor. Reversing that order drops the
		// corner pixels of a rotated command.
		bool VisualBounds(const DrawCommand &command, Rect &out) {
			if (!Finite(command.Bounds) || !Finite(command.Clip) || !std::isfinite(command.Rotation) ||
				!std::isfinite(command.Thickness)) {
				return false;
			}

			Rect painted = command.Bounds;
			// Text strokes are emitted one pixel in each direction by both current
			// painters. A softened edge reaches into the pixel past its bounds, and
			// a fill under an outline runs on by its underlap.
			float outset = 0.0f;
			if (command.Kind == DrawKind::Text && command.StrokeTransparency < 1.0f) {
				outset = 1.0f;
			} else if (command.Kind == DrawKind::Outline) {
				outset = 1.0f;
			} else if (command.CornerRadius > 0.0f || command.Underlap > 0.0f) {
				outset = 1.0f + command.Underlap;
			}
			painted.Min.X -= outset;
			painted.Min.Y -= outset;
			painted.Max.X += outset;
			painted.Max.Y += outset;

			const float radians = command.Rotation * 3.14159265f / 180.0f;
			const float cosine = std::abs(std::cos(radians));
			const float sine = std::abs(std::sin(radians));
			const Vector2 centre = painted.Center();
			const float halfWidth = painted.Width() * 0.5f;
			const float halfHeight = painted.Height() * 0.5f;
			const float extentX = cosine * halfWidth + sine * halfHeight;
			const float extentY = sine * halfWidth + cosine * halfHeight;
			out = Rect{
				Vector2{centre.X - extentX, centre.Y - extentY},
				Vector2{centre.X + extentX, centre.Y + extentY}
			}.Intersection(command.Clip);
			return true;
		}

		// The element `same` accepts, trying the one at `guess` before the rest. Collectors
		// keep their order from one compile to the next, so a list that is matched against
		// another by position is walked once instead of once for every element.
		template <class List, class Same> auto FindNear(List &list, size_t guess, Same same) {
			if (guess < list.size() && same(list[guess])) {
				return list.begin() + static_cast<std::ptrdiff_t>(guess);
			}
			return std::find_if(list.begin(), list.end(), same);
		}

		template <typename Baseline, typename SignaturesFor>
		bool BuildDamage(
			const DrawList &list,
			const std::vector<Baseline> &previous,
			std::vector<Baseline> &next,
			std::vector<Compiled::DamageRegion> &damage,
			SignaturesFor signaturesFor
		) {
			next.clear();
			damage.clear();
			const auto append = [](auto &regions, Entity collector, bool spatial, const Rect &bounds) {
				if (bounds.Empty()) {
					return;
				}
				// From the back, because a collector's commands stand together.
				for (auto &region : regions | std::views::reverse) {
					if (region.Collector == collector && region.Spatial == spatial) {
						region.Bounds.Min.X = std::min(region.Bounds.Min.X, bounds.Min.X);
						region.Bounds.Min.Y = std::min(region.Bounds.Min.Y, bounds.Min.Y);
						region.Bounds.Max.X = std::max(region.Bounds.Max.X, bounds.Max.X);
						region.Bounds.Max.Y = std::max(region.Bounds.Max.Y, bounds.Max.Y);
						return;
					}
				}
				regions.push_back({collector, bounds, spatial});
			};

			for (const DrawCommand &command : list.Commands) {
				Rect visual;
				if (!VisualBounds(command, visual)) {
					next.clear();
					damage.clear();
					return false;
				}
				append(next, command.Collector, command.Spatial, visual);
			}
			// A global compile stamp can change for one collector. Check each
			// painted collector only on a compile miss so retained targets for
			// unchanged siblings keep their pixels.
			signaturesFor(next);
			const auto matching =
				[](const std::vector<Baseline> &regions, size_t guess, const Baseline &region) {
					return FindNear(regions, guess, [&](const Baseline &candidate) {
						return candidate.Collector == region.Collector && candidate.Spatial == region.Spatial;
					});
				};
			for (size_t index = 0; index < previous.size(); index++) {
				const Baseline &region = previous[index];
				const auto match = matching(next, index, region);
				if (match == next.end() || match->Signature != region.Signature)
					append(damage, region.Collector, region.Spatial, region.Bounds);
			}
			for (size_t index = 0; index < next.size(); index++) {
				const Baseline &region = next[index];
				const auto match = matching(previous, index, region);
				if (match == previous.end() || match->Signature != region.Signature)
					append(damage, region.Collector, region.Spatial, region.Bounds);
			}
			return true;
		}

		uint64_t Fold(uint64_t running, const Picture &value) {
			running = Fold(running, value.Image);
			running = Fold(running, value.Color);
			running = Fold(running, value.Transparency);
			running = Fold(running, value.Scale);
			running = Fold(running, value.SliceCenter);
			running = Fold(running, value.SliceScale);
			running = Fold(running, value.TileSize);
			running = Fold(running, value.RectOffset);
			running = Fold(running, value.RectSize);
			running = Fold(running, value.Shader);
			running = Fold(running, value.HoverImage);
			running = Fold(running, value.PressedImage);
			return Fold(running, value.Resample);
		}

		// Which video and nothing about playing it: the picture arrives as a
		// texture update under a name that does not change.
		uint64_t Fold(uint64_t running, const VideoSource &value) {
			return Fold(running, value.Video);
		}

		uint64_t Fold(uint64_t running, const Button &value) {
			running = Fold(running, value.AutoButtonColor);
			running = Fold(running, value.Modal);
			return Fold(running, value.Selected);
		}

		uint64_t Fold(uint64_t running, const Scrolling &value) {
			running = Fold(running, value.CanvasSize);
			running = Fold(running, value.CanvasPosition);
			running = Fold(running, value.BarColor);
			running = Fold(running, value.TopImage);
			running = Fold(running, value.MidImage);
			running = Fold(running, value.BottomImage);
			running = Fold(running, value.BarThickness);
			running = Fold(running, value.BarTransparency);
			running = Fold(running, value.Enabled);
			running = Fold(running, value.Direction);
			running = Fold(running, value.AutomaticCanvas);
			running = Fold(running, value.Elastic);
			running = Fold(running, value.HorizontalInset);
			running = Fold(running, value.VerticalInset);
			return Fold(running, value.VerticalBar);
		}

		uint64_t Fold(uint64_t running, const NodeCanvas &value) {
			running = Fold(running, value.Pan);
			running = Fold(running, value.Zoom);
			running = Fold(running, value.MinimumZoom);
			running = Fold(running, value.MaximumZoom);
			running = Fold(running, value.GridSize);
			running = Fold(running, value.SnapToGrid);
			return Fold(running, value.GridVisible);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasNodeStatus &value) {
			running = Fold(running, value.State);
			running = Fold(running, value.Progress);
			return Fold(running, value.Text);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasNode &value) {
			running = Fold(running, value.Id);
			running = Fold(running, value.Type);
			running = Fold(running, value.Title);
			running = Fold(running, value.Enabled);
			running = Fold(running, value.BypassMode);
			running = Fold(running, value.BypassInput);
			running = Fold(running, value.BypassOutput);
			running = Fold(running, value.MinimumSize);
			running = Fold(running, value.Resizable);
			return Fold(running, value.InputLayout);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasGroup &value) {
			running = Fold(running, value.Id);
			running = Fold(running, value.Title);
			running = Fold(running, value.Padding);
			return Fold(running, value.Layout);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasPort &value) {
			running = Fold(running, value.Id);
			running = Fold(running, value.ValueType);
			running = Fold(running, value.Direction);
			return Fold(running, value.Edge);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasLink &value) {
			running = Fold(running, value.FromNode);
			running = Fold(running, value.FromPort);
			running = Fold(running, value.FromDirection);
			running = Fold(running, value.ToNode);
			running = Fold(running, value.ToPort);
			running = Fold(running, value.ToDirection);
			running = Fold(running, value.LineColor);
			running = Fold(running, value.LineTransparency);
			return Fold(running, value.LineThickness);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasStyle &value) {
			running = Fold(running, value.GridStyle);
			running = Fold(running, value.GridColor);
			running = Fold(running, value.GridTransparency);
			return Fold(running, value.SelectionColor);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasNodeStyle &value) {
			running = Fold(running, value.Accent);
			running = Fold(running, value.TitleColor);
			running = Fold(running, value.Icon);
			running = Fold(running, value.Subtitle);
			running = Fold(running, value.Footer);
			running = Fold(running, value.Badge);
			running = Fold(running, value.CornerRadius);
			running = Fold(running, value.ShowHeader);
			return Fold(running, value.Collapsed);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasPortStyle &value) {
			running = Fold(running, value.Label);
			running = Fold(running, value.Shape);
			return Fold(running, value.ShowLabel);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasLinkStyle &value) {
			running = Fold(running, value.Route);
			running = Fold(running, value.Dashed);
			running = Fold(running, value.ShowInsertButton);
			running = Fold(running, value.BlendPortColors);
			running = Fold(running, value.ValueText);
			return Fold(running, value.ShowValue);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasWaypoint &value) {
			running = Fold(running, value.Position);
			return Fold(running, value.ShowValue);
		}

		uint64_t Fold(uint64_t running, const NodeCanvasWidget &value) {
			running = Fold(running, value.Kind);
			running = Fold(running, value.Checked);
			running = Fold(running, value.Editing);
			running = Fold(running, value.Precision);
			running = Fold(running, value.Key);
			running = Fold(running, value.Caption);
			running = Fold(running, value.Value);
			running = Fold(running, value.Minimum);
			running = Fold(running, value.Maximum);
			running = Fold(running, value.Step);
			running = Fold(running, value.Text);
			running = Fold(running, value.Color);
			return Fold(running, value.Options);
		}

		uint64_t Fold(uint64_t running, const Entry &value) {
			running = Fold(running, value.PlaceholderText);
			running = Fold(running, value.PlaceholderColor);
			running = Fold(running, value.ClearTextOnFocus);
			running = Fold(running, value.MultiLine);
			running = Fold(running, value.TextEditable);
			running = Fold(running, value.Password);
			running = Fold(running, value.CursorPosition);
			return Fold(running, value.SelectionStart);
		}

		uint64_t Fold(uint64_t running, const Layer &value) {
			running = Fold(running, value.Enabled);
			running = Fold(running, value.DisplayOrder);
			running = Fold(running, value.ReferenceResolution);
			running = Fold(running, value.Behavior);
			running = Fold(running, value.ResetOnSpawn);
			running = Fold(running, static_cast<int>(value.SafeInsets));
			running = Fold(running, value.ClipToDeviceSafeArea);
			running = Fold(running, static_cast<int>(value.Compatibility));
			return Fold(running, value.ScaleMode);
		}

		uint64_t Fold(uint64_t running, const Surface &value) {
			running = Fold(running, value.Adornee);
			running = Fold(running, value.On);
			running = Fold(running, value.Sizing);
			running = Fold(running, value.PixelsPerStud);
			running = Fold(running, value.CanvasSize);
			running = Fold(running, value.AlwaysOnTop);
			running = Fold(running, value.LightInfluence);
			running = Fold(running, value.Brightness);
			running = Fold(running, value.ZOffset);
			running = Fold(running, value.MaxDistance);
			running = Fold(running, value.ClipsDescendants);
			running = Fold(running, value.ToolPunchThroughDistance);
			return Fold(running, value.Active);
		}

		uint64_t Fold(uint64_t running, const Billboard &value) {
			running = Fold(running, value.Adornee);
			running = Fold(running, value.PlayerToHideFrom);
			running = Fold(running, value.Size);
			running = Fold(running, value.StudsOffset);
			running = Fold(running, value.StudsOffsetWorldSpace);
			running = Fold(running, value.ExtentsOffset);
			running = Fold(running, value.ExtentsOffsetWorldSpace);
			running = Fold(running, value.SizeOffset);
			running = Fold(running, value.AlwaysOnTop);
			running = Fold(running, value.LightInfluence);
			running = Fold(running, value.Brightness);
			running = Fold(running, value.MaxDistance);
			running = Fold(running, value.DistanceStep);
			running = Fold(running, value.ClipsDescendants);
			return Fold(running, value.Active);
		}

		uint64_t Fold(uint64_t running, const Group &value) {
			running = Fold(running, value.Color);
			return Fold(running, value.Transparency);
		}

		uint64_t Fold(uint64_t running, const Mask &value) {
			running = Fold(running, value.Radius);
			return Fold(running, value.Enabled);
		}

		uint64_t Fold(uint64_t running, const Viewport &value) {
			running = Fold(running, value.CurrentCamera);
			running = Fold(running, value.Ambient);
			running = Fold(running, value.LightColor);
			running = Fold(running, value.LightDirection);
			running = Fold(running, value.Color);
			running = Fold(running, value.Transparency);
			running = Fold(running, value.ResolutionScale);
			running = Fold(running, value.UpdateMode);
			running = Fold(running, static_cast<uint64_t>(value.UpdateEveryFrames));
			return Fold(running, static_cast<uint64_t>(value.InvalidationRevision));
		}

		uint64_t Fold(uint64_t running, const Padding &value) {
			running = Fold(running, value.Top);
			running = Fold(running, value.Bottom);
			running = Fold(running, value.Left);
			return Fold(running, value.Right);
		}

		uint64_t Fold(uint64_t running, const ListLayout &value) {
			running = Fold(running, value.Direction);
			running = Fold(running, value.Padding);
			running = Fold(running, value.Horizontal);
			running = Fold(running, value.Vertical);
			running = Fold(running, value.Order);
			running = Fold(running, value.HorizontalFlex);
			running = Fold(running, value.VerticalFlex);
			running = Fold(running, value.ItemLine);
			return Fold(running, value.Wraps);
		}

		uint64_t Fold(uint64_t running, const GridLayout &value) {
			running = Fold(running, value.CellSize);
			running = Fold(running, value.CellPadding);
			running = Fold(running, value.Direction);
			running = Fold(running, value.MaxCells);
			running = Fold(running, value.Corner);
			running = Fold(running, value.Horizontal);
			running = Fold(running, value.Vertical);
			return Fold(running, value.Order);
		}

		uint64_t Fold(uint64_t running, const DragDetector &value) {
			running = Fold(running, value.BoundingUI);
			running = Fold(running, value.Axis);
			running = Fold(running, value.MinTranslation);
			running = Fold(running, value.MaxTranslation);
			running = Fold(running, value.Style);
			running = Fold(running, value.Response);
			return Fold(running, value.Enabled);
		}

		uint64_t Fold(uint64_t running, const TableLayout &value) {
			running = Fold(running, value.Padding);
			running = Fold(running, value.Direction);
			running = Fold(running, value.Horizontal);
			running = Fold(running, value.Vertical);
			running = Fold(running, value.Order);
			running = Fold(running, value.FillEmptySpaceColumns);
			return Fold(running, value.FillEmptySpaceRows);
		}

		uint64_t Fold(uint64_t running, const PageLayout &value) {
			running = Fold(running, value.CurrentPage);
			running = Fold(running, value.Padding);
			running = Fold(running, value.Direction);
			running = Fold(running, value.Order);
			running = Fold(running, value.Circular);
			running = Fold(running, value.Animated);
			running = Fold(running, value.TweenTime);
			running = Fold(running, value.Easing);
			return Fold(running, value.EasingWay);
		}

		// **The two motion rows are folded, and that is what makes an animation
		// draw at all.** The signature decides whether a frame recompiles; a
		// carousel that slid without moving the hash would draw its first frame
		// and then sit there until something else in the tree changed.
		//
		// Folding the *resolved* number rather than the clock is what keeps a
		// still interface still: `Alpha` and `Overshoot` stop changing the
		// moment a slide lands or a spring settles, so a rebuild-per-frame
		// lasts exactly as long as the motion does. Folding
		// `CompileRequest::Seconds` instead would rebuild every frame forever.
		uint64_t Fold(uint64_t running, const PageMotion &value) {
			running = Fold(running, value.From);
			running = Fold(running, value.To);
			return Fold(running, value.Alpha);
		}

		uint64_t Fold(uint64_t running, const ScrollMotion &value) {
			return Fold(running, value.Overshoot);
		}

		uint64_t Fold(uint64_t running, const AspectRatio &value) {
			running = Fold(running, value.Ratio);
			running = Fold(running, value.Type);
			return Fold(running, value.Dominant);
		}

		uint64_t Fold(uint64_t running, const SizeLimits &value) {
			running = Fold(running, value.Min);
			return Fold(running, value.Max);
		}

		uint64_t Fold(uint64_t running, const TextSizeLimits &value) {
			running = Fold(running, value.Min);
			return Fold(running, value.Max);
		}

		uint64_t Fold(uint64_t running, const Corner &value) {
			return Fold(running, value.Radius);
		}

		uint64_t Fold(uint64_t running, const Stroke &value) {
			running = Fold(running, value.Color);
			running = Fold(running, value.Thickness);
			running = Fold(running, value.Transparency);
			running = Fold(running, value.Enabled);
			running = Fold(running, value.Apply);
			running = Fold(running, value.Join);
			running = Fold(running, value.Sizing);
			return Fold(running, value.ZIndex);
		}

		uint64_t Fold(uint64_t running, const ParticleLayer &value) {
			return Fold(running, value.ZIndex);
		}

		uint64_t Fold(uint64_t running, const Scale &value) {
			return Fold(running, value.Factor);
		}

		uint64_t Fold(uint64_t running, const ElementModifiers &value) {
			running = Fold(running, value.Inset);
			running = Fold(running, value.List);
			running = Fold(running, value.Grid);
			running = Fold(running, value.Aspect);
			running = Fold(running, value.Size);
			running = Fold(running, value.Text);
			running = Fold(running, value.Round);
			running = Fold(running, value.Outline);
			running = Fold(running, value.Zoom);
			running = Fold(running, value.Padded);
			running = Fold(running, value.Arrange);
			running = Fold(running, value.Shape);
			running = Fold(running, value.Limits);
			running = Fold(running, value.Corners);
			return Fold(running, value.Outlined);
		}

		uint64_t Fold(uint64_t running, const PresentationValue &value) {
			running = Fold(running, value.Type);
			switch (value.Type) {
			case PresentationValueType::Color:
				return Fold(running, value.Color);
			case PresentationValueType::Number:
				return Fold(running, value.Number);
			case PresentationValueType::UDim2:
				return Fold(running, value.UDim2);
			}
			return running;
		}

		uint64_t Fold(uint64_t running, const AnimationPlayback &value) {
			running = Fold(running, value.StartedAt);
			running = Fold(running, value.Playing);
			running = Fold(running, value.Clip.Tween.Time);
			running = Fold(running, value.Clip.Tween.DelayTime);
			running = Fold(running, value.Clip.Tween.RepeatCount);
			running = Fold(running, value.Clip.Tween.Style);
			running = Fold(running, value.Clip.Tween.Direction);
			running = Fold(running, value.Clip.Tween.Reverses);
			for (const PresentationTrack &track : value.Clip.Tracks()) {
				running = Fold(running, track.Property);
				for (const PresentationKey &key : track.Keys()) {
					running = Fold(running, key.Time);
					running = Fold(running, key.Value);
				}
			}
			for (const AnimationMarker &marker : value.Clip.Markers()) {
				running = Fold(running, marker.Name);
				running = Fold(running, marker.Time);
			}
			return running;
		}

		uint64_t Fold(uint64_t running, const PresentationState &value) {
			running = Fold(running, value.Active);
			running = Fold(running, value.Moving);
			for (const PresentationOverride &override : value.Overrides.Values()) {
				running = Fold(running, override.Property);
				running = Fold(running, override.Value);
			}
			return running;
		}

		// **The whole sequence and not just its count.** A ramp edited keypoint
		// by keypoint is the ordinary way one is authored, and folding the count
		// alone would leave the panel showing the previous colours until
		// something unrelated moved. The unused tail is deliberately skipped:
		// `Count` says how many keypoints matter and two ramps that agree on
		// those are the same ramp however the array behind them was reached.
		uint64_t Fold(uint64_t running, const core::ColorSequence &value) {
			running = Fold(running, static_cast<uint64_t>(value.Count));
			for (uint32_t index = 0; index < value.Count; index++) {
				running = Fold(running, value.Keypoints[index].Time);
				running = Fold(running, value.Keypoints[index].Value);
			}
			return running;
		}

		uint64_t Fold(uint64_t running, const core::NumberSequence &value) {
			running = Fold(running, static_cast<uint64_t>(value.Count));
			for (uint32_t index = 0; index < value.Count; index++) {
				running = Fold(running, value.Keypoints[index].Time);
				running = Fold(running, value.Keypoints[index].Value);
				running = Fold(running, value.Keypoints[index].Envelope);
			}
			return running;
		}

		uint64_t Fold(uint64_t running, const Gradient &value) {
			running = Fold(running, value.Color);
			running = Fold(running, value.Transparency);
			running = Fold(running, value.Offset);
			running = Fold(running, value.Rotation);
			return Fold(running, value.Enabled);
		}

		uint64_t Fold(uint64_t running, const FlexItem &value) {
			running = Fold(running, value.GrowRatio);
			running = Fold(running, value.ShrinkRatio);
			running = Fold(running, value.Mode);
			return Fold(running, value.ItemLine);
		}

		// Layout measures text but never reads its paint colours, nor where in its
		// rectangle it stands. Keeping those fields out lets a text tint edit replace
		// commands without reshaping.
		uint64_t FoldLayout(uint64_t running, const Label &value) {
			running = Fold(running, value.Text);
			running = Fold(running, value.Size);
			running = Fold(running, value.Font);
			running = Fold(running, value.Wrapped);
			running = Fold(running, value.Scaled);
			running = Fold(running, value.Truncate);
			running = Fold(running, value.LineHeight);
			running = Fold(running, value.MaxVisible);
			return Fold(running, value.Rich);
		}

		// What stands in front, and what a pointer or a pad does with an element, place nothing.
		uint64_t FoldLayout(uint64_t running, const Element &value) {
			running = Fold(running, value.Position);
			running = Fold(running, value.Size);
			running = Fold(running, value.AnchorPoint);
			running = Fold(running, value.Rotation);
			running = Fold(running, value.LayoutOrder);
			running = Fold(running, value.Visible);
			running = Fold(running, value.ClipsDescendants);
			running = Fold(running, value.Constraint);
			return Fold(running, value.Automatic);
		}

		// The corners and the outline are drawn over a rectangle and move none.
		uint64_t FoldLayout(uint64_t running, const ElementModifiers &value) {
			running = Fold(running, value.Inset);
			running = Fold(running, value.List);
			running = Fold(running, value.Grid);
			running = Fold(running, value.Aspect);
			running = Fold(running, value.Size);
			running = Fold(running, value.Text);
			running = Fold(running, value.Zoom);
			running = Fold(running, value.Padded);
			running = Fold(running, value.Arrange);
			running = Fold(running, value.Shape);
			return Fold(running, value.Limits);
		}

		// A row's identity and its place in the tree.
		uint64_t FoldPlace(Entity entity, const Hierarchy &node) {
			uint64_t row = Fold(uint64_t{0}, entity);
			row = Fold(row, node.Parent);
			row = Fold(row, node.FirstChild);
			return Fold(row, node.NextSibling);
		}

		uint64_t FoldLayout(uint64_t running, const PresentationState &value) {
			running = Fold(running, value.Active);
			for (const PresentationOverride &override : value.Overrides.Values()) {
				if (!PresentationAffectsLayout(override.Property)) {
					continue;
				}
				running = Fold(running, override.Property);
				running = Fold(running, override.Value);
			}
			return running;
		}

		// The rows of a component that holds fields only paint reads.
		template <class T> uint64_t SumLayoutRows(Store &store) {
			uint64_t rows = 0;
			store.Each<const T, const Hierarchy>(
				[&](Entity entity, const T &component, const Hierarchy &node) {
					if (SourceRow(store, entity)) return;
					rows += RowTerm(FoldLayout(FoldPlace(entity, node), component));
				}
			);
			return rows;
		}

		bool LayoutMoving(Store &store) {
			bool moving = false;
			store.Each<const PageMotion>([&](Entity entity, const PageMotion &motion) {
				if (SourceRow(store, entity)) return;
				moving = moving || motion.From != motion.To;
			});
			store.Each<const ScrollMotion>([&](Entity entity, const ScrollMotion &motion) {
				if (SourceRow(store, entity)) return;
				moving = moving || motion.Held || motion.ReleasedAt >= 0.0;
			});
			store.Each<const PresentationState>([&](Entity entity, const PresentationState &state) {
				if (SourceRow(store, entity)) return;
				if (!state.Moving) {
					return;
				}
				for (const PresentationOverride &override : state.Overrides.Values()) {
					moving = moving || PresentationAffectsLayout(override.Property);
				}
			});
			return moving;
		}

		uint64_t SumLayoutAnchors(Store &store) {
			uint64_t rows = 0;
			store.Each<const VirtualAnchorState, const Hierarchy>(
				[&](Entity entity, const VirtualAnchorState &anchor, const Hierarchy &node) {
					if (SourceRow(store, entity)) return;
					uint64_t row = FoldPlace(entity, node);
					row = Fold(row, anchor.Revision);
					row = Fold(row, anchor.Key);
					rows += RowTerm(Fold(row, anchor.OffsetY));
				}
			);
			return rows;
		}

		// Whether `T` is a component collectors carry.
		//
		// What stands beside a collector is the world's: the next part of a model a
		// name tag hangs in, say. Nothing here reads it. A theme and a localization
		// scope can be on an element too, whose place its `Element` row folds.
		template <class T>
		constexpr bool ON_COLLECTORS =
			std::is_same_v<T, Layer> || std::is_same_v<T, Surface> || std::is_same_v<T, Billboard> ||
			std::is_same_v<T, ThemeBinding> || std::is_same_v<T, LocalizationScope>;

		// One pass over every row carrying `T`, folding the row's identity, its
		// place in the tree and the component itself.
		//
		// **The tree links come along with every component**, so a node with an
		// `Element` and a `Background` folds them twice. That is one extra
		// multiply per row against having to remember a separate hierarchy pass
		// restricted to exactly the right set of rows - and a pass that covered
		// *every* instance would rebuild the UI whenever a part moved.
		template <class T>
		uint64_t FoldRow(uint64_t running, Entity entity, const T &component, const Hierarchy &node) {
			running = Fold(running, entity);
			running = Fold(running, node.Parent);
			running = Fold(running, node.FirstChild);
			if constexpr (!ON_COLLECTORS<T>) running = Fold(running, node.NextSibling);
			return Fold(running, component);
		}

		template <class T> uint64_t SumRows(Store &store) {
			uint64_t rows = 0;
			store.Each<const T, const Hierarchy>(
				[&](Entity entity, const T &component, const Hierarchy &node) {
					if (SourceRow(store, entity)) return;
					rows += RowTerm(FoldRow(0, entity, component, node));
				}
			);
			return rows;
		}

		// Which collector each instance was found under. Open addressing in one
		// block: it is filled with every instance of the interface and dropped
		// again, and a node for each would cost more than the folding it is for.
		class CollectorIndex {
		  public:
			static constexpr int32_t UNKNOWN = -2;

			// What `Set` was told about `entity`, or `UNKNOWN`.
			int32_t Find(Entity entity) const {
				if (Slots.empty()) return UNKNOWN;
				const Slot &slot = Slots[At(entity)];
				return slot.Key == entity ? slot.Value : UNKNOWN;
			}

			// `entity` is not null and has not been set before.
			void Set(Entity entity, int32_t value) {
				if ((Count + 1) * 2 > Slots.size()) Grow();
				Slots[At(entity)] = {entity, value};
				Count++;
			}

		  private:
			struct Slot {
				Entity Key;
				int32_t Value = UNKNOWN;
			};

			// Where `entity` is, or the empty slot it would take.
			size_t At(Entity entity) const {
				const size_t mask = Slots.size() - 1;
				size_t at = static_cast<size_t>((entity.Id * 0x9E3779B97F4A7C15ull) >> 32) & mask;
				while (Slots[at].Key != ecs::NULL_ENTITY && Slots[at].Key != entity)
					at = (at + 1) & mask;
				return at;
			}

			void Grow() {
				std::vector<Slot> old(std::max<size_t>(Slots.size() * 2, 1024));
				old.swap(Slots);
				for (const Slot &slot : old) {
					if (slot.Key != ecs::NULL_ENTITY) Slots[At(slot.Key)] = slot;
				}
			}

			std::vector<Slot> Slots;
			size_t Count = 0;
		};

		// One running stamp per collector, filled by walking the rows once.
		//
		// A row belongs to every collector at or above it. The nearest one is
		// remembered per instance, so the climb up the tree happens once rather
		// than once for each component and each collector. A null collector
		// stands for the whole world and has to be the only one.
		//
		// With `shared`, rows under none of the collectors are folded into every
		// stamp: a theme, the focused element or a template may be read by any of
		// them.
		class CollectorStamps {
		  public:
			CollectorStamps(Store &store, std::span<const Entity> collectors, bool shared = false)
				: Source(store), Collectors(collectors), Values(collectors.size() + (shared ? 1 : 0)),
				  Moving(Values.size()), Outer(collectors.size(), NONE),
				  Whole(collectors.size() == 1 && collectors[0] == ecs::NULL_ENTITY), Shared(shared) {
				if (Whole) return;
				for (size_t index = 0; index < collectors.size(); index++) {
					Nearest.Set(collectors[index], static_cast<int32_t>(index));
				}
				for (size_t index = 0; index < collectors.size(); index++) {
					Outer[index] = NearestTo(store.ParentOf(collectors[index]));
				}
			}

			template <class Visit> void Owners(Entity entity, Visit visit) {
				if (Whole) {
					visit(size_t{0});
					return;
				}
				int32_t at = NearestTo(entity);
				if (at == NONE && Shared) visit(Collectors.size());
				for (; at != NONE; at = Outer[static_cast<size_t>(at)]) {
					visit(static_cast<size_t>(at));
				}
			}

			// Folds what every collector shares into each of them.
			void Share() {
				if (!Shared) return;
				for (size_t index = 0; index < Collectors.size(); index++) {
					Values[index] = Fold(Values[index], Values.back());
					Moving[index] |= Moving.back();
				}
			}

			// The collector this one sits inside, or a negative number.
			int32_t OuterOf(size_t index) const {
				return Outer[index];
			}

			// Whether the one stamp is the whole world's.
			bool OfTheWorld() const {
				return Whole;
			}

			// Names the component a pass reads, which every row of it starts from:
			// two components of one shape are not each other's.
			void Read(ecs::ComponentId component) {
				Reading = component;
				Start = Fold(uint64_t{0}, static_cast<uint64_t>(component.Index));
			}

			// Adds one row of the current pass, folded on from `Start`.
			void Add(Entity entity, uint64_t row) {
				const uint64_t term = RowTerm(row);
				Owners(entity, [&](size_t index) { Values[index] += term; });
			}

			template <class T> void Rows() {
				Read(ecs::Components::Of<T>());
				Source.Each<const T, const Hierarchy>(
					[&](Entity entity, const T &component, const Hierarchy &node) {
						Met = true;
						if (SourceRow(Source, entity)) return;
						Add(entity, FoldRow(Start, entity, component, node));
					}
				);
			}

			Store &Source;
			std::span<const Entity> Collectors;
			std::vector<uint64_t> Values;
			// Each collector's stamp of everything but the canvases, and the first one's of
			// the canvases alone.
			std::vector<uint64_t> Rest;
			uint64_t FirstCanvases = 0;
			std::vector<uint8_t> Moving;
			// Set by a pass that met any row, a hidden source row included.
			bool Met = false;
			// The component the last pass read, and what its rows start from.
			ecs::ComponentId Reading;
			uint64_t Start = 0;
			// Where the first stamp stood after each pass, when somebody asks.
			std::vector<detail::SignatureMark> *Marks = nullptr;

		  private:
			static constexpr int32_t NONE = -1;

			int32_t NearestTo(Entity entity) {
				Climbed.clear();
				int32_t found = NONE;
				for (Entity at = entity; at != ecs::NULL_ENTITY; at = Source.ParentOf(at)) {
					if (const int32_t known = Nearest.Find(at); known != CollectorIndex::UNKNOWN) {
						found = known;
						break;
					}
					Climbed.push_back(at);
				}
				for (const Entity at : Climbed) {
					Nearest.Set(at, found);
				}
				return found;
			}

			std::vector<int32_t> Outer;
			CollectorIndex Nearest;
			std::vector<Entity> Climbed;
			bool Whole;
			bool Shared;
		};

		// --- the flatten -----------------------------------------------------

		struct Ids {
			ClassId Object;
			ClassId Collector;
			ClassId Screen;

			Ids() {
				RegisterGuiClasses();
				Object = GuiClass("GuiObject");
				Collector = GuiClass("LayerCollector");
				Screen = GuiClass("ScreenGui");
			}
		};

		const Ids &Classes() {
			static const Ids ids;
			return ids;
		}

		bool ScreenGuiAllowed(const Store &store, Entity collector, ScreenGuiSource source, Entity viewer) {
			if (source == ScreenGuiSource::All) {
				return true;
			}

			static const core::Name starter("StarterGui");
			static const core::Name player("PlayerGui");
			static const core::Name plugins(PLUGIN_GUI_SERVICE);
			for (Entity above = store.ParentOf(collector); above != ecs::NULL_ENTITY;
				 above = store.ParentOf(above)) {
				const core::Name name = store.InstanceNameOf(above);
				// A plugin's overlay draws over the edit view, which is the
				// panel that shows `StarterGui`.
				if (name == starter || (name == plugins && store.ParentOf(above) == ecs::NULL_ENTITY)) {
					return source == ScreenGuiSource::StarterGui;
				}
				if (name == player) {
					return source == ScreenGuiSource::PlayerGui && viewer != ecs::NULL_ENTITY &&
						   store.ParentOf(above) == viewer;
				}
			}
			return false;
		}

		// How far a hovered or pressed button's fill shifts.
		//
		// Press moves further than hover and in the same direction, so holding
		// a button reads as more of what hovering it started rather than as a
		// reversal. Named here rather than written at the point of use, which
		// is `ui/Theme.cpp`'s rule: a literal at a point of use is one that
		// cannot be changed without finding every copy.
		constexpr float HOVER_SHIFT = 0.12f;
		constexpr float PRESS_SHIFT = 0.20f;

		Color3 Shift(const Color3 &colour, float amount) {
			return Color3{
				std::clamp(colour.R + amount, 0.0f, 1.0f),
				std::clamp(colour.G + amount, 0.0f, 1.0f),
				std::clamp(colour.B + amount, 0.0f, 1.0f),
			};
		}

		// Which way an `AutoButtonColor` shift goes for a given fill.
		//
		// **Away from the end the fill is already at, rather than always
		// lighter.** Lightening on hover is the obvious rule and it is
		// invisible on the one button that matters most: `Background::Color`
		// defaults to white, so `1.0 + 0.12` clamps back to `1.0` and hovering
		// a freshly created `TextButton` did nothing at all. Always darkening
		// has the same hole at the other end, against a black fill. Choosing by
		// luminance is what gives every fill somewhere to go, and it is one
		// branch rather than a special case per palette.
		//
		// Rec. 709 weights, because a shift judged by eye is judged against
		// perceived brightness - a saturated green reads as light and a
		// saturated blue as dark at the same numeric value.
		float ShiftDirection(const Color3 &colour) {
			const float luminance = 0.2126f * colour.R + 0.7152f * colour.G + 0.0722f * colour.B;
			return luminance > 0.5f ? -1.0f : 1.0f;
		}

		// A stroke's thickness in pixels, whatever it was authored in.
		//
		// **`ScaledSize` measures against the smaller side rather than the
		// area or the diagonal.** That is Roblox's rule and it is the one that
		// behaves: an outline scaled by a long thin element's width would be
		// thicker than the element is tall, and the ring would swallow it.
		//
		// @param stroke    What was authored.
		// @param reference The length a fraction is of - the smaller of the
		//        element's sides, or its text size when the glyphs took it.
		// @param scale     `Resolved::Scale`, which an authored pixel grows by.
		// @return Pixels, never negative.
		float StrokeThickness(const Stroke &stroke, float reference, float scale) {
			if (stroke.Sizing != StrokeSizing::ScaledSize) {
				return std::max(stroke.Thickness * scale, 0.0f);
			}
			return std::max(stroke.Thickness, 0.0f) * std::max(reference, 0.0f);
		}

		// How much of a border's thickness lies outside the element, for a
		// `BorderMode`.
		//
		// Three answers rather than one because the choice decides whether two
		// elements sized to touch overlap by a pixel - which is the difference
		// between a table with hairlines and a table with double rules.
		float BorderOutset(BorderMode mode, float thickness) {
			switch (mode) {
			case BorderMode::Outline:
				return thickness;
			case BorderMode::Middle:
				return thickness * 0.5f;
			case BorderMode::Inset:
				return 0.0f;
			}
			return thickness;
		}

		// Shapes an outline round an element. The outer edge is the element's
		// moved out, its radius with it, so the band is as wide in a corner as on
		// a side and its inner edge is the element's own.
		//
		// @param element   The element's fill: its bounds and held corner radius.
		// @param thickness The whole band, in pixels.
		// @param outset    How much of it lies outside the element.
		// @param join      How a square corner turns. A rounded one has none.
		// @param out       Takes the shape.
		void ShapeOutline(
			const DrawCommand &element, float thickness, float outset, LineJoin join, DrawCommand &out
		) {
			const bool rounded = element.CornerRadius > 0.0f;
			out.Kind = DrawKind::Outline;
			out.Thickness = thickness;
			out.Underlap = 0.0f;
			out.Bounds = Rect{
				Vector2{element.Bounds.Min.X - outset, element.Bounds.Min.Y - outset},
				Vector2{element.Bounds.Max.X + outset, element.Bounds.Max.Y + outset}
			};
			out.Join = rounded ? LineJoin::Round : join;
			out.CornerRadius = rounded || join != LineJoin::Miter ? element.CornerRadius + outset : 0.0f;
		}

		// How far a fill may run on under an outline that starts at its edge.
		//
		// Both edges fade over the same pixels, and two half-covered layers leave
		// a quarter of what is behind them showing. Only an outline that hides the
		// run-on gets one, which is what the fourth power says: at half opacity it
		// is next to nothing. It stays half a pixel short of the outline's far
		// side, so a hairline has none of the fill beyond it.
		float UnderlapFor(float thickness, float transparency) {
			const float opacity = 1.0f - std::clamp(transparency, 0.0f, 1.0f);
			return opacity * opacity * opacity * opacity * std::clamp(thickness - 0.5f, 0.0f, 1.0f);
		}

		// Turns an authored ramp into the two ends of the line it runs along.
		//
		// **The ends snap to the element's edges along the rotated axis**, which
		// is Roblox's rule and the one that makes a rotation read as a rotation:
		// a gradient turned ninety degrees ramps over the full *height* rather
		// than over a diagonal of the width. The extent of an axis-aligned
		// rectangle projected onto a direction is `|w·dx| + |h·dy|`, which is the
		// whole of the arithmetic below.
		//
		// **Resolved here rather than in a backend** for `DrawList`'s stated
		// reason: everything a backend receives is in canvas pixels, so an angle
		// and a size-relative offset would be two things it had to resolve
		// against a rectangle - and two backends resolving them would be two
		// answers to where the ramp starts.
		//
		// @return The index into `out.Gradients`, or -1 when there is no ramp.
		int32_t ResolveGradient(const Gradient *gradient, const Rect &bounds, DrawList &out) {
			if (gradient == nullptr || !gradient->Enabled) {
				return -1;
			}

			constexpr float TO_RADIANS = 3.14159265f / 180.0f;
			const float angle = gradient->Rotation * TO_RADIANS;
			const Vector2 direction{std::cos(angle), std::sin(angle)};

			const float width = bounds.Width();
			const float height = bounds.Height();
			const float extent = std::abs(width * direction.X) + std::abs(height * direction.Y);

			const Vector2 centre{
				(bounds.Min.X + bounds.Max.X) * 0.5f + gradient->Offset.X * width,
				(bounds.Min.Y + bounds.Max.Y) * 0.5f + gradient->Offset.Y * height,
			};

			DrawGradient resolved;
			resolved.Color = gradient->Color;
			resolved.Transparency = gradient->Transparency;
			resolved.Origin = Vector2{
				centre.X - direction.X * extent * 0.5f,
				centre.Y - direction.Y * extent * 0.5f,
			};
			resolved.Axis = Vector2{direction.X * extent, direction.Y * extent};

			out.Gradients.push_back(resolved);
			return static_cast<int32_t>(out.Gradients.size() - 1);
		}

		// Everything one element contributes to the list.
		// Text smaller than this on screen inside a zoomed-out NodeCanvas is not
		// drawn: it cannot be read, and shaping and painting it is most of what
		// a large graph costs at that zoom.
		constexpr float SMALLEST_CANVAS_TEXT = 4.0f;

		// Below this NodeCanvas zoom a node draws without its children.
		constexpr float NODE_DETAIL_ZOOM = 0.35f;

		// The NodeCanvas a walk is inside: its zoom and the selected nodes under
		// it, set while the canvas's subtree is walked and restored after, so a
		// node deep in a group still finds them without a parent walk.
		struct NodeCanvasScope {
			float Zoom = 1.0f;
			std::unordered_set<Entity> Selected;
			// What a drag is moving and how far; drawn there until release.
			std::unordered_set<Entity> Moving;
			Vector2 Offset;
			// Ports a drawn wire reaches, so their dots fill.
			std::unordered_set<Entity> Linked;
		};
		thread_local const NodeCanvasScope *ActiveNodeCanvas = nullptr;

		// The box a text is placed in. A rotated element turns about its own
		// middle and a command about the middle of its bounds, so the box is moved
		// to where the element's turn would put it.
		Rect TextBoxOf(const Resolved &resolved, const Rect &bounds) {
			const Rect box{bounds.Min + resolved.TextMin, bounds.Min + resolved.TextMax};
			if (resolved.AbsoluteRotation == 0.0f) return box;
			const float angle = resolved.AbsoluteRotation * std::numbers::pi_v<float> / 180.0f;
			const Vector2 from = box.Center() - bounds.Center();
			const Vector2 turned{
				from.X * std::cos(angle) - from.Y * std::sin(angle),
				from.X * std::sin(angle) + from.Y * std::cos(angle)
			};
			const Vector2 shift = turned - from;
			return Rect{box.Min + shift, box.Max + shift};
		}

		// Drops the wrapped lines a box has no room for, always keeping the first.
		// A label that truncates ends the last line it keeps with an ellipsis.
		void DropLines(
			const FontPackage &fonts,
			const TextShapeRequest &shape,
			float width,
			float height,
			const Label &label,
			std::span<const TextStyleSpan> styles,
			DrawCommand &run
		) {
			const auto room = [height](const ShapedText &text) {
				size_t lines = 0;
				while (lines < text.Lines.size()) {
					const ShapedLine &line = text.Lines[lines];
					if (lines > 0 &&
						line.Baseline + line.Ascent + line.Descent > height + detail::TEXT_WIDTH_SLACK)
						break;
					lines++;
				}
				return lines;
			};
			const size_t kept = room(run.Shaping);
			if (kept == run.Shaping.Lines.size()) return;

			if (label.Truncate == TextTruncate::AtEnd) {
				const std::vector<uint32_t> &stops = run.Shaping.GraphemeBoundaries;
				size_t stop = static_cast<size_t>(
					std::lower_bound(stops.begin(), stops.end(), run.Shaping.Lines[kept - 1].SourceEnd) -
					stops.begin()
				);
				for (; stop > 0; stop--) {
					std::string_view head = shape.Text.substr(0, stops[stop]);
					while (head.ends_with(' ') || head.ends_with('\n'))
						head.remove_suffix(1);
					const std::string cut = std::string(head) + "...";
					std::vector<TextStyleSpan> spans(styles.begin(), styles.end());
					std::erase_if(spans, [&](const TextStyleSpan &span) {
						return span.Begin >= head.size();
					});
					for (TextStyleSpan &span : spans)
						span.End = std::min(span.End, static_cast<uint32_t>(head.size()));
					TextShapeRequest shorter = shape;
					shorter.Text = cut;
					ShapedText laid =
						LayoutText(fonts, shorter, width, true, TextTruncate::None, label.LineHeight, spans);
					if (laid.Status != TextShapeStatus::Ok) return;
					if (laid.Lines.size() > kept) continue;
					run.Text = cut;
					run.Shaping = std::move(laid);
					return;
				}
			}

			ShapedText &shaping = run.Shaping;
			shaping.Lines.resize(kept);
			const uint32_t glyphs = shaping.Lines.back().GlyphOffset + shaping.Lines.back().GlyphCount;
			shaping.Glyphs.resize(glyphs);
			std::erase_if(shaping.Runs, [&](const ShapedRun &piece) { return piece.GlyphOffset >= glyphs; });
			std::erase_if(shaping.CaretStops, [&](const ShapedCaretStop &stop) { return stop.Line >= kept; });
		}

		// Whether one rectangle holds all of another, give or take a rounding.
		bool Covers(const Rect &outer, const Rect &inner) {
			constexpr float SLACK = 0.5f;
			return outer.Min.X <= inner.Min.X + SLACK && outer.Min.Y <= inner.Min.Y + SLACK &&
				   outer.Max.X >= inner.Max.X - SLACK && outer.Max.Y >= inner.Max.Y - SLACK;
		}

		// The smallest rectangle holding both.
		Rect Around(const Rect &left, const Rect &right) {
			return Rect{
				Vector2{std::min(left.Min.X, right.Min.X), std::min(left.Min.Y, right.Min.Y)},
				Vector2{std::max(left.Max.X, right.Max.X), std::max(left.Max.Y, right.Max.Y)},
			};
		}

		// The radius of a `UICorner` on an element.
		float RadiusOf(const Corner &corner, const Resolved &element) {
			return corner.Radius.Scale * std::min(element.AbsoluteSize.X, element.AbsoluteSize.Y) +
				   corner.Radius.Offset * element.Scale;
		}

		// Everything one element draws for itself, back to front.
		//
		// @return How many of the last commands are `UIStroke` outlines, which lie
		//         wholly outside the element.
		size_t Emit(
			const Store &store,
			Entity instance,
			Entity collector,
			const Resolved &resolved,
			const CompileRequest &request,
			const Color3 &groupTint,
			float groupOpacity,
			DrawList &out,
			Entity virtualCollection = ecs::NULL_ENTITY,
			std::string_view virtualKey = {},
			uint32_t virtualIndex = UINT32_MAX
		) {
			const Element *element = store.Get<Element>(instance);
			if (element == nullptr) {
				return 0;
			}
			const ResolvedStyle *style = store.Get<ResolvedStyle>(instance);

			const Rect bounds{
				resolved.AbsolutePosition,
				Vector2{
					resolved.AbsolutePosition.X + resolved.AbsoluteSize.X,
					resolved.AbsolutePosition.Y + resolved.AbsoluteSize.Y,
				}
			};

			// An element clipped to nothing emits nothing. Cheaper than four
			// commands a backend will scissor away, and it makes the command
			// count mean "what is on screen".
			if (resolved.Clip.Intersection(bounds).Empty()) {
				return 0;
			}

			// **And an element wholly off the canvas emits nothing either, even
			// when nothing clips it.** That is Roblox's rule for a `SurfaceGui`
			// or a `BillboardGui` with `ClipsDescendants` off: hanging over the
			// edge is allowed and being somewhere else entirely is not. The clip
			// above cannot say so, because on such a collector it is deliberately
			// a rectangle that cuts nothing - so the canvas is asked directly,
			// which is one lookup on a path that already makes several.
			// NodeCanvas content is in the canvas's own space, where the
			// collector's area is not where it looks; the canvas culls its nodes.
			// A `ScreenGui`'s clip is the screen, so it has already answered.
			const Canvas *area = store.Get<Canvas>(collector);
			if (area != nullptr && ActiveNodeCanvas == nullptr && area->Screen.Width() <= 0.0f &&
				area->Area.Intersection(bounds).Empty()) {
				return 0;
			}

			// An element over the whole safe area draws its background, image or
			// video under the cutouts too. Nothing else about it moves.
			const bool extended = area != nullptr && area->Covered.Width() > 0.0f &&
								  resolved.AbsoluteRotation == 0.0f && Covers(bounds, area->Covered) &&
								  Covers(resolved.Clip, area->Covered);
			const auto extend = [&](DrawCommand &command) {
				if (!extended) return;
				command.Bounds = Around(command.Bounds, area->Screen);
				command.Clip = Around(command.Clip, area->Screen);
			};

			out.Elements++;

			float radius = 0.0f;
			bool cornered = false;
			struct StrokeChild {
				const Stroke *Value = nullptr;
				Entity Instance;
			};
			std::vector<StrokeChild> strokes;
			const Gradient *gradient = nullptr;
			const PresentationState *presentation = nullptr;
			const ElementModifiers *own = store.Get<ElementModifiers>(instance);
			const bool ownCorners = own != nullptr && own->Corners != CornerMode::None;
			if (ownCorners) {
				radius = detail::OwnCornerRadius(*own, resolved.AbsoluteSize, resolved.Scale);
				cornered = true;
			}
			if (own != nullptr && own->Outlined != OutlineMode::None && own->Outline.Transparency < 1.0f) {
				strokes.push_back(StrokeChild{&own->Outline, ecs::NULL_ENTITY});
			}
			store.EachChild(instance, [&](Entity child) {
				if (const Corner *corner = store.Get<Corner>(child); corner != nullptr && !ownCorners) {
					// Against the *smaller* axis, which is what stops a scale
					// of 0.5 turning a wide element into an ellipse.
					radius = RadiusOf(*corner, resolved);
					cornered = true;
				}
				if (const Stroke *found = store.Get<Stroke>(child);
					found != nullptr && found->Enabled && found->Transparency < 1.0f) {
					strokes.push_back(StrokeChild{found, child});
				}
				if (gradient == nullptr) {
					gradient = store.Get<Gradient>(child);
				}
				if (presentation == nullptr) {
					presentation = store.Get<PresentationState>(child);
				}
			});

			// Back to front. A stroke's `ZIndex` orders it among its siblings
			// only; the element's own place in the list is the element's.
			std::stable_sort(
				strokes.begin(), strokes.end(), [](const StrokeChild &left, const StrokeChild &right) {
					return left.Value->ZIndex < right.Value->ZIndex;
				}
			);

			// A node canvas node and port round themselves unless a `UICorner`
			// says otherwise: the node by its style, the port by its shape.
			bool turnedPort = false;
			if (!cornered) {
				if (store.Get<NodeCanvasNode>(instance) != nullptr) {
					radius = detail::NodeCanvasNodeRadius(store, instance, resolved.AbsoluteSize);
				} else if (store.Get<NodeCanvasPort>(instance) != nullptr) {
					const NodeCanvasPortStyle *shape = store.Get<NodeCanvasPortStyle>(instance);
					const float half = std::min(resolved.AbsoluteSize.X, resolved.AbsoluteSize.Y) * 0.5f;
					const NodePortShape kind = shape != nullptr ? shape->Shape : NodePortShape::Circle;
					radius = kind == NodePortShape::Circle	 ? half
							 : kind == NodePortShape::Square ? 2.0f
															 : 1.5f;
					turnedPort = kind == NodePortShape::Diamond;
				}
			}

			const auto presentationValue = [&](PresentationProperty property) -> const PresentationValue * {
				const PresentationOverride *override = presentation != nullptr && presentation->Active
														   ? presentation->Overrides.Find(property)
														   : nullptr;
				return override != nullptr ? &override->Value : nullptr;
			};

			// **One resolve for the element and one for its outline, and the
			// second is a gradient one level deeper.** Roblox's arrangement: a
			// `UIGradient` under a `GuiObject` ramps what that object draws, and
			// one under a `UIStroke` ramps the stroke. The same component either
			// way, so an outline that fades along its length costs no second set
			// of properties.
			const int32_t ramp = ResolveGradient(gradient, bounds, out);

			// **On `base`, so every command this element emits inherits it.** The
			// exception is the `UIStroke` outline at the bottom, which takes its
			// own or none - and it is written as an override there rather than as
			// an omission here, because a command that quietly did not inherit
			// would be the one nobody notices is unramped.
			DrawCommand base;
			base.Gradient = ramp;
			base.Source = instance;
			base.Collection = virtualCollection;
			base.Key = virtualKey;
			base.Index = virtualIndex;
			base.Collector = collector;
			base.Spatial = store.Get<SpatialCanvas>(collector) != nullptr;
			base.Bounds = bounds;
			base.Clip = resolved.Clip;
			base.Rotation = resolved.AbsoluteRotation;
			if (const PresentationValue *rotation = presentationValue(PresentationProperty::Rotation);
				rotation != nullptr && rotation->Type == PresentationValueType::Number) {
				base.Rotation += rotation->Number;
			}
			if (turnedPort) {
				const Vector2 middle = bounds.Center();
				const Vector2 half = (bounds.Max - bounds.Min) * (0.5f * 0.78f);
				base.Bounds = Rect{middle - half, middle + half};
				base.Rotation += 45.0f;
			}

			// What every outline goes round, with the radius held to half the
			// shorter side so that adding a thickness to it keeps a band even.
			DrawCommand edge;
			edge.Bounds = AtLeastAPixel(base.Bounds, base.Rotation != 0.0f);
			edge.CornerRadius = std::clamp(
				radius, 0.0f, std::max(std::min(edge.Bounds.Width(), edge.Bounds.Height()) * 0.5f, 0.0f)
			);
			base.CornerRadius = edge.CornerRadius;

			const Label *content = store.Get<Label>(instance);
			const bool hasText = content != nullptr && !content->Text.empty();

			// The band a stroke draws round the element, or zero when it draws
			// none. Held to a pixel, which is the thinnest a painter draws.
			const auto ringThickness = [&](const Stroke &stroke) {
				if (hasText && stroke.Apply == StrokeMode::Contextual) return 0.0f;
				const float thickness =
					StrokeThickness(stroke, std::min(bounds.Width(), bounds.Height()), resolved.Scale);
				return thickness > 0.0f ? std::max(thickness, 1.0f) : 0.0f;
			};
			const auto strokeRamp = [&](const StrokeChild &child) {
				const Gradient *found = nullptr;
				if (child.Instance == ecs::NULL_ENTITY) return found;
				store.EachChild(child.Instance, [&](Entity ramping) {
					if (found == nullptr) found = store.Get<Gradient>(ramping);
				});
				return found;
			};
			// A square fill that is not turned has hard edges, which need none.
			if (edge.CornerRadius > 0.0f || base.Rotation != 0.0f) {
				for (const StrokeChild &child : strokes) {
					const float thickness = ringThickness(*child.Value);
					const Gradient *over = thickness > 0.0f ? strokeRamp(child) : nullptr;
					// A ramp that clears the outline anywhere would show the run-on.
					const bool clears = over != nullptr && over->Enabled &&
										!(over->Transparency == core::NumberSequence{0.0f});
					if (thickness > 0.0f && !clears) {
						base.Underlap =
							std::max(base.Underlap, UnderlapFor(thickness, child.Value->Transparency));
					}
				}
			}

			const auto tintByGroup = [&](const Color3 &colour) {
				return Color3{
					colour.R * groupTint.R,
					colour.G * groupTint.G,
					colour.B * groupTint.B,
				};
			};
			const auto fadeByGroup = [&](float transparency) {
				return 1.0f - (1.0f - std::clamp(transparency, 0.0f, 1.0f)) * groupOpacity;
			};

			if (const Background *background = store.Get<Background>(instance); background != nullptr) {
				Color3 fill = background->Color;
				float transparency = background->Transparency;
				if (style != nullptr) {
					if (const StyleValue *value =
							StyleValueFor(*style, "BackgroundColor3", StyleValueType::Color)) {
						fill = value->Color;
					}
					if (const StyleValue *value =
							StyleValueFor(*style, "BackgroundTransparency", StyleValueType::Number)) {
						transparency = value->Number;
					}
				}
				if (const ecs::AttributeValue *value = VirtualBindingValue(
						store, instance, virtualCollection, virtualKey, "BackgroundColor3"
					);
					value != nullptr && value->Type == ecs::PropertyType::Color3) {
					fill = value->Color3;
				}
				if (const ecs::AttributeValue *value = VirtualBindingValue(
						store, instance, virtualCollection, virtualKey, "BackgroundTransparency"
					);
					value != nullptr && value->Type == ecs::PropertyType::Float) {
					transparency = value->Float;
				}
				if (const PresentationValue *value = presentationValue(PresentationProperty::BackgroundColor);
					value != nullptr && value->Type == PresentationValueType::Color) {
					fill = value->Color;
				}
				if (const PresentationValue *value =
						presentationValue(PresentationProperty::BackgroundTransparency);
					value != nullptr && value->Type == PresentationValueType::Number) {
					transparency = value->Number;
				}

				// **Applied here and never stored back**, so `BackgroundColor3`
				// reads what the author wrote however the pointer is behaving.
				// `Button::AutoButtonColor` says so at the field.
				// **`Interactable` stops the shift as well as the event.** A
				// greyed-out button that still lit up under the pointer would be
				// telling a person it is pressable while refusing to be pressed,
				// which is the one thing the property exists to prevent.
				if (const Button *button = store.Get<Button>(instance);
					button != nullptr && button->AutoButtonColor && element->Interactable) {
					const float direction = ShiftDirection(fill);
					if (instance == request.Pressed) {
						fill = Shift(fill, direction * PRESS_SHIFT);
					} else if (instance == request.Hovered) {
						fill = Shift(fill, direction * HOVER_SHIFT);
					}
				}

				// A fully transparent GuiObject still establishes the shared draw-list
				// geometry used by picking and gamepad navigation. The painter receives
				// an alpha-zero rectangle, while a hidden Element emits no command at
				// all, which keeps visibility and transparency distinct.
				DrawCommand rectangle = base;
				rectangle.Kind = DrawKind::Rectangle;
				rectangle.Bounds = edge.Bounds;
				rectangle.Tint = tintByGroup(fill);
				rectangle.Transparency = fadeByGroup(transparency);
				extend(rectangle);
				out.Commands.push_back(rectangle);

				// A `UICorner` takes the border away, as on Roblox: the outline of
				// a rounded element is a `UIStroke`. A node keeps its border, which
				// is how it is outlined whatever rounds it.
				const bool bordered =
					!cornered || edge.CornerRadius <= 0.0f || store.Get<NodeCanvasNode>(instance) != nullptr;
				if (background->BorderSizePixel > 0 && transparency < 1.0f && bordered) {
					const float thickness = static_cast<float>(background->BorderSizePixel);
					DrawCommand border = base;
					ShapeOutline(
						edge, thickness, BorderOutset(background->Border, thickness), LineJoin::Miter, border
					);
					border.Tint = tintByGroup(background->BorderColor);

					// Roblox's border fades with the *background*'s
					// transparency and has none of its own. Kept, because a
					// script fading a panel expects the outline to go with it.
					border.Transparency = fadeByGroup(transparency);
					out.Commands.push_back(border);
				}
			}

			// A node widget draws its track, box or switch over its background
			// and under the label that shows its value.
			if (store.Get<NodeCanvasWidget>(instance) != nullptr) {
				detail::EmitNodeCanvasWidgetChrome(
					store,
					request,
					instance,
					collector,
					resolved,
					ActiveNodeCanvas != nullptr ? ActiveNodeCanvas->Zoom : 1.0f,
					out
				);
			}

			if (const Picture *picture = store.Get<Picture>(instance);
				picture != nullptr &&
				(picture->Image.IsValid() ||
				 VirtualBindingValue(store, instance, virtualCollection, virtualKey, "Image") != nullptr)) {
				Color3 colour = picture->Color;
				float transparency = picture->Transparency;
				if (style != nullptr) {
					if (const StyleValue *value =
							StyleValueFor(*style, "ImageColor3", StyleValueType::Color)) {
						colour = value->Color;
					}
					if (const StyleValue *value =
							StyleValueFor(*style, "ImageTransparency", StyleValueType::Number)) {
						transparency = value->Number;
					}
				}
				if (const ecs::AttributeValue *value =
						VirtualBindingValue(store, instance, virtualCollection, virtualKey, "ImageColor3");
					value != nullptr && value->Type == ecs::PropertyType::Color3) {
					colour = value->Color3;
				}
				if (const ecs::AttributeValue *value = VirtualBindingValue(
						store, instance, virtualCollection, virtualKey, "ImageTransparency"
					);
					value != nullptr && value->Type == ecs::PropertyType::Float) {
					transparency = value->Float;
				}
				if (const PresentationValue *value = presentationValue(PresentationProperty::ImageColor);
					value != nullptr && value->Type == PresentationValueType::Color) {
					colour = value->Color;
				}
				if (const PresentationValue *value =
						presentationValue(PresentationProperty::ImageTransparency);
					value != nullptr && value->Type == PresentationValueType::Number) {
					transparency = value->Number;
				}
				// **The state image wins and neither is stored back**, which is
				// `AutoButtonColor`'s rule for the same reason: `Image` has to
				// read what the author wrote whatever the pointer is doing.
				// `Interactable` switches the swap off with the colour shift,
				// because a greyed-out button showing its hover art would be
				// telling a person it is pressable.
				core::Name shown = picture->Image;
				if (const ecs::AttributeValue *value =
						VirtualBindingValue(store, instance, virtualCollection, virtualKey, "Image");
					value != nullptr && value->Type == ecs::PropertyType::Name) {
					shown = value->Name;
				}
				if (element->Interactable) {
					if (instance == request.Pressed && picture->PressedImage.IsValid()) {
						shown = picture->PressedImage;
					} else if (instance == request.Hovered && picture->HoverImage.IsValid()) {
						shown = picture->HoverImage;
					}
				}

				if (transparency < 1.0f) {
					DrawCommand image = base;
					image.Kind = DrawKind::Image;
					image.Image = shown;
					image.Resample = picture->Resample;
					image.Tint = tintByGroup(colour);
					image.Transparency = fadeByGroup(transparency);
					image.Scale = picture->Scale;
					image.SliceCenter = picture->SliceCenter;
					image.SliceScale = picture->SliceScale;
					image.Sample = Rect{
						picture->RectOffset,
						Vector2{
							picture->RectOffset.X + picture->RectSize.X,
							picture->RectOffset.Y + picture->RectSize.Y,
						}
					};
					image.Tile = picture->TileSize.Resolve(resolved.AbsoluteSize);
					image.Shader = picture->Shader;
					extend(image);
					out.Commands.push_back(image);
				}
			}

			if (const VideoSource *video = store.Get<VideoSource>(instance);
				video != nullptr && video->Video.IsValid()) {
				DrawCommand picture = base;
				picture.Kind = DrawKind::Image;
				picture.Image = VideoTextureName(instance);
				picture.Tint = tintByGroup(Color3{1.0f, 1.0f, 1.0f});
				picture.Transparency = fadeByGroup(0.0f);
				extend(picture);
				out.Commands.push_back(picture);
			}

			if (const Viewport *viewport = store.Get<Viewport>(instance);
				viewport != nullptr && viewport->CurrentCamera != ecs::NULL_ENTITY &&
				viewport->Transparency < 1.0f) {
				DrawCommand scene = base;
				scene.Kind = DrawKind::Viewport;
				scene.Tint = tintByGroup(viewport->Color);
				scene.Transparency = fadeByGroup(viewport->Transparency);
				out.Commands.push_back(scene);
			}

			if (const Label *label = store.Get<Label>(instance); label != nullptr) {
				// A text box with nothing typed shows its placeholder, in the
				// placeholder's colour. One command either way, because a
				// backend drawing "the text" should not have to know which of
				// the two strings it is.
				const std::string *text = &label->Text;
				Color3 colour = label->Color;
				float transparency = label->Transparency;
				if (style != nullptr) {
					if (const StyleValue *value =
							StyleValueFor(*style, "TextColor3", StyleValueType::Color)) {
						colour = value->Color;
					}
					if (const StyleValue *value =
							StyleValueFor(*style, "TextTransparency", StyleValueType::Number)) {
						transparency = value->Number;
					}
				}
				if (const ecs::AttributeValue *value =
						VirtualBindingValue(store, instance, virtualCollection, virtualKey, "TextColor3");
					value != nullptr && value->Type == ecs::PropertyType::Color3) {
					colour = value->Color3;
				}
				if (const ecs::AttributeValue *value = VirtualBindingValue(
						store, instance, virtualCollection, virtualKey, "TextTransparency"
					);
					value != nullptr && value->Type == ecs::PropertyType::Float) {
					transparency = value->Float;
				}
				if (const PresentationValue *value = presentationValue(PresentationProperty::TextColor);
					value != nullptr && value->Type == PresentationValueType::Color) {
					colour = value->Color;
				}
				if (const PresentationValue *value =
						presentationValue(PresentationProperty::TextTransparency);
					value != nullptr && value->Type == PresentationValueType::Number) {
					transparency = value->Number;
				}
				const TextResolutionRequest resolution{
					request.Catalogue,
					request.Locale,
					request.StudioMissingLocalizationMarker,
					1.0f,
					request.Fonts
				};
				bool rightToLeft = false;
				std::string resolvedText = ResolveText(store, instance, *label, resolution, &rightToLeft);
				if (const ecs::AttributeValue *value =
						VirtualBindingValue(store, instance, virtualCollection, virtualKey, "Text");
					value != nullptr && value->Type == ecs::PropertyType::String) {
					resolvedText = value->String;
				}
				text = &resolvedText;

				const Entry *entry = store.Get<Entry>(instance);
				std::string protectedText;
				if (entry != nullptr && text->empty()) {
					text = &entry->PlaceholderText;
					colour = entry->PlaceholderColor;
				} else if (entry != nullptr && entry->Password) {
					// Keep the authored value for editing and replication, but replace
					// every visible grapheme after composition has been applied. A
					// password's echo must not reveal a Unicode byte count either.
					protectedText.assign(Characters(*text), '*');
					text = &protectedText;
				}

				// **Parsed, then cut, then the spans are cut to match.** Roblox
				// applies `MaxVisibleGraphemes` to what a reader sees rather than
				// to what an author typed, so a typewriter effect on a marked-up
				// string reveals letters and not tags.
				std::string plain;
				std::vector<DrawSpan> spans;
				if (label->Rich && !text->empty()) {
					ParseRichText(*text, *label, plain, spans);
					text = &plain;
				}

				const std::string_view shown = FirstCharacters(*text, label->MaxVisible);
				if (shown.size() < text->size()) {
					const auto cut = static_cast<uint32_t>(shown.size());
					spans.erase(
						std::remove_if(
							spans.begin(),
							spans.end(),
							[cut](const DrawSpan &span) { return span.Begin >= cut; }
						),
						spans.end()
					);
					for (DrawSpan &span : spans) {
						span.End = std::min(span.End, cut);
					}
				}

				const bool legible =
					ActiveNodeCanvas == nullptr ||
					static_cast<float>(resolved.TextSize) * ActiveNodeCanvas->Zoom >= SMALLEST_CANVAS_TEXT;
				// A node widget's value sits in its own part of the row.
				const NodeCanvasWidget *widgetValue = store.Get<NodeCanvasWidget>(instance);
				const Rect textBounds = widgetValue != nullptr
											? detail::NodeCanvasWidgetValueRect(*widgetValue, bounds)
											: TextBoxOf(resolved, bounds);
				const bool wraps = detail::WrapsText(*label);
				const float textWidth = textBounds.Width() + detail::TEXT_WIDTH_SLACK;
				if (!shown.empty() && transparency < 1.0f && legible && textBounds.Width() > 0.0f) {
					DrawCommand run = base;
					run.Bounds = textBounds;
					run.Kind = DrawKind::Text;
					run.Text = std::string(shown);
					run.Tint = tintByGroup(colour);
					run.Transparency = fadeByGroup(transparency);
					std::vector<TextStyleSpan> shapeStyles;
					shapeStyles.reserve(spans.size());
					for (const DrawSpan &span : spans) {
						shapeStyles.push_back(
							TextStyleSpan{
								.Begin = span.Begin,
								.End = span.End,
								.Tint = tintByGroup(span.Tint),
								.Transparency = fadeByGroup(span.Transparency),
								.PixelSize = span.Size > 0 ? static_cast<float>(span.Size) : 0.0f,
								.Font = span.Font,
								.Underline = span.Underline,
								.Strike = span.Strike,
							}
						);
					}
					if (request.Fonts != nullptr) {
						const detail::ResolvedShaping shaping =
							detail::ShapingOf(store, instance, rightToLeft);
						const TextShapeRequest shape{
							.Text = shown,
							.Role = label->Font,
							.Direction = shaping.Direction,
							.PixelSize = static_cast<float>(resolved.TextSize),
							.Features = shaping.Features.View(),
						};
						// Unstyled runs come from the shaping cache, so a pan or a
						// colour change does not reshape text whose words did not move.
						run.Shaping = shapeStyles.empty() ? detail::LayoutTextCached(
																*request.Fonts,
																shape,
																textWidth,
																wraps,
																label->Truncate,
																label->LineHeight
															)
														  : LayoutText(
																*request.Fonts,
																shape,
																textWidth,
																wraps,
																label->Truncate,
																label->LineHeight,
																shapeStyles
															);
						// Wrapped text shows only the lines its box has room for. A box
						// somebody types in keeps them all and clips, so a caret can
						// stand on any of them.
						if (wraps && entry == nullptr) {
							DropLines(
								*request.Fonts,
								shape,
								textWidth,
								textBounds.Height(),
								*label,
								shapeStyles,
								run
							);
						}
						ApplyTextStyles(
							run.Shaping,
							shapeStyles,
							run.Tint,
							run.Transparency,
							label->Font,
							static_cast<float>(resolved.TextSize)
						);
					}
					run.Spans = std::move(spans);
					run.TextSize = resolved.TextSize;
					run.Font = label->Font;
					run.XAlignment = label->XAlignment;
					run.YAlignment = label->YAlignment;
					run.Wrapped = wraps;
					run.Truncate = label->Truncate;
					run.LineHeight = label->LineHeight;
					run.StrokeTint = tintByGroup(label->StrokeColor);
					run.StrokeTransparency = fadeByGroup(label->StrokeTransparency);

					// **A contextual `UIStroke` on a text element outlines the
					// glyphs, and that is what "contextual" means.** It wins over
					// `TextStrokeColor3` rather than adding to it, because the
					// two are one outline and drawing both would double its
					// weight - and a modifier an author put there deliberately is
					// the more specific of the two.
					// **Measured against the *drawn* text size, not the
					// authored one.** `resolved.TextSize` is what `TextScaled`
					// settled on, so a scaled stroke on a shrinking label stays
					// in proportion to the glyphs it is actually outlining.
					//
					// A text run carries one outline of one width, so the front
					// contextual stroke is the one that shows.
					const auto front = std::find_if(
						strokes.rbegin(), strokes.rend(), [&resolved](const StrokeChild &stroke) {
							return stroke.Value->Apply == StrokeMode::Contextual &&
								   StrokeThickness(
									   *stroke.Value,
									   static_cast<float>(std::max(resolved.TextSize, 0)),
									   resolved.Scale
								   ) > 0.0f;
						}
					);
					if (front != strokes.rend()) {
						run.StrokeTint = tintByGroup(front->Value->Color);
						run.StrokeTransparency = fadeByGroup(front->Value->Transparency);
					}

					// Text longer than its box runs past the edge, as in Roblox,
					// unless the element clips what is inside it. A text box
					// always keeps its text in.
					const bool contained =
						element->ClipsDescendants || entry != nullptr || widgetValue != nullptr;
					run.Clip = contained ? resolved.Clip.Intersection(bounds) : resolved.Clip;
					out.Commands.push_back(run);
				}
			}

			// Last of this element's commands, so it sits over its own fill and
			// its own text - which is what an outline is for.
			// **Not drawn as a rectangle when a text element took it**, because
			// the run above already outlined the glyphs with it - drawing both
			// would put a box round a label whose author asked for an outlined
			// word. An element with no `Label` has no content to be contextual
			// about, so `Contextual` falls back to the rectangle there, which is
			// Roblox's rule and the reason the default member is the one it is.
			size_t outlines = 0;
			for (const StrokeChild &child : strokes) {
				const Stroke *stroke = child.Value;
				const float thickness = ringThickness(*stroke);
				if (thickness <= 0.0f) {
					continue;
				}

				DrawCommand outline = base;
				ShapeOutline(edge, thickness, thickness, stroke->Join, outline);
				outline.Tint = tintByGroup(stroke->Color);
				outline.Transparency = fadeByGroup(stroke->Transparency);

				// The stroke's own ramp, and *only* its own: an outline is a
				// separate thing an author gave a separate colour, so inheriting
				// the fill's gradient would tint it with a ramp nobody asked for.
				outline.Gradient = ResolveGradient(strokeRamp(child), outline.Bounds, out);
				out.Commands.push_back(outline);
				outlines++;
			}
			return outlines;
		}

		// The thumbs a scrolling frame draws.
		//
		// **Read from `ScrollState` rather than worked out here**, which is the
		// change that made a bar draggable. The layout already decides where each
		// thumb is - it has to, because the canvas and the window are what it
		// places children against - and a second copy of that arithmetic here
		// would be a bar drawn in one place and grabbed in another.
		void EmitScrollbars(
			const Store &store,
			Entity instance,
			Entity collector,
			const Resolved &resolved,
			const Color3 &groupTint,
			float groupOpacity,
			DrawList &out
		) {
			const Scrolling *scrolling = store.Get<Scrolling>(instance);
			const ScrollState *state = store.Get<ScrollState>(instance);
			if (scrolling == nullptr || state == nullptr || scrolling->BarThickness <= 0 ||
				scrolling->BarTransparency >= 1.0f) {
				return;
			}

			const Rect bounds{
				resolved.AbsolutePosition,
				Vector2{
					resolved.AbsolutePosition.X + resolved.AbsoluteSize.X,
					resolved.AbsolutePosition.Y + resolved.AbsoluteSize.Y,
				},
			};

			DrawCommand bar;
			bar.Source = instance;
			bar.Collector = collector;
			bar.Spatial = store.Get<SpatialCanvas>(collector) != nullptr;
			bar.Clip = resolved.Clip.Intersection(bounds);
			bar.CornerRadius = static_cast<float>(scrolling->BarThickness) * 0.5f;
			bar.Tint = Color3{
				scrolling->BarColor.R * groupTint.R,
				scrolling->BarColor.G * groupTint.G,
				scrolling->BarColor.B * groupTint.B,
			};
			bar.Transparency =
				1.0f - (1.0f - std::clamp(scrolling->BarTransparency, 0.0f, 1.0f)) * groupOpacity;

			// **Three images or none, and `MidImage` is what decides.** Roblox
			// draws a bar as two caps and a stretched middle; a bar with only a
			// cap set would be one that drew a corner and no length, so the
			// middle is the one that turns the path on and the caps default to it
			// when unset. Unset entirely leaves the rounded rectangle, which is a
			// perfectly good scroll bar and is what the default theme is.
			const bool pictured = scrolling->MidImage.IsValid();
			const core::Name cap = scrolling->TopImage.IsValid() ? scrolling->TopImage : scrolling->MidImage;
			const core::Name tail =
				scrolling->BottomImage.IsValid() ? scrolling->BottomImage : scrolling->MidImage;

			// The caps take one thickness each and the middle stretches between
			// them, which is a nine-slice in one dimension done with three quads
			// - a `ScaleType::Slice` cannot express it, because the slice centre
			// is in image pixels and these are three separate images.
			const auto strip = [&](const Rect &whole, bool downwards) {
				if (!pictured) {
					bar.Kind = DrawKind::Rectangle;
					bar.Image = core::Name{};
					bar.Bounds = whole;
					out.Commands.push_back(bar);
					return;
				}

				const float size = static_cast<float>(scrolling->BarThickness);
				const float length = downwards ? whole.Height() : whole.Width();
				const float ends = std::min(size, length * 0.5f);

				bar.Kind = DrawKind::Image;
				bar.Scale = ScaleType::Stretch;

				const auto piece =
					[&](float from, float to, const core::Name &image) {
						if (!(to > from)) {
							return;
						}
						bar.Image = image;
						bar.Bounds = downwards
									 ? Rect{Vector2{whole.Min.X, whole.Min.Y + from},
											Vector2{whole.Max.X, whole.Min.Y + to}}
									 : Rect{Vector2{whole.Min.X + from, whole.Min.Y},
											Vector2{whole.Min.X + to, whole.Max.Y}};
						out.Commands.push_back(bar);
					};

				piece(0.0f, ends, cap);
				piece(ends, length - ends, scrolling->MidImage);
				piece(length - ends, length, tail);
			};

			if (!state->VerticalThumb.Empty()) {
				strip(state->VerticalThumb, true);
			}
			if (!state->HorizontalThumb.Empty()) {
				strip(state->HorizontalThumb, false);
			}
		}

		// Walks one subtree in paint order.
		//
		// Parent first, then children sorted by `ZIndex`. **A child is drawn
		// over its parent whatever its `ZIndex`**, which is
		// `ZIndexBehavior::Sibling` and Roblox's modern default; `Global` is
		// applied afterwards, as a stable sort of the whole collector's list.
		StyleState StyleStateFor(const Store &store, Entity instance, const CompileRequest &request) {
			StyleState state = StyleState::None;
			if (instance == request.Hovered) {
				state = state | StyleState::Hovered;
			}
			if (instance == request.Pressed) {
				state = state | StyleState::Pressed;
			}
			if (const Entity service = GuiServiceOf(store); service != ecs::NULL_ENTITY) {
				if (const GuiServiceState *gui = store.Get<GuiServiceState>(service); gui != nullptr) {
					if (gui->SelectedObject == instance) {
						state = state | StyleState::Selected;
					}
					if (gui->FocusedTextBox == instance) {
						state = state | StyleState::Focused;
					}
				}
			}
			if (const Element *element = store.Get<Element>(instance);
				element != nullptr && !element->Interactable) {
				state = state | StyleState::Disabled;
			}
			return state;
		}

		const UITheme *ThemeFor(const Store &store, Entity collector) {
			const ThemeBinding *binding = store.Get<ThemeBinding>(collector);
			if (binding == nullptr || !store.Alive(binding->Theme)) {
				return nullptr;
			}
			return store.Get<UITheme>(binding->Theme);
		}

	}

	void CollectDirectStyleValues(const Store &store, Entity instance, StyleSet &direct) {
		const StyleDirect *authored = store.Get<StyleDirect>(instance);
		const auto directlySet = [authored](StyleDirectProperty property) {
			return authored != nullptr && authored->Has(property);
		};
		const Background defaultBackground;
		if (const Background *background = store.Get<Background>(instance); background != nullptr) {
			if (directlySet(StyleDirectProperty::BackgroundColor) ||
				!(background->Color == defaultBackground.Color)) {
				(void)direct.Set({core::Name("BackgroundColor3"), StyleValue::FromColor(background->Color)});
			}
			if (directlySet(StyleDirectProperty::BackgroundTransparency) ||
				background->Transparency != defaultBackground.Transparency) {
				(void)direct.Set(
					{core::Name("BackgroundTransparency"), StyleValue::FromNumber(background->Transparency)}
				);
			}
		}
		const Label defaultLabel;
		if (const Label *label = store.Get<Label>(instance); label != nullptr) {
			if (directlySet(StyleDirectProperty::TextColor) || !(label->Color == defaultLabel.Color)) {
				(void)direct.Set({core::Name("TextColor3"), StyleValue::FromColor(label->Color)});
			}
			if (directlySet(StyleDirectProperty::TextTransparency) ||
				label->Transparency != defaultLabel.Transparency) {
				(void)direct.Set(
					{core::Name("TextTransparency"), StyleValue::FromNumber(label->Transparency)}
				);
			}
		}
		const Picture defaultPicture;
		if (const Picture *picture = store.Get<Picture>(instance); picture != nullptr) {
			if (directlySet(StyleDirectProperty::ImageColor) || !(picture->Color == defaultPicture.Color)) {
				(void)direct.Set({core::Name("ImageColor3"), StyleValue::FromColor(picture->Color)});
			}
			if (directlySet(StyleDirectProperty::ImageTransparency) ||
				picture->Transparency != defaultPicture.Transparency) {
				(void)direct.Set(
					{core::Name("ImageTransparency"), StyleValue::FromNumber(picture->Transparency)}
				);
			}
		}
	}

	namespace {

		ResolvedStyle
		ResolveAuthoredStyle(Store &store, Entity instance, Entity collector, const CompileRequest &request) {
			ResolvedStyle result;
			result.State = StyleStateFor(store, instance, request);
			StyleSet direct;
			CollectDirectStyleValues(store, instance, direct);
			StyleClasses emptyClasses;
			const StyleClasses *classes = &emptyClasses;
			if (const StyleClass *authored = store.Get<StyleClass>(instance); authored != nullptr) {
				classes = &authored->Names;
			}
			std::array<StyleRule, MAXIMUM_STYLE_RULES> rules{};
			size_t count = 0;
			bool overflow = false;
			store.EachChild(instance, [&](Entity child) {
				const UIStyle *style = store.Get<UIStyle>(child);
				if (style == nullptr) {
					return;
				}
				if (count == rules.size()) {
					overflow = true;
					return;
				}
				if (!overflow) {
					rules[count++] = style->Rule;
				}
			});
			const UITheme *theme = ThemeFor(store, collector);
			const StyleSet emptyTheme;
			if (overflow || !ResolveStyle(
								theme != nullptr ? theme->Tokens : emptyTheme,
								*classes,
								{rules.data(), count},
								direct,
								result.State,
								result.Values
							)) {
				if (overflow) {
					ENGINE_WARN_EVERY(
						5.0,
						"gui element {} has more than {} UIStyle children; styles were refused",
						instance.Id,
						MAXIMUM_STYLE_RULES
					);
				}
				result = {};
			}
			store.Set(instance, result);
			return result;
		}

		const StyleValue *
		StyleValueFor(const ResolvedStyle &style, std::string_view name, StyleValueType type) {
			const StyleValue *value = style.Values.Find(core::Name(name));
			return value != nullptr && value->Type == type ? value : nullptr;
		}

		const ecs::AttributeValue *VirtualBindingValue(
			const Store &store,
			Entity instance,
			Entity collectionOn,
			std::string_view key,
			std::string_view target
		) {
			if (collectionOn == ecs::NULL_ENTITY || key.empty()) return nullptr;
			const VirtualCollection *collection = store.Get<VirtualCollection>(collectionOn);
			const VirtualRecord *record =
				collection != nullptr ? FindVirtualRecord(*collection, key) : nullptr;
			if (record == nullptr) return nullptr;
			const ecs::AttributeValue *result = nullptr;
			store.EachChild(instance, [&](Entity child) {
				const Binding *binding = store.Get<Binding>(child);
				if (result != nullptr || binding == nullptr || binding->Target.Text() != target ||
					!binding->SourcePath.starts_with("$item."))
					return;
				result = FindVirtualField(*record, std::string_view(binding->SourcePath).substr(6));
			});
			return result;
		}

		// Where a child paints among what it is compared with.
		int32_t PaintOrder(const Store &store, Entity entity) {
			if (const Element *element = store.Get<Element>(entity)) return element->ZIndex;
			const ParticleLayer *particles = store.Get<ParticleLayer>(entity);
			return particles != nullptr ? particles->ZIndex : 0;
		}

		// Leaves the place of an emitter's particles over its parent, an element or a
		// collector.
		void EmitParticleLayer(
			const Store &store,
			Entity emitter,
			Entity instance,
			Entity collector,
			const Resolved &parent,
			const Rect &clip,
			const Color3 &tint,
			float opacity,
			DrawList &out
		) {
			DrawCommand command;
			command.Kind = DrawKind::Particles;
			command.Source = emitter;
			command.Collector = collector;
			command.Spatial = store.Get<SpatialCanvas>(collector) != nullptr;
			command.Bounds = Rect{parent.AbsolutePosition, parent.AbsolutePosition + parent.AbsoluteSize};
			command.Clip = clip;
			command.Rotation = parent.AbsoluteRotation;
			if (const ElementModifiers *own = store.Get<ElementModifiers>(instance);
				own != nullptr && own->Corners != CornerMode::None) {
				command.CornerRadius = detail::OwnCornerRadius(*own, parent.AbsoluteSize, parent.Scale);
			} else {
				store.EachChild(instance, [&](Entity child) {
					if (const Corner *corner = store.Get<Corner>(child))
						command.CornerRadius = RadiusOf(*corner, parent);
				});
			}
			command.Tint = tint;
			command.Transparency = 1.0f - opacity;
			out.Commands.push_back(std::move(command));
		}

		void Walk(
			Store &store,
			Entity instance,
			Entity collector,
			const CompileRequest &request,
			int depth,
			const Color3 &inheritedTint,
			float inheritedOpacity,
			DrawList &out,
			Entity virtualCollection = ecs::NULL_ENTITY,
			std::string_view virtualKey = {},
			uint32_t virtualIndex = UINT32_MAX,
			float virtualOffsetX = 0.0f,
			float virtualOffsetY = 0.0f,
			const Rect *virtualClip = nullptr,
			Vector2 virtualRootSize = Vector2::Zero,
			uint8_t maskDepth = 0
		) {
			if (SourceRow(store, instance)) return;
			if (depth > 256) {
				// The whole subtree below here is dropped from the draw list
				// with the rest of the interface still painting, which reads as
				// one panel having gone missing.
				ENGINE_WARN_EVERY(
					5.0, "gui tree deeper than 256 at entity {}; the rest is not drawn", instance.Id
				);
				return;
			}

			const Resolved *resolved = store.Get<Resolved>(instance);
			if (resolved == nullptr || !resolved->Rendered) {
				return;
			}

			Color3 tint = inheritedTint;
			float opacity = inheritedOpacity;
			if (const Group *group = store.Get<Group>(instance)) {
				tint = Color3{
					tint.R * group->Color.R,
					tint.G * group->Color.G,
					tint.B * group->Color.B,
				};
				// Group transparency belongs to the isolated layer, after descendants
				// have blended with each other. Folding it into every command makes two
				// overlapping children too dark, so adapters consume BeginGroup and
				// EndGroup instead of receiving a weakened primitive alpha here.
			}

			(void)ResolveAuthoredStyle(store, instance, collector, request);
			// Adding ResolvedStyle can move this entity to a new archetype. Reacquire
			// the geometry row before passing it to paint or child traversal because
			// pointers into the previous archetype are no longer valid.
			resolved = store.Get<Resolved>(instance);
			if (resolved == nullptr) {
				return;
			}
			Resolved facetResolved = *resolved;
			if (virtualClip != nullptr) {
				facetResolved.AbsolutePosition.X += virtualOffsetX;
				facetResolved.AbsolutePosition.Y += virtualOffsetY;
				facetResolved.Clip = *virtualClip;
				if (virtualRootSize.X > 0.0f) facetResolved.AbsoluteSize.X = virtualRootSize.X;
				if (virtualRootSize.Y > 0.0f) facetResolved.AbsoluteSize.Y = virtualRootSize.Y;
			}
			const Rect visualBounds{
				facetResolved.AbsolutePosition, facetResolved.AbsolutePosition + facetResolved.AbsoluteSize
			};
			const auto beginOperation = [&](DrawOperationKind kind, float radius, float transparency) {
				out.Operations.push_back(
					{kind,
					 instance,
					 collector,
					 out.Commands.size(),
					 visualBounds,
					 facetResolved.Clip,
					 radius,
					 transparency}
				);
			};
			const auto endOperation = [&](DrawOperationKind kind) {
				out.Operations.push_back(
					{kind, instance, collector, out.Commands.size(), visualBounds, facetResolved.Clip}
				);
			};
			// A node or group a drag is moving: everything it emits, its
			// children and overlay included, is shifted by the drag at the end.
			const bool dragged = ActiveNodeCanvas != nullptr && ActiveNodeCanvas->Moving.contains(instance);
			const size_t draggedCommands = out.Commands.size();
			const size_t draggedGradients = out.Gradients.size();
			bool masks = false;
			store.EachChild(instance, [&](Entity child) {
				const Mask *mask = store.Get<Mask>(child);
				if (mask == nullptr || !mask->Enabled || masks) return;
				const float extent = std::min(facetResolved.AbsoluteSize.X, facetResolved.AbsoluteSize.Y);
				const float radius = std::clamp(
					mask->Radius.Scale * extent + mask->Radius.Offset * facetResolved.Scale,
					0.0f,
					extent * 0.5f
				);
				if (maskDepth < 8) {
					beginOperation(DrawOperationKind::BeginMask, radius, 0.0f);
					masks = true;
				} else {
					ENGINE_WARN_EVERY(
						5.0, "gui mask nesting exceeds 8 at entity {}; mask was refused", instance.Id
					);
				}
			});
			const Group *group = store.Get<Group>(instance);
			const bool isolatesGroup = group != nullptr && group->Transparency > 0.0f;
			if (isolatesGroup)
				beginOperation(
					DrawOperationKind::BeginGroup, 0.0f, std::clamp(group->Transparency, 0.0f, 1.0f)
				);
			if (ActiveNodeCanvas != nullptr && store.Get<NodeCanvasNode>(instance) != nullptr) {
				detail::EmitNodeCanvasNodeBackdrop(
					store,
					ActiveNodeCanvas->Selected,
					instance,
					collector,
					facetResolved,
					ActiveNodeCanvas->Zoom,
					out
				);
			}
			const size_t ownCommands = out.Commands.size();
			const size_t outlines = Emit(
				store,
				instance,
				collector,
				facetResolved,
				request,
				tint,
				opacity,
				out,
				virtualCollection,
				virtualKey,
				virtualIndex
			);

			// A mask cuts at the element's edge, where its outlines begin, so they
			// are held back and drawn once it has ended. Inside an isolated group
			// they stay, or the group's opacity would miss them.
			std::vector<DrawCommand> heldOutlines;
			if (masks && !isolatesGroup && outlines > 0) {
				const auto first = out.Commands.end() - static_cast<std::ptrdiff_t>(outlines);
				heldOutlines.assign(
					std::make_move_iterator(first), std::make_move_iterator(out.Commands.end())
				);
				out.Commands.erase(first, out.Commands.end());
			}
			// The group's target is as large as what it draws, and its outlines
			// reach past its bounds.
			if (isolatesGroup) {
				Rect &target = out.Operations.back().Bounds;
				for (size_t index = ownCommands; index < out.Commands.size(); index++) {
					Rect painted;
					if (out.Commands[index].Kind != DrawKind::Outline ||
						!VisualBounds(out.Commands[index], painted) || painted.Empty()) {
						continue;
					}
					target.Min =
						Vector2{std::min(target.Min.X, painted.Min.X), std::min(target.Min.Y, painted.Min.Y)};
					target.Max =
						Vector2{std::max(target.Max.X, painted.Max.X), std::max(target.Max.Y, painted.Max.Y)};
				}
			}
			detail::NodeCanvasViewport nodeCanvasView;
			const NodeCanvas *nodeCanvas = store.Get<NodeCanvas>(instance);
			const bool transformsNodeCanvasContent =
				nodeCanvas != nullptr && detail::NodeCanvasViewportOf(*nodeCanvas, *resolved, nodeCanvasView);
			size_t nodeCanvasCommandStart = out.Commands.size();
			size_t nodeCanvasGradientStart = out.Gradients.size();
			// The canvas's selection and zoom, for the nodes walked below it.
			std::optional<NodeCanvasScope> canvasScope;
			std::optional<detail::NodeCanvasIndex> canvasIndex;
			const NodeCanvasScope *outerScope = ActiveNodeCanvas;
			if (transformsNodeCanvasContent) {
				detail::EmitNodeCanvasGrid(
					*nodeCanvas,
					store.Get<NodeCanvasStyle>(instance),
					nodeCanvasView,
					instance,
					collector,
					store.Get<SpatialCanvas>(collector) != nullptr,
					out
				);
				nodeCanvasCommandStart = out.Commands.size();
				nodeCanvasGradientStart = out.Gradients.size();
				canvasScope.emplace();
				canvasScope->Zoom = nodeCanvasView.Zoom;
				for (const Entity chosen : request.NodeSelection) {
					if (store.IsDescendantOf(chosen, instance)) {
						canvasScope->Selected.insert(chosen);
					}
				}
				if (request.Drag.Canvas == instance) {
					canvasScope->Moving.insert(request.Drag.Moving.begin(), request.Drag.Moving.end());
					canvasScope->Offset = request.Drag.Offset;
				}
				canvasIndex.emplace(store, instance);
				detail::EmitNodeCanvasLinks(
					store,
					request,
					instance,
					*canvasIndex,
					collector,
					nodeCanvasView,
					canvasScope->Moving,
					canvasScope->Offset,
					tint,
					opacity,
					canvasScope->Linked,
					detail::NodeCanvasLinkPass::Wires,
					out
				);
				ActiveNodeCanvas = &*canvasScope;
			}

			if (ActiveNodeCanvas != nullptr && store.Get<NodeCanvasGroup>(instance) != nullptr) {
				detail::EmitNodeCanvasGroupTitle(
					store, request, instance, collector, *resolved, ActiveNodeCanvas->Zoom, out
				);
			}

			// A node's own chrome goes over its body and under its children; a
			// port's ring and label go over its dot.
			const bool canvasNode =
				ActiveNodeCanvas != nullptr && store.Get<NodeCanvasNode>(instance) != nullptr;
			if (canvasNode) {
				detail::EmitNodeCanvasNodeChrome(
					store, request, instance, collector, facetResolved, ActiveNodeCanvas->Zoom, out
				);
			}
			if (ActiveNodeCanvas != nullptr && store.Get<NodeCanvasPort>(instance) != nullptr) {
				detail::EmitNodeCanvasPortChrome(
					store,
					request,
					ActiveNodeCanvas->Linked,
					instance,
					collector,
					facetResolved,
					ActiveNodeCanvas->Zoom,
					out
				);
			}
			const NodeCanvasNodeStyle *nodeStyle =
				canvasNode ? store.Get<NodeCanvasNodeStyle>(instance) : nullptr;
			const bool collapsedNode = nodeStyle != nullptr && nodeStyle->Collapsed;

			// Zoomed out past reading, a node is its own rectangle and overlay:
			// its labels and ports are too small to see or press, and skipping
			// them is what keeps a whole large graph on screen cheap.
			const bool detailed = ActiveNodeCanvas == nullptr ||
								  store.Get<NodeCanvasNode>(instance) == nullptr ||
								  ActiveNodeCanvas->Zoom >= NODE_DETAIL_ZOOM;

			std::vector<Entity> children;
			store.EachChild(instance, [&](Entity child) {
				if (!detailed) {
					return;
				}
				// Particles live in canvas pixels of their own, so neither a facet
				// drawn once a record nor a zoomed canvas has a place for them.
				if (store.Get<ParticleLayer>(child) != nullptr) {
					if (virtualClip == nullptr && ActiveNodeCanvas == nullptr) children.push_back(child);
					return;
				}
				const Resolved *below = store.Get<Resolved>(child);
				if (below == nullptr || !below->Rendered) {
					return;
				}
				// A collapsed node shows its header and ports, not its widgets.
				if (collapsedNode && store.Get<NodeCanvasWidget>(child) != nullptr) {
					return;
				}
				// A node wholly off the canvas is not walked at all, which is what
				// keeps a large graph's compile proportional to what is on screen.
				// The margin keeps its ports and status line.
				if (transformsNodeCanvasContent && store.Get<NodeCanvasNode>(child) != nullptr) {
					const Vector2 at =
						below->AbsolutePosition +
						(canvasScope->Moving.contains(child) ? canvasScope->Offset : Vector2{});
					if (!detail::NodeCanvasShows(
							nodeCanvasView,
							Rect{at - Vector2{24.0f, 24.0f}, at + below->AbsoluteSize + Vector2{24.0f, 32.0f}}
						)) {
						return;
					}
				}
				children.push_back(child);
			});

			// Stable, so siblings sharing a `ZIndex` keep insertion order -
			// which is Roblox's tiebreak and the only one that does not make
			// two overlapping panels swap between frames. A selected node then
			// paints over the unselected siblings at its `ZIndex`, so the node a
			// person picked up is the one they see and the one a press finds.
			const NodeCanvasScope *siblingScope =
				ActiveNodeCanvas != nullptr && !ActiveNodeCanvas->Selected.empty() ? ActiveNodeCanvas
																				   : nullptr;
			std::stable_sort(children.begin(), children.end(), [&](Entity left, Entity right) {
				const int32_t za = PaintOrder(store, left);
				const int32_t zb = PaintOrder(store, right);
				if (za != zb || siblingScope == nullptr) {
					return za < zb;
				}
				return !siblingScope->Selected.contains(left) && siblingScope->Selected.contains(right);
			});

			for (const Entity child : children) {
				if (store.Get<ParticleLayer>(child) != nullptr) {
					const Rect inside{
						facetResolved.AbsolutePosition,
						facetResolved.AbsolutePosition + facetResolved.AbsoluteSize
					};
					const bool clips = store.Get<Element>(instance)->ClipsDescendants;
					EmitParticleLayer(
						store,
						child,
						instance,
						collector,
						facetResolved,
						clips ? facetResolved.Clip.Intersection(inside) : facetResolved.Clip,
						tint,
						opacity,
						out
					);
					continue;
				}
				Rect childVirtualClip;
				const Rect *childClip = virtualClip;
				if (virtualClip != nullptr && store.Get<Element>(instance)->ClipsDescendants) {
					childVirtualClip = virtualClip->Intersection(
						Rect{
							facetResolved.AbsolutePosition,
							facetResolved.AbsolutePosition + facetResolved.AbsoluteSize
						}
					);
					childClip = &childVirtualClip;
				}
				Walk(
					store,
					child,
					collector,
					request,
					depth + 1,
					tint,
					opacity,
					out,
					virtualCollection,
					virtualKey,
					virtualIndex,
					virtualOffsetX,
					virtualOffsetY,
					childClip,
					Vector2::Zero,
					static_cast<uint8_t>(maskDepth + (masks ? 1 : 0))
				);
			}

			// A collection's template is an authored child of the modifier, so it
			// is deliberately absent from the ordinary entity walk above. Expand
			// only records in the resident page and visible range. Facets reuse the
			// template's resolved subtree and never create ECS rows.
			if (const Scrolling *scrolling = store.Get<Scrolling>(instance); scrolling != nullptr) {
				Entity collectionOn = ecs::NULL_ENTITY;
				Entity templateRoot = ecs::NULL_ENTITY;
				const VirtualCollection *collection = nullptr;
				store.EachChild(instance, [&](Entity child) {
					if (collection == nullptr) {
						collection = store.Get<VirtualCollection>(child);
						collectionOn = collection != nullptr ? child : ecs::NULL_ENTITY;
					}
				});
				if (collection != nullptr && collection->FixedExtent > 0.0f &&
					ValidateVirtualCollection(*collection)) {
					store.EachChild(collectionOn, [&](Entity child) {
						if (templateRoot == ecs::NULL_ENTITY && store.Get<Element>(child) != nullptr) {
							templateRoot = child;
						}
					});
					const ScrollState *state = store.Get<ScrollState>(instance);
					if (templateRoot != ecs::NULL_ENTITY && state != nullptr) {
						const float viewportTop = std::max(scrolling->CanvasPosition.Y, 0.0f);
						const float viewportBottom = viewportTop + state->WindowSize.Y;
						uint32_t first = UINT32_MAX;
						uint32_t last = 0;
						float recordTop = VirtualExtentBefore(*collection, collection->Page.First);
						for (size_t pageIndex = 0; pageIndex < collection->Page.Records.size(); pageIndex++) {
							const VirtualRecord &record = collection->Page.Records[pageIndex];
							const uint32_t index = collection->Page.First + static_cast<uint32_t>(pageIndex);
							const float recordBottom = collection->LayoutPolicy == VirtualLayoutPolicy::Grid
														   ? recordTop + collection->GridCellStride.Y
														   : recordTop + VirtualExtentOf(*collection, record);
							if (recordBottom > viewportTop && recordTop < viewportBottom) {
								first = std::min(first, index);
								last = index + 1;
							}
							if (collection->LayoutPolicy != VirtualLayoutPolicy::Grid ||
								index % collection->GridColumns == collection->GridColumns - 1) {
								recordTop = recordBottom;
							}
						}
						const uint32_t lower =
							first == UINT32_MAX
								? UINT32_MAX
								: (first > collection->Overscan ? first - collection->Overscan : 0);
						const uint64_t upper = first == UINT32_MAX
												   ? 0
												   : std::min<uint64_t>(
														 collection->ItemCount,
														 static_cast<uint64_t>(last) + collection->Overscan
													 );
						for (uint32_t index = collection->Page.First;
							 index < collection->Page.First + collection->Page.Records.size() &&
							 index < upper;
							 index++) {
							const VirtualRecord *record = VirtualRecordAt(*collection, index);
							if (record == nullptr) continue;
							if (index < lower) continue;
							const Vector2 offset = VirtualCellPosition(*collection, index);
							const Rect viewportClip = resolved->Clip.Intersection(
								Rect{
									resolved->AbsolutePosition,
									resolved->AbsolutePosition + resolved->AbsoluteSize
								}
							);
							Walk(
								store,
								templateRoot,
								collector,
								request,
								depth + 1,
								tint,
								opacity,
								out,
								collectionOn,
								record->Key,
								index,
								offset.X,
								offset.Y,
								&viewportClip,
								collection->LayoutPolicy == VirtualLayoutPolicy::Grid
									? collection->GridCellStride
									: Vector2{0.0f, VirtualExtentOf(*collection, *record)},
								maskDepth
							);
						}
					}
				}
			}

			// A node's overlay goes over its own children: the outlines, the
			// progress bar and the status line belong to the node, not under it.
			if (ActiveNodeCanvas != nullptr && store.Get<NodeCanvasNode>(instance) != nullptr) {
				detail::EmitNodeCanvasNodeOverlay(
					store,
					request,
					ActiveNodeCanvas->Selected,
					instance,
					collector,
					*resolved,
					ActiveNodeCanvas->Zoom,
					out
				);
			}

			if (dragged) {
				const Vector2 offset = ActiveNodeCanvas->Offset;
				// Clips move too: inside a canvas every clip is in its space.
				for (size_t index = draggedCommands; index < out.Commands.size(); index++) {
					DrawCommand &command = out.Commands[index];
					command.Bounds = Rect{command.Bounds.Min + offset, command.Bounds.Max + offset};
					command.Clip = Rect{command.Clip.Min + offset, command.Clip.Max + offset};
				}
				for (DrawCommand &command : heldOutlines) {
					command.Bounds = Rect{command.Bounds.Min + offset, command.Bounds.Max + offset};
					command.Clip = Rect{command.Clip.Min + offset, command.Clip.Max + offset};
				}
				for (size_t index = draggedGradients; index < out.Gradients.size(); index++) {
					out.Gradients[index].Origin = out.Gradients[index].Origin + offset;
				}
			}

			// Scrollbars belong over the scrolled children. Emitting them after
			// the subtree keeps that paint order without a renderer special case.
			EmitScrollbars(store, instance, collector, *resolved, tint, opacity, out);
			if (transformsNodeCanvasContent) {
				// Wire tags, waypoints and `+` buttons sit over the nodes, so a
				// tag near a port is not hidden by the node it runs into.
				std::unordered_set<Entity> furnished;
				detail::EmitNodeCanvasLinks(
					store,
					request,
					instance,
					*canvasIndex,
					collector,
					nodeCanvasView,
					canvasScope->Moving,
					canvasScope->Offset,
					tint,
					opacity,
					furnished,
					detail::NodeCanvasLinkPass::Furniture,
					out
				);
				detail::EmitNodeCanvasPullOverlay(store, request, instance, collector, nodeCanvasView, out);
				detail::TransformNodeCanvasContent(
					out, nodeCanvasCommandStart, nodeCanvasGradientStart, nodeCanvasView
				);
				ActiveNodeCanvas = outerScope;
			}
			if (isolatesGroup) endOperation(DrawOperationKind::EndGroup);
			if (masks) endOperation(DrawOperationKind::EndMask);
			std::move(heldOutlines.begin(), heldOutlines.end(), std::back_inserter(out.Commands));
		}

		// Everything under a collector, in paint order.
		void WalkCollector(Store &store, Entity collector, const CompileRequest &request, DrawList &out) {
			const ClassId object = Classes().Object;
			std::vector<Entity> roots;
			store.EachChild(collector, [&](Entity child) {
				if (store.IsA(child, object) || store.Get<ParticleLayer>(child) != nullptr) {
					roots.push_back(child);
				}
			});
			std::stable_sort(roots.begin(), roots.end(), [&](Entity left, Entity right) {
				return PaintOrder(store, left) < PaintOrder(store, right);
			});

			for (const Entity root : roots) {
				if (store.Get<ParticleLayer>(root) != nullptr) {
					const Resolved canvas = *store.Get<Resolved>(collector);
					EmitParticleLayer(
						store,
						root,
						collector,
						collector,
						canvas,
						canvas.Clip,
						Color3{1.0f, 1.0f, 1.0f},
						1.0f,
						out
					);
					continue;
				}
				Walk(store, root, collector, request, 1, Color3{1.0f, 1.0f, 1.0f}, 1.0f, out);
			}
		}

		uint64_t FoldRequest(Store &store, const CompileRequest &request, Entity collector) {
			uint64_t stamp = Fold(0, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&store)));
			stamp = Fold(stamp, collector);
			stamp = Fold(stamp, request.Display.Width);
			stamp = Fold(stamp, request.Display.Height);
			stamp = Fold(stamp, request.Display.FramebufferScale);
			stamp = Fold(stamp, request.Display.DevicePixelRatio);
			stamp = Fold(stamp, request.Display.Orientation);
			stamp = Fold(stamp, request.Display.SafeArea.Left);
			stamp = Fold(stamp, request.Display.SafeArea.Top);
			stamp = Fold(stamp, request.Display.SafeArea.Right);
			stamp = Fold(stamp, request.Display.SafeArea.Bottom);
			stamp = Fold(stamp, request.Display.Occluded.Left);
			stamp = Fold(stamp, request.Display.Occluded.Top);
			stamp = Fold(stamp, request.Display.Occluded.Right);
			stamp = Fold(stamp, request.Display.Occluded.Bottom);
			stamp = Fold(stamp, request.Display.TextScale);
			stamp = Fold(stamp, request.Display.InterfaceScale);
			stamp = Fold(stamp, request.Display.TopInset);
			stamp = Fold(stamp, request.Locale);
			stamp = Fold(stamp, request.StudioMissingLocalizationMarker);
			stamp = Fold(
				stamp, request.Catalogue != nullptr ? request.Catalogue->Revision() : static_cast<uint64_t>(0)
			);
			stamp = Fold(stamp, request.Fonts != nullptr ? request.Fonts->Signature() : uint64_t{0});
			const auto localInteraction = [&](Entity target) {
				if (SourceRow(store, target)) return ecs::NULL_ENTITY;
				if (collector == ecs::NULL_ENTITY || target == collector ||
					(target != ecs::NULL_ENTITY && store.IsDescendantOf(target, collector))) {
					return target;
				}
				return ecs::NULL_ENTITY;
			};
			stamp = Fold(stamp, localInteraction(request.Hovered));
			stamp = Fold(stamp, localInteraction(request.Pressed));
			stamp = Fold(stamp, localInteraction(request.Wire.Canvas));
			stamp = Fold(stamp, request.Wire.From);
			stamp = Fold(stamp, request.Wire.To);
			stamp = Fold(stamp, request.Wire.PulledFromOutput);
			stamp = Fold(stamp, request.Wire.OverPort);
			stamp = Fold(stamp, request.Wire.Accepts);
			stamp = Fold(stamp, request.Wire.Target);
			stamp = Fold(stamp, request.Wire.Reason);
			stamp = Fold(stamp, static_cast<uint64_t>(request.Wire.Compatible.size()));
			for (const Entity port : request.Wire.Compatible) {
				stamp = Fold(stamp, port);
			}
			stamp = Fold(stamp, localInteraction(request.Menu.Canvas));
			stamp = Fold(stamp, request.Menu.Widget);
			stamp = Fold(stamp, request.Menu.Hovered);
			stamp = Fold(stamp, localInteraction(request.Drag.Canvas));
			stamp = Fold(stamp, request.Drag.Offset);
			stamp = Fold(stamp, request.Drag.Boxing);
			stamp = Fold(stamp, request.Drag.Box.Min);
			stamp = Fold(stamp, request.Drag.Box.Max);
			stamp = Fold(stamp, static_cast<uint64_t>(request.Drag.Moving.size()));
			for (const Entity moving : request.Drag.Moving) {
				stamp = Fold(stamp, moving);
			}
			stamp = Fold(stamp, static_cast<uint64_t>(request.NodeSelection.size()));
			for (const Entity node : request.NodeSelection) {
				stamp = Fold(stamp, localInteraction(node));
			}
			stamp = Fold(stamp, request.Viewer);
			stamp = Fold(stamp, request.ScreenGuis);
			stamp = Fold(stamp, request.PluginOverlays);
			return stamp;
		}

		// One step of `ScanSignatures`: a query and what it folds. A step sets
		// `CollectorStamps::Met` for every row it is handed.
		struct ScanPass {
			void (*Scan)(CollectorStamps &);
			// A number that repeats only while no row the step reads was written, or
			// nothing when a row can be written without a trace.
			std::optional<uint64_t> (*Written)(const Store &);
		};

		// `ScanPass::Written` for a step that reads these components.
		template <class... T> std::optional<uint64_t> WrittenOf(const Store &store) {
			if ((store.ComponentMutationEscaped(ecs::Components::Of<T>()) || ...)) return std::nullopt;
			// Every term only grows, so the sum repeats only while each does.
			return (store.ComponentMutationVersion(ecs::Components::Of<T>()) + ...);
		}

		void ScanThemes(CollectorStamps &stamps) {
			Store &store = stamps.Source;
			stamps.Read(ecs::Components::Of<UITheme>());
			store.Each<const ThemeBinding>([&](Entity entity, const ThemeBinding &binding) {
				stamps.Met = true;
				if (SourceRow(store, entity)) return;
				const UITheme *theme =
					store.Alive(binding.Theme) ? store.Get<UITheme>(binding.Theme) : nullptr;
				const uint64_t row = Fold(Fold(stamps.Start, entity), binding.Theme);
				stamps.Add(entity, theme != nullptr ? FoldStyleSet(row, theme->Tokens) : row);
			});
		}

		void ScanNames(CollectorStamps &stamps) {
			Store &store = stamps.Source;
			stamps.Read(ecs::Components::Of<InstanceName>());
			store.Each<const Element, const InstanceName>(
				[&](Entity entity, const Element &, const InstanceName &label) {
					stamps.Met = true;
					if (SourceRow(store, entity)) return;
					stamps.Add(entity, Fold(Fold(stamps.Start, entity), label.Value));
				}
			);
		}

		// The canvas a host resolved for a collector in the world. Only what layout
		// reads: where it stands, how it is turned and how far off it is are the
		// draw's, and a camera moves them every frame.
		uint64_t FoldCanvas(uint64_t running, Entity entity, const SpatialCanvas &canvas) {
			running = Fold(Fold(running, entity), canvas.Visible);
			// A size in studs is a new fraction of a pixel with every step a camera
			// takes. Within one pixel the draw scales the list it has.
			return canvas.Visible
					   ? Fold(running, Vector2{std::round(canvas.Size.X), std::round(canvas.Size.Y)})
					   : running;
		}

		void ScanCanvases(CollectorStamps &stamps) {
			Store &store = stamps.Source;
			stamps.Read(ecs::Components::Of<SpatialCanvas>());
			store.Each<const SpatialCanvas>([&](Entity entity, const SpatialCanvas &canvas) {
				stamps.Met = true;
				if (SourceRow(store, entity)) return;
				stamps.Add(entity, FoldCanvas(stamps.Start, entity, canvas));
			});
		}

		bool InFlight(const PageMotion &motion) {
			return motion.From != motion.To;
		}
		bool InFlight(const ScrollMotion &motion) {
			return motion.Held || motion.ReleasedAt >= 0.0;
		}
		bool InFlight(const PresentationState &state) {
			return state.Moving;
		}

		// Marks the collectors over a row that is still moving.
		template <class T> void ScanMotion(CollectorStamps &stamps) {
			Store &store = stamps.Source;
			stamps.Read(ecs::Components::Of<T>());
			store.Each<const T>([&](Entity entity, const T &motion) {
				stamps.Met = true;
				if (!InFlight(motion) || SourceRow(store, entity)) return;
				stamps.Owners(entity, [&](size_t index) { stamps.Moving[index] = 1; });
			});
		}

		template <class T> void ScanRows(CollectorStamps &stamps) {
			stamps.Rows<T>();
		}

		// The steps with what they read. `Hierarchy` and `PlayerGuiSource` are in each,
		// since `SourceRow` asks both which rows are hidden.
		template <class T> constexpr ScanPass ROWS{ScanRows<T>, WrittenOf<T, Hierarchy, PlayerGuiSource>};
		template <class T> constexpr ScanPass MOTION{ScanMotion<T>, WrittenOf<T, Hierarchy, PlayerGuiSource>};

		// Every pass, in fold order. `ScanCanvases` comes after them, see `ScanSignatures`.
		constexpr ScanPass SCAN_PASSES[] = {
			{ScanThemes, WrittenOf<ThemeBinding, UITheme, Hierarchy, PlayerGuiSource>},
			{ScanNames, WrittenOf<Element, InstanceName, Hierarchy, PlayerGuiSource>},
			ROWS<Element>,
			ROWS<Background>,
			ROWS<Label>,
			ROWS<LabelPresentation>,
			ROWS<LabelShaping>,
			ROWS<LabelLocalizationArguments>,
			ROWS<LocalizationScope>,
			ROWS<StyleClass>,
			ROWS<UIStyle>,
			ROWS<ThemeBinding>,
			ROWS<Picture>,
			ROWS<VideoSource>,
			ROWS<Button>,
			ROWS<Scrolling>,
			ROWS<NodeCanvas>,
			ROWS<NodeCanvasNode>,
			ROWS<NodeCanvasNodeStatus>,
			ROWS<NodeCanvasGroup>,
			ROWS<NodeCanvasPort>,
			ROWS<NodeCanvasLink>,
			ROWS<NodeCanvasStyle>,
			ROWS<NodeCanvasNodeStyle>,
			ROWS<NodeCanvasPortStyle>,
			ROWS<NodeCanvasLinkStyle>,
			ROWS<NodeCanvasWaypoint>,
			ROWS<NodeCanvasWidget>,
			ROWS<Entry>,
			ROWS<BindingOutput>,
			ROWS<VirtualCollection>,
			ROWS<Layer>,
			ROWS<Surface>,
			ROWS<Billboard>,
			ROWS<Group>,
			ROWS<Mask>,
			ROWS<Viewport>,
			ROWS<Padding>,
			ROWS<ListLayout>,
			ROWS<GridLayout>,
			ROWS<TableLayout>,
			ROWS<PageLayout>,
			ROWS<PageMotion>,
			ROWS<ScrollMotion>,
			ROWS<AnimationPlayback>,
			ROWS<PresentationState>,
			ROWS<DragDetector>,
			ROWS<AspectRatio>,
			ROWS<SizeLimits>,
			ROWS<TextSizeLimits>,
			ROWS<Corner>,
			ROWS<Stroke>,
			ROWS<ParticleLayer>,
			ROWS<Scale>,
			ROWS<ElementModifiers>,
			ROWS<FlexItem>,
			ROWS<Gradient>,
			ROWS<Selection>,
			ROWS<GuiServiceState>,
			ROWS<TextCompositionState>,
			MOTION<PageMotion>,
			MOTION<ScrollMotion>,
			MOTION<PresentationState>,
		};
		static_assert(std::size(SCAN_PASSES) <= UINT8_MAX);

		// Finishes stamps whose `Rest` is known with the canvases of the world.
		//
		// **Apart from the other passes, because a camera that flies changes only
		// these**: every sign it nears is a few pixels larger. Then the rest need not
		// be read again.
		void AddCanvases(CollectorStamps &stamps) {
			std::ranges::fill(stamps.Values, uint64_t{0});
			ScanCanvases(stamps);
			stamps.Share();
			stamps.FirstCanvases = stamps.Values[0];
			for (size_t index = 0; index < stamps.Collectors.size(); index++)
				stamps.Values[index] = Fold(stamps.Rest[index], stamps.Values[index]);
		}

		// What each collector would paint, folded to one number apiece. `moving`
		// says whether anything under the collector is mid-animation, in which
		// case the clock is part of the number.
		//
		// The whole world's stamp takes the sum of a pass as it was when nothing the
		// pass reads was written since. A place with thousands of labels read each of
		// them every frame to learn that none had changed.
		//
		// A scan of the collectors does the same with a sum for each of them: a clock
		// that ticks in one label has the labels read again and no other family.
		//
		// @param plan Which passes can meet a row, kept by the caller between
		//             scans and refreshed here when the store's rows moved.
		// @param kept The sums of the last scan of collectors, for a scan of several.
		void ScanSignatures(
			CollectorStamps &stamps,
			const CompileRequest &request,
			detail::SignaturePlan &plan,
			Compiled::WorkCounters &work,
			detail::CollectorSums *kept = nullptr
		) {
			Store &store = stamps.Source;
			for (size_t index = 0; index < stamps.Collectors.size(); index++) {
				stamps.Values[index] = FoldRequest(store, request, stamps.Collectors[index]);
			}

			const auto mark = [&](ecs::ComponentId component) {
				if (stamps.Marks != nullptr) stamps.Marks->push_back({component, stamps.Values[0]});
			};
			mark({});

			if (plan.Store != store.Identity()) plan.Sums.clear();
			plan.Sums.resize(std::size(SCAN_PASSES));
			if (kept != nullptr) {
				// Whose a row is hangs on `Hierarchy`, which each step names, and on these.
				if (kept->Store != store.Identity() ||
					!std::ranges::equal(kept->Collectors, stamps.Collectors)) {
					kept->Steps.clear();
					kept->Store = store.Identity();
					kept->Collectors.assign(stamps.Collectors.begin(), stamps.Collectors.end());
				}
				kept->Steps.resize(std::size(SCAN_PASSES));
			}
			const auto scanCollectors =
				[&](const ScanPass &step, detail::CollectorSum &sum, uint64_t written) {
					if (!sum.Known || sum.Written != written) {
						sum.Known = false;
						sum.Sums.assign(stamps.Values.size(), 0);
						sum.Moving.assign(stamps.Moving.size(), 0);
						std::swap(sum.Sums, stamps.Values);
						std::swap(sum.Moving, stamps.Moving);
						step.Scan(stamps);
						std::swap(sum.Sums, stamps.Values);
						std::swap(sum.Moving, stamps.Moving);
						work.SignaturePasses++;
						sum.Written = written;
						sum.Known = true;
					}
					for (size_t index = 0; index < stamps.Values.size(); index++) {
						stamps.Values[index] += sum.Sums[index];
						stamps.Moving[index] |= sum.Moving[index];
					}
					// Not known here, and a step named for nothing costs one question.
					stamps.Met = true;
				};
			const auto scan = [&](size_t pass) {
				const ScanPass &step = SCAN_PASSES[pass];
				const std::optional<uint64_t> written =
					stamps.OfTheWorld() || kept != nullptr ? step.Written(store) : std::nullopt;
				if (written && kept != nullptr) {
					scanCollectors(step, kept->Steps[pass], *written);
					return;
				}
				if (!written) {
					step.Scan(stamps);
					work.SignaturePasses++;
					return;
				}
				detail::SignatureSum &held = plan.Sums[pass];
				if (!held.Known || held.Written != *written) {
					const uint64_t value = std::exchange(stamps.Values[0], 0);
					const uint8_t moving = std::exchange(stamps.Moving[0], 0);
					const bool met = std::exchange(stamps.Met, false);
					step.Scan(stamps);
					work.SignaturePasses++;
					held = {
						*written, stamps.Values[0], stamps.Reading, stamps.Met, stamps.Moving[0] != 0, true
					};
					stamps.Values[0] = value;
					stamps.Moving[0] = moving;
					stamps.Met = met;
				}
				stamps.Values[0] += held.Sum;
				stamps.Moving[0] |= static_cast<uint8_t>(held.Moving);
				stamps.Met |= held.Met;
				stamps.Reading = held.Component;
			};

			// Most families have no row in most worlds, and asking the store about
			// each is most of what an unchanged frame would spend here. A family
			// gains its first row only by a row moving, which `LayoutRevision`
			// counts.
			if (plan.Known && plan.Store == store.Identity() && plan.Layout == store.LayoutRevision()) {
				for (const uint8_t pass : plan.Passes) {
					scan(pass);
					mark(stamps.Reading);
				}
			} else {
				plan.Passes.clear();
				for (size_t pass = 0; pass < std::size(SCAN_PASSES); pass++) {
					stamps.Met = false;
					scan(pass);
					if (!stamps.Met) continue;
					plan.Passes.push_back(static_cast<uint8_t>(pass));
					mark(stamps.Reading);
				}
				plan.Store = store.Identity();
				plan.Layout = store.LayoutRevision();
				plan.Known = true;
				work.SignaturePlans++;
			}

			stamps.Share();
			for (size_t index = 0; index < stamps.Collectors.size(); index++) {
				if (stamps.Moving[index] != 0) {
					stamps.Values[index] = Fold(stamps.Values[index], static_cast<float>(request.Seconds));
				}
			}
			stamps.Rest.assign(
				stamps.Values.begin(),
				stamps.Values.begin() + static_cast<std::ptrdiff_t>(stamps.Collectors.size())
			);
			AddCanvases(stamps);
			mark(stamps.Reading);
		}

		// The two halves of one signature.
		struct SignatureHalves {
			uint64_t Rest = 0;
			uint64_t Canvases = 0;
		};

		// One collector, or the whole world for a null one.
		uint64_t ScanSignature(
			Store &store,
			const CompileRequest &request,
			Entity collector,
			bool &moving,
			detail::SignaturePlan &plan,
			Compiled::WorkCounters &work,
			std::vector<detail::SignatureMark> *marks = nullptr,
			SignatureHalves *halves = nullptr
		) {
			ENGINE_PROFILE_CAT("gui signature", engine::core::ProfileCategory::Interface);
			CollectorStamps stamps(store, std::span<const Entity>(&collector, 1));
			stamps.Marks = marks;
			ScanSignatures(stamps, request, plan, work);
			moving = stamps.Moving[0] != 0;
			if (halves != nullptr) *halves = {stamps.Rest[0], stamps.FirstCanvases};
			return stamps.Values[0];
		}

		// Names the first family of rows whose stamp left the last one. Every
		// later stamp has the earlier ones in it, so only the first is a cause.
		// The names are as many as there are components.
		core::Name
		CauseOf(std::span<const detail::SignatureMark> last, std::span<const detail::SignatureMark> now) {
			if (last.empty()) return core::Name("gui built first");
			for (size_t index = 0; index < now.size(); index++) {
				if (index < last.size() && last[index].Component == now[index].Component &&
					last[index].Value == now[index].Value) {
					continue;
				}
				if (!now[index].Component.IsValid()) return core::Name("gui rebuilt by the view");
				return core::Name(
					"gui rebuilt by " +
					std::string(ecs::Components::Describe(now[index].Component).Name.Text())
				);
			}
			// The rows repeat, so a family went away or something is moving.
			return core::Name(now.size() < last.size() ? "gui rebuilt by removal" : "gui rebuilt by motion");
		}

		// Only a container that sorts by name reads the names of what it holds.
		uint64_t SumLayoutNames(Store &store) {
			uint64_t names = 0;
			const auto add = [&](Entity container) {
				if (container == ecs::NULL_ENTITY || SourceRow(store, container)) return;
				store.EachChild(container, [&](Entity child) {
					if (store.Has<Element>(child))
						names += RowTerm(Fold(Fold(uint64_t{0}, child), store.InstanceNameOf(child)));
				});
			};
			const auto child = [&](Entity layout, const auto &order) {
				if (order.Order == SortOrder::Name) add(store.ParentOf(layout));
			};
			store.Each<const ListLayout>(child);
			store.Each<const GridLayout>(child);
			store.Each<const TableLayout>(child);
			store.Each<const PageLayout>(child);
			store.Each<const ElementModifiers>([&](Entity element, const ElementModifiers &own) {
				const SortOrder order = own.Arrange == ArrangeMode::Grid ? own.Grid.Order : own.List.Order;
				if (own.Arrange != ArrangeMode::None && order == SortOrder::Name) add(element);
			});
			return names;
		}

		// One step of `ScanLayoutSignature`: what its rows add up to, and `ScanPass::Written`.
		struct LayoutStep {
			uint64_t (*Sum)(Store &);
			std::optional<uint64_t> (*Written)(const Store &);
		};
		template <class T>
		constexpr LayoutStep LAYOUT_ROWS{SumRows<T>, WrittenOf<T, Hierarchy, PlayerGuiSource>};
		template <class T>
		constexpr LayoutStep LAYOUT_PARTS{SumLayoutRows<T>, WrittenOf<T, Hierarchy, PlayerGuiSource>};

		constexpr LayoutStep LAYOUT_STEPS[] = {
			{SumLayoutNames,
			 WrittenOf<
				 Element,
				 InstanceName,
				 ListLayout,
				 GridLayout,
				 TableLayout,
				 PageLayout,
				 ElementModifiers,
				 Hierarchy,
				 PlayerGuiSource>},
			LAYOUT_PARTS<Element>,
			LAYOUT_PARTS<Label>,
			LAYOUT_ROWS<LabelPresentation>,
			LAYOUT_ROWS<LabelShaping>,
			LAYOUT_ROWS<LabelLocalizationArguments>,
			LAYOUT_ROWS<LocalizationScope>,
			LAYOUT_ROWS<BindingOutput>,
			LAYOUT_ROWS<TextCompositionState>,
			LAYOUT_ROWS<Scrolling>,
			LAYOUT_ROWS<VirtualCollection>,
			{SumLayoutAnchors, WrittenOf<VirtualAnchorState, Hierarchy, PlayerGuiSource>},
			LAYOUT_ROWS<Layer>,
			LAYOUT_ROWS<Surface>,
			LAYOUT_ROWS<Billboard>,
			LAYOUT_ROWS<Padding>,
			LAYOUT_ROWS<ListLayout>,
			LAYOUT_ROWS<GridLayout>,
			LAYOUT_ROWS<TableLayout>,
			LAYOUT_ROWS<PageLayout>,
			LAYOUT_ROWS<PageMotion>,
			LAYOUT_ROWS<ScrollMotion>,
			LAYOUT_PARTS<PresentationState>,
			LAYOUT_ROWS<AspectRatio>,
			LAYOUT_ROWS<SizeLimits>,
			LAYOUT_ROWS<TextSizeLimits>,
			LAYOUT_ROWS<Scale>,
			LAYOUT_PARTS<ElementModifiers>,
			LAYOUT_ROWS<FlexItem>,
		};

		// What layout reads of everything but the canvases. A step of it is walked again
		// when a row it reads was written, as in `ScanSignatures`.
		uint64_t ScanLayoutSignature(
			Store &store,
			const CompileRequest &request,
			detail::LayoutSums &kept,
			Compiled::WorkCounters &work
		) {
			ENGINE_PROFILE_CAT("gui layout signature", engine::core::ProfileCategory::Interface);
			uint64_t stamp = Fold(0, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&store)));
			stamp = Fold(stamp, request.Display.Width);
			stamp = Fold(stamp, request.Display.Height);
			stamp = Fold(stamp, request.Display.FramebufferScale);
			stamp = Fold(stamp, request.Display.DevicePixelRatio);
			stamp = Fold(stamp, request.Display.Orientation);
			stamp = Fold(stamp, request.Display.SafeArea.Left);
			stamp = Fold(stamp, request.Display.SafeArea.Top);
			stamp = Fold(stamp, request.Display.SafeArea.Right);
			stamp = Fold(stamp, request.Display.SafeArea.Bottom);
			stamp = Fold(stamp, request.Display.Occluded.Left);
			stamp = Fold(stamp, request.Display.Occluded.Top);
			stamp = Fold(stamp, request.Display.Occluded.Right);
			stamp = Fold(stamp, request.Display.Occluded.Bottom);
			stamp = Fold(stamp, request.Display.TextScale);
			stamp = Fold(stamp, request.Display.InterfaceScale);
			stamp = Fold(stamp, request.Display.TopInset);
			stamp = Fold(stamp, request.Locale);
			stamp = Fold(stamp, request.StudioMissingLocalizationMarker);
			stamp = Fold(stamp, request.PluginOverlays);
			stamp = Fold(stamp, request.Catalogue != nullptr ? request.Catalogue->Revision() : uint64_t{0});
			stamp = Fold(stamp, request.Fonts != nullptr ? request.Fonts->Signature() : uint64_t{0});
			if (kept.Store != store.Identity()) kept.Steps.clear();
			kept.Store = store.Identity();
			kept.Steps.resize(std::size(LAYOUT_STEPS));
			for (size_t index = 0; index < std::size(LAYOUT_STEPS); index++) {
				const LayoutStep &pass = LAYOUT_STEPS[index];
				detail::LayoutSums::Step &step = kept.Steps[index];
				const std::optional<uint64_t> written = pass.Written(store);
				if (!written || !step.Known || step.Written != *written) {
					step = {written.value_or(0), pass.Sum(store), written.has_value()};
					work.LayoutPasses++;
				}
				stamp = Fold(stamp, step.Sum);
			}
			if (LayoutMoving(store)) {
				stamp = Fold(stamp, request.Seconds);
			}
			return stamp;
		}
	}

	// Moves one collector's commands out of the last list, rebasing the indices
	// its operations and gradients are held by.
	void Compiled::KeepCommands(const PaintedCollector &kept, DrawList &from, DrawList &to) {
		const size_t firstCommand = to.Commands.size();
		const size_t firstGradient = to.Gradients.size();
		const auto move =
			[]<class T>(std::vector<T> &source, size_t first, size_t count, std::vector<T> &out) {
				const auto begin = source.begin() + static_cast<std::ptrdiff_t>(first);
				out.insert(
					out.end(),
					std::make_move_iterator(begin),
					std::make_move_iterator(begin + static_cast<std::ptrdiff_t>(count))
				);
			};
		move(from.Commands, kept.FirstCommand, kept.Commands, to.Commands);
		move(from.Gradients, kept.FirstGradient, kept.Gradients, to.Gradients);
		move(from.Operations, kept.FirstOperation, kept.Operations, to.Operations);
		to.Elements += kept.Elements;

		if (firstGradient != kept.FirstGradient) {
			for (size_t index = firstCommand; index < to.Commands.size(); index++) {
				int32_t &gradient = to.Commands[index].Gradient;
				if (gradient >= 0) {
					gradient +=
						static_cast<int32_t>(firstGradient) - static_cast<int32_t>(kept.FirstGradient);
				}
			}
		}
		for (size_t index = to.Operations.size() - kept.Operations; index < to.Operations.size(); index++) {
			to.Operations[index].Command += firstCommand;
			to.Operations[index].Command -= kept.FirstCommand;
		}
	}

	bool Compiled::Rebuild(Store &store, const CompileRequest &request) {
		ENGINE_PROFILE_CAT("gui compile", engine::core::ProfileCategory::Interface);
		const auto commitDamage = [&] {
			ENGINE_PROFILE_CAT("gui damage", engine::core::ProfileCategory::Interface);
			std::vector<DamageBaseline> next;
			std::vector<DamageRegion> regions;
			// With one collector the whole-world stamp already says whether it
			// changed, so a rebuild does not scan every row a second time. A
			// stamp folds more than the collector does, which can only damage
			// more often - the safe direction.
			if (BuildDamage(List, DamagePrevious, next, regions, [&](std::vector<DamageBaseline> &painted) {
					for (size_t index = 0; index < painted.size(); index++) {
						DamageBaseline &region = painted[index];
						const auto at = FindNear(Painted, index, [&](const PaintedCollector &record) {
							return record.Collector == region.Collector;
						});
						region.Signature = at != Painted.end() ? at->Signature : Stamp;
					}
				})) {
				DamagePrevious = std::move(next);
				DamageRegions = std::move(regions);
				DamageReady = true;
			} else {
				// Leave the known-good baseline alone. A retained adapter can repaint
				// the full collector and retry after the malformed list is replaced.
				DamageRegions.clear();
				DamageReady = false;
			}
		};

		Asked++;
		SyncButtonSelection(store);
		// Node canvas rows and widget labels are settled before the signature
		// is read, so a widget value or a new port reaches this very compile.
		detail::ArrangeNodeCanvases(store);
		if (!ValidCompileRequest(request)) {
			// A rejected request must not leave a list built for a different
			// locale or style table visible. Clearing it is bounded and lets the
			// next valid request rebuild from an invalid cache state.
			Fresh = false;
			NoCollectors = true;
			Painted.clear();
			List.Commands.clear();
			List.Operations.clear();
			List.Gradients.clear();
			List.Transforms.clear();
			List.CollectorRanges.clear();
			List.Elements = 0;
			List.CanvasSize = {};
			DamageRegions.clear();
			DamageReady = false;
			DynamicFresh = false;
			return true;
		}

		// Derived passes may write components, so their own writes cannot be the
		// signal that keeps them alive. Compare anchors against the epoch after
		// the last accepted request. Bindings keep their own attribute revisions
		// outside ECS rows, so each configured binding still gets its bounded
		// revision check. Animation samples remain clock driven while attached.
		const bool changedSinceDynamic = !DynamicFresh || DynamicEpoch != store.ChangeVersion();
		if (store.CountMatching<Binding>() != 0) {
			WorkDone.BindingEvaluations++;
			EvaluateBindings(store);
		}
		if (changedSinceDynamic) {
			WorkDone.VirtualAnchorReconciliations++;
			ReconcileVirtualCollectionAnchors(store, ecs::NULL_ENTITY);
		}
		if (store.CountMatching<AnimationPlayback>() != 0) {
			WorkDone.PresentationAdvances++;
			AdvancePresentationAnimations(store, request.Seconds);
		}
		// After the derived passes, so the set reflects the tree the scan reads.
		const SourceRowsScope sourceRows(store);

		// No layer collector means no command can survive source filtering. This
		// is the common scene-only viewport, so do not scan every GUI component
		// family just to rediscover an empty list on every frame.
		if (store.CountMatching<Layer>() == 0) {
			core::Metrics::Count("gui.compile.asked", 1.0);
			if (NoCollectors) {
				DynamicEpoch = store.ChangeVersion();
				DynamicFresh = true;
				return false;
			}

			NoCollectors = true;
			Stamp = 0;
			Fresh = false;
			Painted.clear();
			Built++;
			List.Commands.clear();
			List.Operations.clear();
			List.Gradients.clear();
			List.Transforms.clear();
			List.CollectorRanges.clear();
			List.Elements = 0;
			List.CanvasSize = ScreenPresentationSize(request.Display);
			commitDamage();
			core::Metrics::Count("gui.compile.built.changed", 1.0);
			DynamicEpoch = store.ChangeVersion();
			DynamicFresh = true;
			return true;
		}
		if (NoCollectors) {
			// Zero is a valid signature, so force the first real collector through
			// the compile instead of relying on a sentinel hash value.
			NoCollectors = false;
			Fresh = false;
		}

		// --- the scan, which on almost every frame is all that happens -------
		//
		// A pure read: no writes, no allocation, one linear pass per component
		// over packed columns. What it produces is a number to compare against
		// the last one.

		bool moving = false;
		SignatureHalves halves;
		Marks.clear();
		const uint64_t stamp =
			ScanSignature(store, request, ecs::NULL_ENTITY, moving, Plan, WorkDone, &Marks, &halves);

		core::Metrics::Count("gui.compile.asked", 1.0);

		if (Fresh && stamp == Stamp) {
			detail::ConfirmLayout(store);
			DamageRegions.clear();
			DynamicEpoch = store.ChangeVersion();
			DynamicFresh = true;
			return false;
		}

		Cause = CauseOf(
			Fresh ? std::span<const detail::SignatureMark>(LastMarks)
				  : std::span<const detail::SignatureMark>{},
			Marks
		);
		std::swap(LastMarks, Marks);
		// The bar in the frame graph says what made the interface build again.
		ENGINE_PROFILE_DYNAMIC_STABLE("gui rebuilt", Cause.Text(), engine::core::ProfileCategory::Interface);
		ENGINE_DELTA("gui.interface.build");

		// The camera flew on and nothing else happened, so only canvases are read again.
		const bool onlyCanvases = Fresh && RestKnown && halves.Rest == Rest;
		Rest = halves.Rest;
		RestKnown = true;
		if (!onlyCanvases) LayoutRest = ScanLayoutSignature(store, request, LayoutSteps, WorkDone);
		const uint64_t layoutStamp = Fold(LayoutRest, halves.Canvases);

		// --- the compile, which is what the scan exists to skip ---------------

		// **`moving` is the answer to "why is the GUI rebuilding every frame".**
		// The signature folds `Seconds` only while something is in flight, so a
		// rebuild with `moving` set is an animation and one without it is a real
		// change - and the two are indistinguishable from the outside.
		core::Metrics::Count(moving ? "gui.compile.built.moving" : "gui.compile.built.changed", 1.0);
		ENGINE_TRACE("{}: signature {} -> {}", Cause.Text(), Stamp, stamp);

		// Which collectors have to be built again. A change usually sits in one
		// `ScreenGui` while the others, often the larger part of the interface,
		// read nothing that moved.
		std::vector<PaintedCollector> painted;
		std::vector<Entity> dirty;
		{
			std::vector<Entity> layers;
			store.Each<const Layer>([&](Entity entity, const Layer &) {
				if (!SourceRow(store, entity)) layers.push_back(entity);
			});
			if (layers.size() > 1) {
				ENGINE_PROFILE_CAT("gui collector signatures", engine::core::ProfileCategory::Interface);
				ENGINE_DELTA("gui.collectors.sign");
				CollectorStamps stamps(store, layers, true);
				// A layout can move collectors about in their tables, so each looks for its own.
				for (size_t index = 0; onlyCanvases && index < layers.size(); index++) {
					const auto held = FindNear(Painted, index, [&](const PaintedCollector &record) {
						return record.Collector == layers[index];
					});
					if (held == Painted.end()) break;
					stamps.Rest.push_back(held->Rest);
				}
				if (stamps.Rest.size() == layers.size()) {
					AddCanvases(stamps);
					WorkDone.CanvasRebuilds++;
				} else {
					ScanSignatures(stamps, request, Plan, WorkDone, &CollectorSteps);
				}
				std::vector<uint8_t> changed(layers.size());
				for (size_t index = 0; index < layers.size(); index++) {
					const uint64_t signature = stamps.Values[index];
					painted.push_back(
						{.Collector = layers[index], .Signature = signature, .Rest = stamps.Rest[index]}
					);
					const auto before = FindNear(Painted, index, [&](const PaintedCollector &record) {
						return record.Collector == layers[index];
					});
					changed[index] = !Fresh || before == Painted.end() || before->Signature != signature;
				}
				for (size_t index = 0; index < layers.size(); index++) {
					// Laying out a collector lays out the ones inside it.
					bool build = changed[index] != 0;
					for (int32_t outer = stamps.OuterOf(index); outer >= 0 && !build;
						 outer = stamps.OuterOf(static_cast<size_t>(outer))) {
						build = changed[static_cast<size_t>(outer)] != 0;
					}
					painted[index].Build = build;
					if (build) dirty.push_back(layers[index]);
				}
			}
		}

		Stamp = stamp;
		const bool layoutChanged = !Fresh || layoutStamp != LayoutStamp;
		LayoutStamp = layoutStamp;
		Fresh = true;
		Built++;

		const TextResolutionRequest resolution{
			request.Catalogue, request.Locale, request.StudioMissingLocalizationMarker, 1.0f, request.Fonts
		};
		if (layoutChanged) {
			WorkDone.Layouts++;
			// Another compiler may have laid this world out for another screen
			// since, and then no row can be trusted to be this one's.
			const LayoutMemory *memory = store.Resource<LayoutMemory>();
			if (memory != nullptr && memory->Passes == LayoutPass && dirty.size() < painted.size()) {
				detail::LayoutChanged(
					store, request.Display, request.Seconds, resolution, request.PluginOverlays, dirty
				);
			} else {
				Layout(store, request.Display, request.Seconds, resolution, request.PluginOverlays);
			}
			LayoutPass = store.Resource<LayoutMemory>()->Passes;
		} else {
			detail::ConfirmLayout(store);
		}

		// Taken out first, so a walk that throws leaves nothing that claims to
		// describe the half-built list.
		const std::vector<PaintedCollector> last = std::exchange(Painted, {});
		std::swap(List, Previous);
		List.Commands.clear();
		List.Operations.clear();
		List.Gradients.clear();
		List.Transforms.clear();
		List.CollectorRanges.clear();
		List.Elements = 0;
		List.CanvasSize = ScreenPresentationSize(request.Display);

		const Ids &ids = Classes();

		// `Place` is where the store's own order has it, which is the order of `painted`.
		struct Ordered {
			Entity Collector;
			int32_t DisplayOrder;
			size_t Place;
		};
		std::vector<Ordered> collectors;
		store.Each<const Layer>([&](Entity entity, const Layer &layer) {
			if (!SourceRow(store, entity)) {
				collectors.push_back({entity, layer.DisplayOrder, collectors.size()});
			}
		});
		std::ranges::stable_sort(collectors, std::less{}, &Ordered::DisplayOrder);

		{
			ENGINE_PROFILE_CAT("gui walk", engine::core::ProfileCategory::Interface);
			for (const auto &[collector, displayOrder, place] : collectors) {
				const Resolved *resolved = store.Get<Resolved>(collector);
				if (resolved == nullptr || !resolved->Rendered) {
					continue;
				}
				if (store.IsA(collector, ids.Screen) &&
					(!ScreenGuiAllowed(store, collector, request.ScreenGuis, request.Viewer) ||
					 (!request.PluginOverlays && IsPluginOverlay(store, collector)))) {
					continue;
				}

				// **Hidden from one viewer and drawn for every other**, which is what
				// makes this a compile-time decision rather than a layout one: the
				// tree is laid out identically for everybody and only what reaches
				// the list differs. A null `Viewer` matches no billboard, because
				// `PlayerToHideFrom` unset is also null and "nobody" must not hide it
				// from everybody.
				if (const Billboard *billboard = store.Get<Billboard>(collector);
					billboard != nullptr && request.Viewer != ecs::NULL_ENTITY &&
					billboard->PlayerToHideFrom == request.Viewer) {
					continue;
				}
				if (const CanvasTransform *transform = store.Get<CanvasTransform>(collector);
					transform != nullptr) {
					List.Transforms.push_back({collector, transform->Origin, transform->Scale});
				}

				const size_t first = List.Commands.size();

				const auto same = [wanted = collector](const PaintedCollector &candidate) {
					return candidate.Collector == wanted;
				};
				const auto record = FindNear(painted, place, same);
				if (record != painted.end()) {
					record->Painted = true;
					record->FirstCommand = first;
					record->FirstOperation = List.Operations.size();
					record->FirstGradient = List.Gradients.size();
					const auto before = FindNear(last, place, same);
					if (before != last.end() && before->Painted && !record->Build) {
						core::FrameGraph::Count("screens kept", core::ProfileCategory::Interface, 1.0);
						record->Elements = before->Elements;
						record->Commands = before->Commands;
						record->Operations = before->Operations;
						record->Gradients = before->Gradients;
						KeepCommands(*before, Previous, List);
						WorkDone.CollectorsKept++;
						continue;
					}
				}
				const size_t elements = List.Elements;
				WorkDone.CollectorsWalked++;

				WalkCollector(store, collector, request, List);

				// **`Global` is a re-sort of what `Sibling` produced**, rather than
				// a second walk. The two behaviours differ only in whether depth
				// beats `ZIndex`, so sorting the already-flat range by `ZIndex`
				// alone - stably, so the tree order survives as the tiebreak - is
				// exactly the legacy rule and costs one sort on the collectors that
				// ask for it.
				const Layer *layer = store.Get<Layer>(collector);
				if (layer != nullptr && layer->Behavior == ZIndexBehavior::Global) {
					std::stable_sort(
						List.Commands.begin() + static_cast<std::ptrdiff_t>(first),
						List.Commands.end(),
						[&](const DrawCommand &left, const DrawCommand &right) {
							return PaintOrder(store, left.Source) < PaintOrder(store, right.Source);
						}
					);
				}
				if (record != painted.end()) {
					record->Elements = List.Elements - elements;
					record->Commands = List.Commands.size() - first;
					record->Operations = List.Operations.size() - record->FirstOperation;
					record->Gradients = List.Gradients.size() - record->FirstGradient;
				}
			}
		}
		Painted = std::move(painted);

		RestoreVirtualFocus(store, List);

		// **The selection highlight, last, so it sits over everything.** A
		// gamepad's selection is a viewer's fact rather than the tree's, which is
		// why it is drawn here instead of being an instance somewhere: cloning
		// the `SelectionImageObject` into the tree - Roblox's implementation -
		// would put a row in the explorer, in `GetChildren` and in a save file
		// that nobody authored. What is emitted instead is that object's own fill
		// and picture at the selected element's rectangle, which is what a
		// highlight is and needs no second tree.
		//
		// Nothing is drawn when no `SelectionImageObject` is set, which is
		// deliberate and is the one place this stops short of Roblox: the default
		// highlight there is a built-in asset this engine does not ship, and a
		// rectangle invented here would be a look nobody chose.
		if (const Entity service = GuiServiceOf(store); service != ecs::NULL_ENTITY) {
			const GuiServiceState *selection = store.Get<GuiServiceState>(service);
			const Entity selected = selection != nullptr ? selection->SelectedObject : ecs::NULL_ENTITY;
			const Selection *marks = selected != ecs::NULL_ENTITY && store.Alive(selected)
										 ? store.Get<Selection>(selected)
										 : nullptr;
			const Resolved *where = marks != nullptr ? store.Get<Resolved>(selected) : nullptr;

			if (marks != nullptr && where != nullptr && where->Rendered &&
				marks->ImageObject != ecs::NULL_ENTITY && store.Alive(marks->ImageObject)) {
				const Rect over{
					where->AbsolutePosition,
					Vector2{
						where->AbsolutePosition.X + where->AbsoluteSize.X,
						where->AbsolutePosition.Y + where->AbsoluteSize.Y,
					},
				};

				DrawCommand mark;
				mark.Source = marks->ImageObject;
				mark.Bounds = over;
				mark.Clip = where->Clip;
				mark.Rotation = where->AbsoluteRotation;

				// **The selected element's own collector, read back off the list
				// rather than looked up in the tree.** A backend splits screen
				// pixels from a world-space canvas by this field, so a highlight
				// carrying the wrong one would be drawn on the screen while the
				// button it marks is on a wall.
				for (const DrawCommand &command : List.Commands) {
					if (command.Source == selected) {
						mark.Collector = command.Collector;
						mark.Spatial = command.Spatial;
						break;
					}
				}

				if (const Background *fill = store.Get<Background>(marks->ImageObject);
					fill != nullptr && fill->Transparency < 1.0f) {
					mark.Kind = DrawKind::Rectangle;
					mark.Tint = fill->Color;
					mark.Transparency = fill->Transparency;
					List.Commands.push_back(mark);
				}

				if (const Picture *picture = store.Get<Picture>(marks->ImageObject);
					picture != nullptr && picture->Image.IsValid() && picture->Transparency < 1.0f) {
					mark.Kind = DrawKind::Image;
					mark.Image = picture->Image;
					mark.Tint = picture->Color;
					mark.Transparency = picture->Transparency;
					mark.Scale = picture->Scale;
					mark.SliceCenter = picture->SliceCenter;
					mark.SliceScale = picture->SliceScale;
					mark.Sample = Rect{
						picture->RectOffset,
						Vector2{
							picture->RectOffset.X + picture->RectSize.X,
							picture->RectOffset.Y + picture->RectSize.Y,
						},
					};
					mark.Tile = picture->TileSize.Resolve(where->AbsoluteSize);
					mark.Shader = picture->Shader;
					List.Commands.push_back(mark);
				}
			}
		}

		BuildCollectorRanges(List);
		commitDamage();

		// The paint position, written back so a panel or a test can ask why one
		// element covered another. Read by nothing on the drawing path.
		for (size_t index = 0; index < List.Commands.size(); index++) {
			const Entity source = List.Commands[index].Source;
			// The last of an element's commands is the one that names its place.
			if (index + 1 < List.Commands.size() && List.Commands[index + 1].Source == source) continue;
			const Resolved *value = store.Get<Resolved>(source);
			if (value != nullptr && value->Order != static_cast<int32_t>(index)) {
				store.GetMutable<Resolved>(source)->Order = static_cast<int32_t>(index);
			}
		}

		// Counted per rebuild rather than per frame, so the rate reads as "draw
		// commands produced" rather than as a number multiplied by the frame
		// rate on a scene that is not changing.
		core::Metrics::Count("gui.compile.commands", static_cast<double>(List.Commands.size()));
		core::Metrics::Count("gui.compile.elements", static_cast<double>(List.Elements));
		core::FrameGraph::Count(
			"gui elements compiled", core::ProfileCategory::Interface, static_cast<double>(List.Elements)
		);
		core::FrameGraph::Count(
			"gui draw commands", core::ProfileCategory::Interface, static_cast<double>(List.Commands.size())
		);
		ENGINE_DEBUG_EVERY(
			5.0,
			"{} elements into {} draw commands ({} of {} calls rebuilt)",
			List.Elements,
			List.Commands.size(),
			Built,
			Asked
		);
		DynamicEpoch = store.ChangeVersion();
		DynamicFresh = true;

		return true;
	}

	bool Compiled::RebuildCollector(Store &store, Entity collector, const CompileRequest &request) {
		ENGINE_PROFILE_CAT("gui collector compile", engine::core::ProfileCategory::Interface);
		ENGINE_DELTA("gui.collectors.build");
		// `List` is this collector's alone now, whatever `Rebuild` left in it.
		Painted.clear();
		RestKnown = false;
		detail::ArrangeNodeCanvases(store);
		const auto commitDamage = [&] {
			std::vector<DamageBaseline> next;
			std::vector<DamageRegion> regions;
			if (BuildDamage(List, DamagePrevious, next, regions, [&](std::vector<DamageBaseline> &painted) {
					for (DamageBaseline &region : painted) {
						bool moving = false;
						region.Signature =
							ScanSignature(store, request, region.Collector, moving, Plan, WorkDone);
					}
				})) {
				DamagePrevious = std::move(next);
				DamageRegions = std::move(regions);
				DamageReady = true;
			} else {
				DamageRegions.clear();
				DamageReady = false;
			}
		};
		Asked++;
		if (!ValidCompileRequest(request)) {
			Fresh = false;
			List.Commands.clear();
			List.Operations.clear();
			List.Gradients.clear();
			List.Transforms.clear();
			List.CollectorRanges.clear();
			List.Elements = 0;
			List.CanvasSize = {};
			DamageRegions.clear();
			DamageReady = false;
			return true;
		}
		if (SourceRow(store, collector)) {
			List.Commands.clear();
			List.Operations.clear();
			List.Gradients.clear();
			List.Transforms.clear();
			List.CollectorRanges.clear();
			List.Elements = 0;
			List.CanvasSize = {};
			DamageRegions.clear();
			DamageReady = false;
			Fresh = false;
			return true;
		}
		EvaluateBindings(store);
		AdvancePresentationAnimations(store, request.Seconds, collector);
		ReconcileVirtualCollectionAnchors(store, collector);
		// After the derived passes, so the set reflects the tree the scan reads.
		const SourceRowsScope sourceRows(store);

		bool moving = false;
		const uint64_t stamp = ScanSignature(store, request, collector, moving, Plan, WorkDone);
		core::Metrics::Count("gui.compile.asked", 1.0);
		if (Fresh && stamp == Stamp) {
			DamageRegions.clear();
			return false;
		}

		Stamp = stamp;
		Fresh = true;
		Built++;
		core::Metrics::Count(moving ? "gui.compile.built.moving" : "gui.compile.built.changed", 1.0);

		List.Commands.clear();
		List.Operations.clear();
		List.Gradients.clear();
		List.Transforms.clear();
		List.CollectorRanges.clear();
		List.Elements = 0;
		List.CanvasSize = ScreenPresentationSize(request.Display);

		if (!store.Alive(collector)) {
			commitDamage();
			return true;
		}

		const TextResolutionRequest resolution{
			request.Catalogue, request.Locale, request.StudioMissingLocalizationMarker, 1.0f, request.Fonts
		};
		LayoutCollector(store, collector, request.Display, request.Seconds, resolution);
		const Resolved *collectorResolved = store.Get<Resolved>(collector);
		if (collectorResolved == nullptr || !collectorResolved->Rendered) {
			commitDamage();
			return true;
		}
		if (const CanvasTransform *transform = store.Get<CanvasTransform>(collector); transform != nullptr) {
			List.Transforms.push_back({collector, transform->Origin, transform->Scale});
		}

		WalkCollector(store, collector, request, List);

		if (const Layer *layer = store.Get<Layer>(collector);
			layer != nullptr && layer->Behavior == ZIndexBehavior::Global) {
			std::stable_sort(
				List.Commands.begin(),
				List.Commands.end(),
				[&](const DrawCommand &left, const DrawCommand &right) {
					return PaintOrder(store, left.Source) < PaintOrder(store, right.Source);
				}
			);
		}

		BuildCollectorRanges(List);
		commitDamage();

		for (size_t index = 0; index < List.Commands.size(); index++) {
			if (Resolved *value = store.GetMutable<Resolved>(List.Commands[index].Source)) {
				value->Order = static_cast<int32_t>(index);
			}
		}
		core::Metrics::Count("gui.compile.commands", static_cast<double>(List.Commands.size()));
		core::Metrics::Count("gui.compile.elements", static_cast<double>(List.Elements));
		core::FrameGraph::Count(
			"gui elements compiled", core::ProfileCategory::Interface, static_cast<double>(List.Elements)
		);
		core::FrameGraph::Count(
			"gui draw commands", core::ProfileCategory::Interface, static_cast<double>(List.Commands.size())
		);
		return true;
	}

	size_t DemandedShaders(ecs::Store &store, std::vector<core::Name> &out) {
		out.clear();

		store.Each<const Picture>([&out](ecs::Entity, const Picture &picture) {
			if (picture.Shader.IsValid()) {
				out.push_back(picture.Shader);
			}
		});

		std::sort(out.begin(), out.end(), [](const core::Name &left, const core::Name &right) {
			return left.Id() < right.Id();
		});
		out.erase(std::unique(out.begin(), out.end()), out.end());
		return out.size();
	}
}
