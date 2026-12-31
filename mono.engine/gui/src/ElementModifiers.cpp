#include "ElementModifiers.hpp"

#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>

#include <array>
#include <cstring>
#include <string_view>
#include <type_traits>

namespace engine::gui::detail {

	namespace {
		using ecs::Classes;
		using ecs::ClassId;
		using ecs::Components;
		using ecs::ComponentSet;
		using ecs::Entity;
		using ecs::PropertyDescriptor;
		using ecs::PropertyKind;
		using ecs::PropertyType;
		using ecs::Store;

		template <class E> constexpr std::string_view SET = {};
		template <> constexpr std::string_view SET<PaddingMode> = "PaddingMode";
		template <> constexpr std::string_view SET<ArrangeMode> = "ArrangeMode";
		template <> constexpr std::string_view SET<AspectMode> = "AspectMode";
		template <> constexpr std::string_view SET<SizeLimitMode> = "SizeLimitMode";
		template <> constexpr std::string_view SET<CornerMode> = "CornerMode";
		template <> constexpr std::string_view SET<OutlineMode> = "OutlineMode";
		template <> constexpr std::string_view SET<TextFitMode> = "TextFitMode";
		template <> constexpr std::string_view SET<FillDirection> = "FillDirection";
		template <> constexpr std::string_view SET<HorizontalAlignment> = "HorizontalAlignment";
		template <> constexpr std::string_view SET<VerticalAlignment> = "VerticalAlignment";
		template <> constexpr std::string_view SET<SortOrder> = "SortOrder";
		template <> constexpr std::string_view SET<StartCorner> = "StartCorner";
		template <> constexpr std::string_view SET<DominantAxis> = "DominantAxis";
		template <> constexpr std::string_view SET<FlexAlignment> = "UIFlexAlignment";
		template <> constexpr std::string_view SET<ItemLineAlignment> = "ItemLineAlignment";
		template <> constexpr std::string_view SET<LineJoin> = "LineJoinMode";

		template <class E> const core::Name &SetName() {
			static_assert(!SET<E>.empty());
			static const core::Name name(SET<E>);
			return name;
		}

		template <class E, size_t Count> void RegisterSet() {
			std::array<std::string_view, Count> members{};
			for (size_t index = 0; index < Count; index++)
				members[index] = Describe(static_cast<E>(index));
			ecs::EnumTable::Register(SET<E>, members);
		}

		template <class T> constexpr PropertyType ValueType() {
			if constexpr (std::is_enum_v<T>) return PropertyType::Enum;
			if constexpr (std::is_same_v<T, bool>) return PropertyType::Bool;
			if constexpr (std::is_same_v<T, float>) return PropertyType::Float;
			if constexpr (std::is_same_v<T, int32_t>) return PropertyType::Int32;
			if constexpr (std::is_same_v<T, core::UDim>) return PropertyType::UDim;
			if constexpr (std::is_same_v<T, core::UDim2>) return PropertyType::UDim2;
			if constexpr (std::is_same_v<T, core::Vector2>) return PropertyType::Vector2;
			if constexpr (std::is_same_v<T, core::Color3>) return PropertyType::Color3;
			return PropertyType::Opaque;
		}

		// A property of type `T` over conversions that take the plain value. An
		// enum crosses as its member's name.
		template <class T, class Component, auto Read, auto Write>
		PropertyDescriptor Field(std::string_view name) {
			static_assert(ValueType<T>() != PropertyType::Opaque);
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ValueType<T>();
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<Component>()});
			property.Writes = property.Reads;
			if constexpr (std::is_enum_v<T>) {
				property.EnumName = SetName<T>();
				property.Size = sizeof(core::Name);
				property.Get = [](const Store &store, Entity instance, void *out) {
					T value{};
					if (!Read(store, instance, value)) return false;
					*static_cast<core::Name *>(out) =
						ecs::EnumTable::MemberAt(SetName<T>(), static_cast<size_t>(value));
					return true;
				};
				property.Set = [](Store &store, Entity instance, const void *value) {
					size_t ordinal = 0;
					return ecs::EnumTable::OrdinalOf(
							   SetName<T>(), *static_cast<const core::Name *>(value), ordinal
						   ) &&
						   Write(store, instance, static_cast<T>(ordinal));
				};
			} else {
				property.Size = sizeof(T);
				property.Get = [](const Store &store, Entity instance, void *out) {
					return Read(store, instance, *static_cast<T *>(out));
				};
				property.Set = [](Store &store, Entity instance, const void *value) {
					return Write(store, instance, *static_cast<const T *>(value));
				};
			}
			return property;
		}

		constexpr auto NOTHING_ELSE = [](ElementModifiers &) {};

		// One value inside `ElementModifiers`. An element without the row answers
		// the default, and the first write of anything else adds it.
		//
		// @tparam Of     Picks the value out of the component.
		// @tparam Settle Brings the rest of the component in step after a write.
		template <auto Of, auto Settle = NOTHING_ELSE> PropertyDescriptor Modifier(std::string_view name) {
			using T = std::remove_cvref_t<decltype(Of(std::declval<ElementModifiers &>()))>;
			return Field<
				T,
				ElementModifiers,
				[](const Store &store, Entity instance, T &out) {
					static const ElementModifiers UNSET{};
					const ElementModifiers *held = store.Get<ElementModifiers>(instance);
					out = Of(held != nullptr ? *held : UNSET);
					return true;
				},
				[](Store &store, Entity instance, const T &value) {
					const ElementModifiers *held = store.Get<ElementModifiers>(instance);
					ElementModifiers next = held != nullptr ? *held : ElementModifiers{};
					if (held == nullptr && Of(next) == value) return true;
					Of(next) = value;
					Settle(next);
					ecs::WriteComponent(store, instance, next);
					return true;
				}>(name);
		}

		// Whether the element is in one of `Modes`.
		template <auto Mode, auto... Modes> bool In(const Store &store, Entity instance) {
			const ElementModifiers *held = store.Get<ElementModifiers>(instance);
			return held != nullptr && ((held->*Mode == Modes) || ...);
		}

		// `TextWrapped` and `TextScaled` as the one choice they are.
		PropertyDescriptor TextFitField() {
			PropertyDescriptor property = Field<
				TextFitMode,
				Label,
				[](const Store &store, Entity instance, TextFitMode &out) {
					const Label *label = store.Get<Label>(instance);
					if (label == nullptr) return false;
					out = label->Scaled	   ? TextFitMode::Scale
						  : label->Wrapped ? TextFitMode::Wrap
										   : TextFitMode::Overflow;
					return true;
				},
				[](Store &store, Entity instance, TextFitMode mode) {
					return ecs::WriteField<&Label::Scaled>(store, instance, mode == TextFitMode::Scale) &&
						   ecs::WriteField<&Label::Wrapped>(store, instance, mode != TextFitMode::Overflow);
				}>("TextFitMode");
			// A document keeps the two properties it stands for.
			property.DocumentWritable = false;
			return property;
		}

		bool TextShrinks(const Store &store, Entity instance) {
			const Label *label = store.Get<Label>(instance);
			return label != nullptr && label->Scaled;
		}

		constexpr ecs::PropertyDoc ELEMENT_DOCS[] = {
			{"PaddingMode",
			 "Space the element keeps clear inside its own edges; None leaves it to a UIPadding child."},
			{"PaddingAll", "Space inside all four edges, as scale of the element's size plus pixels."},
			{"PaddingTop", "Space inside the top edge, as scale of the element's height plus pixels."},
			{"PaddingBottom", "Space inside the bottom edge, as scale of the element's height plus pixels."},
			{"PaddingLeft", "Space inside the left edge, as scale of the element's width plus pixels."},
			{"PaddingRight", "Space inside the right edge, as scale of the element's width plus pixels."},
			{"ArrangeMode",
			 "How the element places its children; None leaves it to them or to a layout child."},
			{"ArrangePadding", "Gap between neighbouring children, as scale of the free space plus pixels."},
			{"ArrangeWraps", "Starts another line when the children run out of room."},
			{"ArrangeCellSize", "Size of every cell of the grid."},
			{"ArrangeCellPadding", "Gap between cells, across and down."},
			{"ArrangeFillDirection", "Whether the grid fills rows first or columns first."},
			{"ArrangeMaxCells",
			 "Cells on one line before the next begins; 0 fits as many as there is room for."},
			{"ArrangeStartCorner", "Corner the first cell goes in."},
			{"ArrangeHorizontalAlignment", "Where the children sit across the element."},
			{"ArrangeVerticalAlignment", "Where the children sit down the element."},
			{"ArrangeSortOrder", "What the children are ordered by: their name, or LayoutOrder."},
			{"ArrangeHorizontalFlex", "How spare width is shared between the children."},
			{"ArrangeVerticalFlex", "How spare height is shared between the children."},
			{"ArrangeItemLineAlignment", "Where each child sits across its own line."},
			{"AspectMode",
			 "Whether the element keeps a width to height ratio; None leaves it to a child constraint."},
			{"AspectRatioValue", "Width divided by height."},
			{"AspectDominantAxis", "Axis that keeps its size while the other follows the ratio."},
			{"SizeLimitMode",
			 "Which ends of the element's size are limited; None leaves it to a UISizeConstraint child."},
			{"SizeLimitMin", "Smallest size, in pixels."},
			{"SizeLimitMax", "Largest size, in pixels."},
			{"CornerMode", "How the corners are drawn; None is square unless a UICorner child rounds them."},
			{"CornerSize", "Corner radius, as scale of the shorter side plus pixels."},
			{"OutlineMode", "What the element's own outline goes around; UIStroke children still draw."},
			{"OutlineColor3", "Colour of the element's own outline."},
			{"OutlineThickness", "Width of the element's own outline, in pixels."},
			{"OutlineTransparency", "How see-through the element's own outline is, 0 solid to 1 invisible."},
			{"OutlineLineJoin", "How the outline turns a corner: round, beveled or mitred."},
			{"ScaleFactor", "Multiplies the element and everything inside it, pixels and text included."},
		};

		constexpr ecs::PropertyDoc TEXT_DOCS[] = {
			{"TextFitMode", "What happens to text longer than its box; sets TextWrapped and TextScaled."},
			{"TextFitMin", "Smallest size scaled text may shrink to, in pixels."},
			{"TextFitMax", "Largest size scaled text may take, in pixels; 0 uses TextSize."},
		};
	}

	void DeclareModifierProperties(ClassId element, std::span<const ClassId> texts) {
		RegisterSet<PaddingMode, 3>();
		RegisterSet<ArrangeMode, 4>();
		RegisterSet<AspectMode, 3>();
		RegisterSet<SizeLimitMode, 4>();
		RegisterSet<CornerMode, 3>();
		RegisterSet<OutlineMode, 3>();
		RegisterSet<TextFitMode, 3>();

		const auto declare = [&](PropertyDescriptor property,
								 std::string_view tag,
								 bool (*applies)(const Store &, Entity) = nullptr) {
			property.PropertiesTag = core::Name(tag);
			property.Applies = applies;
			Classes::Computed(element, property);
		};
#define MODIFIER_VALUE(Path) [](auto &own) -> auto & { return own.Path; }

		declare(
			Modifier<
				MODIFIER_VALUE(Padded),
				[](ElementModifiers &own) {
					if (own.Padded == PaddingMode::All)
						own.Inset.Bottom = own.Inset.Left = own.Inset.Right = own.Inset.Top;
				}>("PaddingMode"),
			"Padding"
		);
		PropertyDescriptor all = Modifier<MODIFIER_VALUE(Inset.Top), [](ElementModifiers &own) {
			own.Inset.Bottom = own.Inset.Left = own.Inset.Right = own.Inset.Top;
		}>("PaddingAll");
		// A document keeps the four edges it writes.
		all.DocumentWritable = false;
		declare(all, "Padding", In<&ElementModifiers::Padded, PaddingMode::All>);
		constexpr auto sides = In<&ElementModifiers::Padded, PaddingMode::Sides>;
		declare(Modifier<MODIFIER_VALUE(Inset.Top)>("PaddingTop"), "Padding", sides);
		declare(Modifier<MODIFIER_VALUE(Inset.Bottom)>("PaddingBottom"), "Padding", sides);
		declare(Modifier<MODIFIER_VALUE(Inset.Left)>("PaddingLeft"), "Padding", sides);
		declare(Modifier<MODIFIER_VALUE(Inset.Right)>("PaddingRight"), "Padding", sides);

		declare(
			Modifier<
				MODIFIER_VALUE(Arrange),
				[](ElementModifiers &own) {
					own.List.Direction = own.Arrange == ArrangeMode::Horizontal ? FillDirection::Horizontal
																				: FillDirection::Vertical;
				}>("ArrangeMode"),
			"Arrangement"
		);
		constexpr auto list = In<&ElementModifiers::Arrange, ArrangeMode::Vertical, ArrangeMode::Horizontal>;
		constexpr auto grid = In<&ElementModifiers::Arrange, ArrangeMode::Grid>;
		constexpr auto either =
			In<&ElementModifiers::Arrange, ArrangeMode::Vertical, ArrangeMode::Horizontal, ArrangeMode::Grid>;
		declare(Modifier<MODIFIER_VALUE(List.Padding)>("ArrangePadding"), "Arrangement", list);
		declare(Modifier<MODIFIER_VALUE(List.Wraps)>("ArrangeWraps"), "Arrangement", list);
		declare(Modifier<MODIFIER_VALUE(Grid.CellSize)>("ArrangeCellSize"), "Arrangement", grid);
		declare(Modifier<MODIFIER_VALUE(Grid.CellPadding)>("ArrangeCellPadding"), "Arrangement", grid);
		declare(Modifier<MODIFIER_VALUE(Grid.Direction)>("ArrangeFillDirection"), "Arrangement", grid);
		declare(Modifier<MODIFIER_VALUE(Grid.MaxCells)>("ArrangeMaxCells"), "Arrangement", grid);
		declare(Modifier<MODIFIER_VALUE(Grid.Corner)>("ArrangeStartCorner"), "Arrangement", grid);
		declare(
			Modifier<
				MODIFIER_VALUE(List.Horizontal),
				[](ElementModifiers &own) { own.Grid.Horizontal = own.List.Horizontal; }>(
				"ArrangeHorizontalAlignment"
			),
			"Arrangement",
			either
		);
		declare(
			Modifier<
				MODIFIER_VALUE(List.Vertical),
				[](ElementModifiers &own) { own.Grid.Vertical = own.List.Vertical; }>(
				"ArrangeVerticalAlignment"
			),
			"Arrangement",
			either
		);
		declare(
			Modifier<
				MODIFIER_VALUE(List.Order),
				[](ElementModifiers &own) { own.Grid.Order = own.List.Order; }>("ArrangeSortOrder"),
			"Arrangement",
			either
		);
		declare(Modifier<MODIFIER_VALUE(List.HorizontalFlex)>("ArrangeHorizontalFlex"), "Arrangement", list);
		declare(Modifier<MODIFIER_VALUE(List.VerticalFlex)>("ArrangeVerticalFlex"), "Arrangement", list);
		declare(Modifier<MODIFIER_VALUE(List.ItemLine)>("ArrangeItemLineAlignment"), "Arrangement", list);

		declare(
			Modifier<
				MODIFIER_VALUE(Shape),
				[](ElementModifiers &own) {
					own.Aspect.Type = own.Shape == AspectMode::FillParent ? AspectType::ScaleWithParentSize
																		  : AspectType::FitWithinMaxSize;
				}>("AspectMode"),
			"Layout"
		);
		constexpr auto shaped = In<&ElementModifiers::Shape, AspectMode::Fit, AspectMode::FillParent>;
		declare(Modifier<MODIFIER_VALUE(Aspect.Ratio)>("AspectRatioValue"), "Layout", shaped);
		declare(Modifier<MODIFIER_VALUE(Aspect.Dominant)>("AspectDominantAxis"), "Layout", shaped);

		declare(Modifier<MODIFIER_VALUE(Limits)>("SizeLimitMode"), "Layout");
		declare(
			Modifier<MODIFIER_VALUE(Size.Min)>("SizeLimitMin"),
			"Layout",
			In<&ElementModifiers::Limits, SizeLimitMode::Minimum, SizeLimitMode::Range>
		);
		declare(
			Modifier<MODIFIER_VALUE(Size.Max)>("SizeLimitMax"),
			"Layout",
			In<&ElementModifiers::Limits, SizeLimitMode::Maximum, SizeLimitMode::Range>
		);
		declare(Modifier<MODIFIER_VALUE(Zoom.Factor)>("ScaleFactor"), "Layout");

		declare(Modifier<MODIFIER_VALUE(Corners)>("CornerMode"), "Appearance");
		declare(
			Modifier<MODIFIER_VALUE(Round.Radius)>("CornerSize"),
			"Appearance",
			In<&ElementModifiers::Corners, CornerMode::Rounded>
		);

		declare(
			Modifier<
				MODIFIER_VALUE(Outlined),
				[](ElementModifiers &own) {
					own.Outline.Apply =
						own.Outlined == OutlineMode::Border ? StrokeMode::Border : StrokeMode::Contextual;
				}>("OutlineMode"),
			"Appearance"
		);
		constexpr auto outlined = In<&ElementModifiers::Outlined, OutlineMode::Border, OutlineMode::Text>;
		declare(Modifier<MODIFIER_VALUE(Outline.Color)>("OutlineColor3"), "Appearance", outlined);
		declare(Modifier<MODIFIER_VALUE(Outline.Thickness)>("OutlineThickness"), "Appearance", outlined);
		declare(
			Modifier<MODIFIER_VALUE(Outline.Transparency)>("OutlineTransparency"), "Appearance", outlined
		);
		declare(Modifier<MODIFIER_VALUE(Outline.Join)>("OutlineLineJoin"), "Appearance", outlined);
		Classes::Document(element, ELEMENT_DOCS);

		for (const ClassId owner : texts) {
			const auto written =
				[owner](PropertyDescriptor property, bool (*applies)(const Store &, Entity)) {
					property.PropertiesTag = core::Name("Text");
					property.Applies = applies;
					Classes::Computed(owner, property);
				};
			written(TextFitField(), nullptr);
			written(Modifier<MODIFIER_VALUE(Text.Min)>("TextFitMin"), TextShrinks);
			written(Modifier<MODIFIER_VALUE(Text.Max)>("TextFitMax"), TextShrinks);
			Classes::Document(owner, TEXT_DOCS);
		}
#undef MODIFIER_VALUE
	}
}
