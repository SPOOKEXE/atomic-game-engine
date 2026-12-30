#include "ElementModifiers.hpp"
#include "Modal.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Binding.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/ImageLoads.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/RichText.hpp>
#include <engine/gui/Services.hpp>
#include <engine/gui/ShapedText.hpp>
#include <engine/gui/Style.hpp>
#include <engine/gui/VirtualCollection.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace engine::gui {

	namespace {
		using ecs::Classes;
		using ecs::ClassId;
		using ecs::ClassKind;
		using ecs::Components;
		using ecs::ComponentSet;
		using ecs::PropertyDescriptor;
		using ecs::PropertyKind;
		using ecs::PropertyType;

		void TagDeclaredProperties(ClassId owner, core::Name tag) {
			const auto properties = Classes::Describe(owner).Properties;
			for (const PropertyDescriptor &property : properties) {
				(void)Classes::SetPropertiesTag(owner, property.Spelling, tag);
			}
		}

		void TagProperty(ClassId owner, std::string_view property, std::string_view tag) {
			const bool tagged = Classes::SetPropertiesTag(owner, property, core::Name(tag));
			if (!tagged) {
				assert(tagged && "property group must name a declaration on its owner class");
			}
		}

		// --- naming the enum sets --------------------------------------------
		//
		// One function per set, interned once. `scene`'s `NormalIdEnum` carries
		// the measurement this follows: constructing a `core::Name` from a
		// literal takes the process-wide registry's mutex and hashes a string,
		// and a property getter is read every frame by an immediate-mode
		// properties panel - which is that loop.
		//
		// **A function template keyed on the C++ enum, not a parameter.** The
		// generated conversions below are captureless function pointers, so
		// they cannot close over a name; keying on the type is what lets one
		// template generate the getter and setter for all twenty-two sets.

		template <class E> const core::Name &EnumNameOf();

#define GUI_ENUM_NAME(Type, Spelling)                                                                        \
	template <> const core::Name &EnumNameOf<Type>() {                                                       \
		static const core::Name name(Spelling);                                                              \
		return name;                                                                                         \
	}

		GUI_ENUM_NAME(SizeConstraint, "SizeConstraint")
		GUI_ENUM_NAME(AutomaticSize, "AutomaticSize")
		GUI_ENUM_NAME(BorderMode, "BorderMode")
		GUI_ENUM_NAME(ScaleType, "ScaleType")
		GUI_ENUM_NAME(ResampleMode, "ResamplerMode")
		GUI_ENUM_NAME(TextXAlignment, "TextXAlignment")
		GUI_ENUM_NAME(TextYAlignment, "TextYAlignment")
		GUI_ENUM_NAME(TextTruncate, "TextTruncate")
		GUI_ENUM_NAME(TextDirection, "TextDirection")
		GUI_ENUM_NAME(GuiState, "GuiState")
		GUI_ENUM_NAME(LocalizedArgumentType, "LocalizedArgumentType")
		GUI_ENUM_NAME(FontFace, "Font")
		GUI_ENUM_NAME(FillDirection, "FillDirection")
		GUI_ENUM_NAME(HorizontalAlignment, "HorizontalAlignment")
		GUI_ENUM_NAME(VerticalAlignment, "VerticalAlignment")
		GUI_ENUM_NAME(SortOrder, "SortOrder")
		GUI_ENUM_NAME(StartCorner, "StartCorner")
		GUI_ENUM_NAME(AspectType, "AspectType")
		GUI_ENUM_NAME(DominantAxis, "DominantAxis")
		GUI_ENUM_NAME(ScrollingDirection, "ScrollingDirection")
		GUI_ENUM_NAME(NodePortDirection, "NodePortDirection")
		GUI_ENUM_NAME(NodeBypassMode, "NodeBypassMode")
		GUI_ENUM_NAME(NodePortEdge, "NodePortEdge")
		GUI_ENUM_NAME(InputPortLayout, "InputPortLayout")
		GUI_ENUM_NAME(NodeGroupLayout, "NodeGroupLayout")
		GUI_ENUM_NAME(NodeState, "NodeState")
		GUI_ENUM_NAME(NodePortShape, "NodePortShape")
		GUI_ENUM_NAME(NodeLinkRoute, "NodeLinkRoute")
		GUI_ENUM_NAME(NodeWidgetKind, "NodeWidgetKind")
		GUI_ENUM_NAME(NodeGridStyle, "NodeGridStyle")
		GUI_ENUM_NAME(StrokeMode, "ApplyStrokeMode")
		GUI_ENUM_NAME(LineJoin, "LineJoinMode")
		GUI_ENUM_NAME(StrokeSizing, "StrokeSizingMode")
		GUI_ENUM_NAME(core::EasingStyle, "EasingStyle")
		GUI_ENUM_NAME(core::EasingDirection, "EasingDirection")
		GUI_ENUM_NAME(DragStyle, "UIDragDetectorDragStyle")
		GUI_ENUM_NAME(DragResponse, "UIDragDetectorDragStyleResponse")
		GUI_ENUM_NAME(ElasticBehavior, "ElasticBehavior")
		GUI_ENUM_NAME(ScrollBarInset, "ScrollBarInset")
		GUI_ENUM_NAME(BarPosition, "VerticalScrollBarPosition")
		GUI_ENUM_NAME(FlexAlignment, "UIFlexAlignment")
		GUI_ENUM_NAME(ItemLineAlignment, "ItemLineAlignment")
		GUI_ENUM_NAME(FlexMode, "UIFlexMode")
		GUI_ENUM_NAME(ZIndexBehavior, "ZIndexBehavior")
		GUI_ENUM_NAME(ScreenInsets, "ScreenInsets")
		GUI_ENUM_NAME(SafeAreaCompatibility, "SafeAreaCompatibility")
		GUI_ENUM_NAME(CollectorScaleMode, "CollectorScaleMode")
		GUI_ENUM_NAME(SurfaceSizingMode, "SurfaceSizingMode")
		GUI_ENUM_NAME(ViewportUpdateMode, "ViewportUpdateMode")
		GUI_ENUM_NAME(Face, "NormalId")
		GUI_ENUM_NAME(HighlightDepthMode, "HighlightDepthMode")

#undef GUI_ENUM_NAME

		// The stored value of the *first* member of a set.
		//
		// Zero for every set but one. `ScrollingDirection` is `X = 1`, `Y = 2`,
		// `XY = 3` in Roblox - a bit pair rather than a counter - and the
		// ordinal is the format, so it is kept rather than tidied to start at
		// zero. `EnumTable` numbers members from zero whatever they mean, so
		// the offset is applied here, once, in both directions.
		template <class E> constexpr uint8_t EnumOrigin() {
			return 0;
		}

		template <> constexpr uint8_t EnumOrigin<ScrollingDirection>() {
			return 1;
		}

		// How many members a set has. Only needed to walk the range when
		// registering, so it lives beside the registration rather than in the
		// header - a count in `Enums.hpp` would be a third place the list lives.
		template <class E> constexpr size_t EnumCount();

#define GUI_ENUM_COUNT(Type, Number)                                                                         \
	template <> constexpr size_t EnumCount<Type>() {                                                         \
		return Number;                                                                                       \
	}

		GUI_ENUM_COUNT(SizeConstraint, 3)
		GUI_ENUM_COUNT(AutomaticSize, 4)
		GUI_ENUM_COUNT(BorderMode, 3)
		GUI_ENUM_COUNT(ScaleType, 5)
		GUI_ENUM_COUNT(ResampleMode, 2)
		GUI_ENUM_COUNT(TextXAlignment, 3)
		GUI_ENUM_COUNT(TextYAlignment, 3)
		GUI_ENUM_COUNT(TextTruncate, 2)
		GUI_ENUM_COUNT(TextDirection, 3)
		GUI_ENUM_COUNT(GuiState, 4)
		GUI_ENUM_COUNT(LocalizedArgumentType, 3)
		GUI_ENUM_COUNT(FontFace, 4)
		GUI_ENUM_COUNT(FillDirection, 2)
		GUI_ENUM_COUNT(HorizontalAlignment, 3)
		GUI_ENUM_COUNT(VerticalAlignment, 3)
		GUI_ENUM_COUNT(SortOrder, 3)
		GUI_ENUM_COUNT(StartCorner, 4)
		GUI_ENUM_COUNT(AspectType, 2)
		GUI_ENUM_COUNT(DominantAxis, 2)
		GUI_ENUM_COUNT(ScrollingDirection, 3)
		GUI_ENUM_COUNT(NodePortDirection, 2)
		GUI_ENUM_COUNT(NodeBypassMode, 2)
		GUI_ENUM_COUNT(NodePortEdge, 5)
		GUI_ENUM_COUNT(InputPortLayout, 4)
		GUI_ENUM_COUNT(NodeGroupLayout, 3)
		GUI_ENUM_COUNT(NodeState, 6)
		GUI_ENUM_COUNT(NodePortShape, 3)
		GUI_ENUM_COUNT(NodeLinkRoute, 3)
		GUI_ENUM_COUNT(NodeWidgetKind, 8)
		GUI_ENUM_COUNT(NodeGridStyle, 2)
		GUI_ENUM_COUNT(StrokeMode, 2)
		GUI_ENUM_COUNT(LineJoin, 3)
		GUI_ENUM_COUNT(StrokeSizing, 2)
		GUI_ENUM_COUNT(core::EasingStyle, core::EASING_STYLE_COUNT)
		GUI_ENUM_COUNT(core::EasingDirection, core::EASING_DIRECTION_COUNT)
		GUI_ENUM_COUNT(DragStyle, 5)
		GUI_ENUM_COUNT(DragResponse, 4)
		GUI_ENUM_COUNT(ElasticBehavior, 3)
		GUI_ENUM_COUNT(ScrollBarInset, 3)
		GUI_ENUM_COUNT(BarPosition, 2)
		GUI_ENUM_COUNT(FlexAlignment, 5)
		GUI_ENUM_COUNT(ItemLineAlignment, 5)
		GUI_ENUM_COUNT(FlexMode, 5)
		GUI_ENUM_COUNT(ZIndexBehavior, 2)
		GUI_ENUM_COUNT(ScreenInsets, 4)
		GUI_ENUM_COUNT(SafeAreaCompatibility, 2)
		GUI_ENUM_COUNT(CollectorScaleMode, 5)
		GUI_ENUM_COUNT(SurfaceSizingMode, 2)
		GUI_ENUM_COUNT(ViewportUpdateMode, 4)
		GUI_ENUM_COUNT(Face, 6)
		GUI_ENUM_COUNT(HighlightDepthMode, 2)

#undef GUI_ENUM_COUNT

		// Registers one set by walking its own range and asking `Describe`.
		//
		// **Generated rather than typed out beside the enum**, which is the
		// difference between one declaration and two that agree until they do
		// not. `scene::RegisterTree` does the same for `NormalId` and gives the
		// reason: the ordinal is the storage, so a literal list here would be a
		// second place the order lives.
		template <class E> void RegisterEnum() {
			std::array<std::string_view, EnumCount<E>()> members{};
			for (size_t index = 0; index < members.size(); index++) {
				members[index] = Describe(static_cast<E>(index + EnumOrigin<E>()));
			}
			ecs::EnumTable::Register(EnumNameOf<E>().Text(), members);
		}

		template <size_t Index> PropertyDescriptor LocalizedArgumentCountField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<LabelLocalizationArguments>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *arguments = store.Get<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				*static_cast<int32_t *>(out) = arguments->Count;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				const int32_t count = *static_cast<const int32_t *>(value);
				if (count < 0 || count > static_cast<int32_t>(LabelLocalizationArguments::MAXIMUM_ARGUMENTS))
					return false;
				auto *arguments = store.GetMutableImmediate<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				arguments->Count = static_cast<uint8_t>(count);
				return true;
			};
			return property;
		}

		template <size_t Index> PropertyDescriptor LocalizedArgumentNameField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Name;
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<LabelLocalizationArguments>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *arguments = store.Get<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				*static_cast<core::Name *>(out) = arguments->Values[Index].Name;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				auto *arguments = store.GetMutableImmediate<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				arguments->Values[Index].Name = *static_cast<const core::Name *>(value);
				return true;
			};
			return property;
		}

		template <size_t Index> PropertyDescriptor LocalizedArgumentStringField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::String;
			property.Size = sizeof(std::string);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<LabelLocalizationArguments>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *arguments = store.Get<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				*static_cast<std::string *>(out) = arguments->Values[Index].String;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				const auto &string = *static_cast<const std::string *>(value);
				if (string.size() > LabelLocalizationArguments::MAXIMUM_STRING_BYTES) return false;
				auto *arguments = store.GetMutableImmediate<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				arguments->Values[Index].String = string;
				return true;
			};
			return property;
		}

		template <size_t Index> PropertyDescriptor LocalizedArgumentNumberField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Double;
			property.Size = sizeof(double);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<LabelLocalizationArguments>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *arguments = store.Get<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				*static_cast<double *>(out) = arguments->Values[Index].Number;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				const double number = *static_cast<const double *>(value);
				if (!std::isfinite(number)) return false;
				auto *arguments = store.GetMutableImmediate<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				arguments->Values[Index].Number = number;
				return true;
			};
			return property;
		}

		template <size_t Index> PropertyDescriptor LocalizedArgumentDateField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Int64;
			property.Size = sizeof(int64_t);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<LabelLocalizationArguments>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *arguments = store.Get<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				*static_cast<int64_t *>(out) = arguments->Values[Index].UnixSeconds;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				auto *arguments = store.GetMutableImmediate<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				arguments->Values[Index].UnixSeconds = *static_cast<const int64_t *>(value);
				return true;
			};
			return property;
		}

		template <size_t Index> PropertyDescriptor LocalizedArgumentTypeField(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Enum;
			property.EnumName = EnumNameOf<LocalizedArgumentType>();
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<LabelLocalizationArguments>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const auto *arguments = store.Get<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				*static_cast<core::Name *>(out) = ecs::EnumTable::MemberAt(
					EnumNameOf<LocalizedArgumentType>(), static_cast<size_t>(arguments->Values[Index].Type)
				);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(
						EnumNameOf<LocalizedArgumentType>(), *static_cast<const core::Name *>(value), ordinal
					) ||
					ordinal >= 3)
					return false;
				auto *arguments = store.GetMutableImmediate<LabelLocalizationArguments>(instance);
				if (arguments == nullptr) return false;
				arguments->Values[Index].Type = static_cast<LocalizedArgumentType>(ordinal);
				return true;
			};
			return property;
		}

		// --- the generated enum property -------------------------------------

		template <class T> struct MemberOf;
		template <class C, class M> struct MemberOf<M C::*> {
			using Component = C;
			using Value = M;
		};

		// An enum-typed field, as a property whose value is a checked name.
		//
		// `Classes::Property` cannot express this: its generated conversion is
		// typed by `TypeOf<T>`, which answers `Opaque` for anything it does not
		// know - so every one of these would have been a property nothing could
		// read. This is the same generated-field idea with the name lookup
		// folded in, and it is a template for the reason `Property` is one: the
		// member pointer as a template argument is what keeps the conversion a
		// plain function pointer with nothing captured.
		//
		// @tparam Member A pointer to an enum-typed field of a registered
		//                component.
		// @param name    The property's name, as a script spells it.
		// @return The descriptor, ready for `Classes::Computed`.
		template <auto Member> PropertyDescriptor EnumField(std::string_view name) {
			using Traits = MemberOf<decltype(Member)>;
			using Component = typename Traits::Component;
			using Value = typename Traits::Value;

			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = PropertyType::Enum;
			property.EnumName = EnumNameOf<Value>();
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Field;
			property.Reads = &ComponentSet::Intern({Components::Of<Component>()});
			property.Writes = property.Reads;

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *component = store.Get<Component>(instance);
				if (component == nullptr) {
					return false;
				}
				const auto stored = static_cast<size_t>(component->*Member);
				*static_cast<core::Name *>(out) =
					ecs::EnumTable::MemberAt(EnumNameOf<Value>(), stored - EnumOrigin<Value>());
				return true;
			};

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(
						EnumNameOf<Value>(), *static_cast<const core::Name *>(value), ordinal
					)) {
					// Refused where it was written. That is the whole of what
					// `PropertyType::Enum` buys over `Name`: `label.Font =
					// "Bodl"` is an error rather than a label silently drawn in
					// the default face.
					return false;
				}

				const auto wanted = static_cast<Value>(ordinal + EnumOrigin<Value>());
				const Component *held = store.Get<Component>(instance);
				if (held == nullptr) return false;
				if (held->*Member == wanted) return true;
				store.GetMutableImmediate<Component>(instance)->*Member = wanted;
				return true;
			};

			return property;
		}

		// A field of `Resolved`, exposed read-only.
		//
		// **Read-only is the contract and not a convenience.** `AbsoluteSize`
		// is what the layout pass decided; a script that assigned to it would
		// be overwritten on the very next frame, and a property that silently
		// discards a write is worse than one that refuses it. Roblox's are
		// read-only for the same reason.
		//
		// @tparam Member A pointer to a field of `Resolved`.
		// @param name    The property's name.
		// @return The descriptor.
		// The property type of a value, for the read-only fields below.
		//
		// `Classes::TypeOf` answers exactly this and is private, which is
		// right: it exists to type a *generated* conversion, and a public one
		// would be an invitation to switch on it. Two cases are all this file
		// needs.
		template <class T> constexpr PropertyType TypeOfValue() {
			if constexpr (std::is_same_v<T, core::Vector2>) {
				return PropertyType::Vector2;
			} else if constexpr (std::is_same_v<T, core::Color3>) {
				return PropertyType::Color3;
			} else if constexpr (std::is_same_v<T, std::string>) {
				return PropertyType::String;
			} else if constexpr (std::is_same_v<T, bool>) {
				return PropertyType::Bool;
			} else if constexpr (std::is_same_v<T, int32_t> || std::is_same_v<T, uint32_t>) {
				return PropertyType::Int32;
			} else if constexpr (std::is_same_v<T, double>) {
				return PropertyType::Double;
			} else {
				static_assert(std::is_same_v<T, float>, "add a case for this type");
				return PropertyType::Float;
			}
		}

		// A direct visual assignment needs one bit of authored provenance in
		// addition to its value. Otherwise setting an engine-default colour is
		// indistinguishable from never touching the field and a theme could
		// overwrite an intentional reset after save or replication.
		template <auto Member, StyleDirectProperty Direct>
		PropertyDescriptor StyledField(std::string_view name) {
			using Traits = MemberOf<decltype(Member)>;
			using Component = typename Traits::Component;
			using Value = typename Traits::Value;

			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = TypeOfValue<Value>();
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Field;
			property.Reads =
				&ComponentSet::Intern({Components::Of<Component>(), Components::Of<StyleDirect>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *component = store.Get<Component>(instance);
				if (component == nullptr) {
					return false;
				}
				*static_cast<Value *>(out) = component->*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				// Scripts set the same value again in each frame, and a write that counts can
				// have the interface compiled again. One that changes nothing is no write.
				const Component *held = store.Get<Component>(instance);
				const StyleDirect *marks = store.Get<StyleDirect>(instance);
				if (held == nullptr || marks == nullptr) return false;
				const Value &wanted = *static_cast<const Value *>(value);
				const bool marked = marks->Has(Direct);
				if (!(held->*Member == wanted))
					store.GetMutableImmediate<Component>(instance)->*Member = wanted;
				if (!marked) store.GetMutableImmediate<StyleDirect>(instance)->Set(Direct);
				return true;
			};
			return property;
		}

		// A field of a **derived** component, exposed read-only.
		//
		// The component is deduced from the member pointer, so one template
		// serves `Resolved` - what the layout decided - and `SpatialCanvas` -
		// what the host that holds a camera decided. Both are derived every
		// frame from something else, which is what makes read-only the contract
		// rather than a convenience: a write would be gone before the script
		// that made it returned.
		//
		// **A default and not a refusal for a row that has no such component.**
		// `Resolved` is in `GuiBase2d`'s own set and always present, but
		// `SpatialCanvas` is written by whoever holds a camera and a world nobody
		// is drawing has none - and a property that raised `could not read` there
		// would make `CurrentDistance` throw in the studio and answer in the
		// client. `ecs::AuditProperties` refuses that shape outright, and
		// `scene`'s `Mass` is the precedent it names: a derived number nothing
		// has computed yet reads as zero, which is the honest answer.
		template <auto Member> PropertyDescriptor DerivedField(std::string_view name) {
			using Traits = MemberOf<decltype(Member)>;
			using Component = typename Traits::Component;
			using Value = typename Traits::Value;

			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = TypeOfValue<Value>();
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ComponentSet::Intern({Components::Of<Component>()});
			property.Writes = &ComponentSet::Intern({});

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *component = store.Get<Component>(instance);
				*static_cast<Value *>(out) = component != nullptr ? component->*Member : Value{};
				return true;
			};

			property.Set = [](ecs::Store &, ecs::Entity, const void *) -> bool { return false; };

			return property;
		}

		// A `DerivedField` the layout decides, read as it stands now rather than as
		// the last layout left it. `ReadResolved` says what that costs.
		template <auto Member> PropertyDescriptor PlacedField(std::string_view name) {
			using Value = typename MemberOf<decltype(Member)>::Value;
			PropertyDescriptor property = DerivedField<Member>(name);
			// A listener hears what the last layout settled on. Asking for the value
			// now would lay out again for each listener on each tick.
			property.Settled = property.Get;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				ScrollState scroll;
				const Resolved placed = ReadResolved(store, instance, &scroll);
				if constexpr (std::is_same_v<typename MemberOf<decltype(Member)>::Component, ScrollState>) {
					*static_cast<Value *>(out) = scroll.*Member;
				} else {
					*static_cast<Value *>(out) = placed.*Member;
				}
				return true;
			};
			return property;
		}

		// A label's text with its markup stripped, read-only.
		//
		// **Computed on the read rather than stored.** It is a pure function of
		// `Label::Text` and `Label::Rich`, so a second copy in a component would
		// be rule 2's two-statements-of-one-fact - and this is read by a script
		// asking what a person sees, which is a rare call rather than a frame
		// one. `Compile.cpp` parses the same string for its own reasons and the
		// two agree because they call the same parser.
		PropertyDescriptor ContentTextField() {
			PropertyDescriptor property;
			property.Name = core::Name("ContentText");
			property.Type = PropertyType::String;
			property.Size = sizeof(std::string);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ComponentSet::Intern({Components::Of<Label>()});
			property.Writes = &ComponentSet::Intern({});

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				auto &result = *static_cast<std::string *>(out);
				const Label *label = store.Get<Label>(instance);
				if (label == nullptr) {
					result.clear();
					return true;
				}
				if (!label->Rich) {
					result = label->Text;
					return true;
				}

				std::vector<DrawSpan> spans;
				ParseRichText(label->Text, *label, result, spans);
				return true;
			};

			property.Set = [](ecs::Store &, ecs::Entity, const void *) -> bool { return false; };
			return property;
		}

		// Why `OpenTypeFeatures` selected nothing, or empty when it was accepted.
		//
		// The words are Roblox's.
		PropertyDescriptor OpenTypeFeaturesErrorField() {
			PropertyDescriptor property;
			property.Name = core::Name("OpenTypeFeaturesError");
			property.Type = PropertyType::String;
			property.Size = sizeof(std::string);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ComponentSet::Intern({Components::Of<LabelShaping>()});
			property.Writes = &ComponentSet::Intern({});

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				auto &result = *static_cast<std::string *>(out);
				result.clear();
				const LabelShaping *shaping = store.Get<LabelShaping>(instance);
				if (shaping == nullptr) return true;
				switch (ParseTextFeatures(shaping->OpenTypeFeatures).Status) {
				case TextFeatureStatus::Ok:
					break;
				case TextFeatureStatus::Malformed:
					result = "Failed to parse features.";
					break;
				case TextFeatureStatus::Partial:
					result = "Partial feature enabling not supported.";
					break;
				}
				return true;
			};

			property.Set = [](ecs::Store &, ecs::Entity, const void *) -> bool { return false; };
			return property;
		}

		// What the local pointer is doing to an element. Always `Idle` where no
		// viewer routes a pointer, as on a server.
		PropertyDescriptor GuiStateField() {
			PropertyDescriptor property;
			property.Name = core::Name("GuiState");
			property.Type = PropertyType::Enum;
			property.EnumName = EnumNameOf<GuiState>();
			property.Size = sizeof(core::Name);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.Reads =
				&ComponentSet::Intern({Components::Of<Element>(), Components::Of<PointerInteraction>()});
			property.Writes = &ComponentSet::Intern({});

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Element *element = store.Get<Element>(instance);
				const ecs::Entity service = GuiServiceOf(store);
				const auto *pointer =
					service != ecs::NULL_ENTITY ? store.Get<PointerInteraction>(service) : nullptr;
				GuiState state = GuiState::Idle;
				if (element != nullptr && !element->Interactable) {
					state = GuiState::NonInteractable;
				} else if (pointer != nullptr && pointer->Pressed == instance) {
					state = GuiState::Press;
				} else if (pointer != nullptr && pointer->Hovered == instance) {
					state = GuiState::Hover;
				}
				*static_cast<core::Name *>(out) =
					ecs::EnumTable::MemberAt(EnumNameOf<GuiState>(), static_cast<size_t>(state));
				return true;
			};

			property.Set = [](ecs::Store &, ecs::Entity, const void *) -> bool { return false; };
			return property;
		}

		// Whether this machine holds the texture `Image` names.
		PropertyDescriptor ImageLoadedField() {
			PropertyDescriptor property;
			property.Name = core::Name("IsLoaded");
			property.Type = PropertyType::Bool;
			property.Size = sizeof(bool);
			property.Kind = PropertyKind::Computed;
			property.Writable = false;
			property.Reads = &ComponentSet::Intern({Components::Of<Picture>()});
			property.Writes = &ComponentSet::Intern({});

			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Picture *picture = store.Get<Picture>(instance);
				*static_cast<bool *>(out) = picture != nullptr && IsImageLoaded(store, picture->Image);
				return true;
			};

			property.Set = [](ecs::Store &, ecs::Entity, const void *) -> bool { return false; };
			return property;
		}

		// The position in a video. Assigning it seeks: the write moves
		// `VideoPlayback::Seeks`, which is how the player tells it from its own.
		PropertyDescriptor VideoTimePositionField() {
			PropertyDescriptor property = DerivedField<&VideoPlayback::TimePosition>("TimePosition");
			property.Writable = true;
			property.Writes = property.Reads;

			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const double seconds = *static_cast<const double *>(value);
				if (!std::isfinite(seconds)) return false;
				const VideoPlayback *held = store.Get<VideoPlayback>(instance);
				VideoPlayback playback = held != nullptr ? *held : VideoPlayback{};
				playback.TimePosition = std::max(0.0, seconds);
				if (playback.IsLoaded) {
					playback.TimePosition = std::min(playback.TimePosition, playback.TimeLength);
				}
				playback.Seeks++;
				store.Set(instance, playback);
				return true;
			};
			return property;
		}

		// `AutoLocalize` and `RootLocalizationTable`. An element without the row
		// answers the defaults, and the first write adds it.
		template <auto Member> PropertyDescriptor LocalizationScopeField(std::string_view name) {
			using Value = typename MemberOf<decltype(Member)>::Value;
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = std::is_same_v<Value, bool> ? PropertyType::Bool : PropertyType::Reference;
			property.Size = sizeof(Value);
			property.Kind = PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<LocalizationScope>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
				const LocalizationScope *scope = store.Get<LocalizationScope>(instance);
				*static_cast<Value *>(out) = scope != nullptr ? scope->*Member : LocalizationScope{}.*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
				const LocalizationScope *held = store.Get<LocalizationScope>(instance);
				LocalizationScope scope = held != nullptr ? *held : LocalizationScope{};
				scope.*Member = *static_cast<const Value *>(value);
				store.Set(instance, scope);
				return true;
			};
			if constexpr (std::is_same_v<Value, ecs::Entity>) {
				property.ReferenceClass = core::Name("LocalizationTable");
				property.Nullable = true;
				property.GetStoredReference = property.Get;
				property.PrepareStoredReference =
					[](ecs::Store &store, ecs::Entity instance, ecs::Entity) -> ecs::Entity * {
					LocalizationScope *scope = store.GetMutable<LocalizationScope>(instance);
					return scope == nullptr ? nullptr : &scope->RootLocalizationTable;
				};
			}
			return property;
		}

		// Every class this module registers, in registration order.
		//
		// **One list, read by three callers** - the registration below, the
		// `GuiClassNames` accessor a palette and the manifest use, and
		// `gui/tests/Registration.cpp`. A class added to the tree and not to
		// this array fails that test, which is what makes the list a contract
		// rather than documentation.
		constexpr std::string_view CLASS_NAMES[] = {
			"GuiBase",
			"GuiBase2d",
			"GuiObject",
			"Frame",
			"CanvasGroup",
			"ScrollingFrame",
			"NodeCanvas",
			"NodeCanvasNode",
			"NodeCanvasGroup",
			"NodeCanvasPort",
			"NodeCanvasLink",
			"NodeCanvasWaypoint",
			"NodeCanvasWidget",
			"GuiButton",
			"TextButton",
			"ImageButton",
			"GuiLabel",
			"TextLabel",
			"ImageLabel",
			"TextBox",
			"ViewportFrame",
			"VideoFrame",
			"LayerCollector",
			"ScreenGui",
			"SurfaceGui",
			"BillboardGui",
			"PluginGui",
			"DockWidgetPluginGui",
			"UIBase",
			"UIComponent",
			"UILayout",
			"UIListLayout",
			"UIGridLayout",
			"UITableLayout",
			"UIPageLayout",
			"UIConstraint",
			"UIAspectRatioConstraint",
			"UISizeConstraint",
			"UITextSizeConstraint",
			"UIPadding",
			"UICorner",
			"UIStroke",
			"UIScale",
			"UIFlexItem",
			"UIGradient",
			"UIDragDetector",
			"UIMask",
			"UIBinding",
			"UIModalScope",
			"UIAnimation",
			"UIVirtualCollection",
			"UITheme",
			"UIStyle",
			"GuiService",

			// The 3D branch. `GuiBase3d` and `PVAdornment` are abstract in
			// Roblox and are listed because a script may `:IsA` either.
			"GuiBase3d",
			"PVAdornment",
			"SelectionBox",
			"SelectionSphere",
			"HandleAdornment",
			"BoxHandleAdornment",
			"SphereHandleAdornment",
			"CylinderHandleAdornment",
			"LineHandleAdornment",
			"ConeHandleAdornment",
			"Handles",
			"ArcHandles",

			// Roblox's `Highlight` is an `Instance` rather than a `GuiBase3d`,
			// and is listed here because this module owns it.
			"Highlight",
		};

		// What each property does, shown when Studio's name cell is hovered.
		// One table per declaring class, applied by `BuildTree` after the
		// declarations. A table shared by sibling classes is applied to each.
		constexpr ecs::PropertyDoc GUI_BASE_2D_PROPERTY_DOCS[] = {
			{"AbsolutePosition", "Top-left corner the layout resolved, in canvas pixels. Read-only."},
			{"AbsoluteSize", "Size the layout resolved, in canvas pixels. Read-only."},
			{"AbsoluteRotation",
			 "Total clockwise rotation including every ancestor's, in degrees. Read-only."},
			{"AutoLocalize",
			 "Whether text inside this element with no LocalizationKey is translated by matching what it "
			 "says. False on any ancestor turns it off."},
			{"RootLocalizationTable",
			 "A LocalizationTable searched before the world's own for text inside this element."},
		};

		constexpr ecs::PropertyDoc GUI_OBJECT_PROPERTY_DOCS[] = {
			{"Position", "Where the anchor point sits in the parent, as scale of its size plus pixels."},
			{"Size", "Size as scale of the parent's size plus pixels."},
			{"AnchorPoint",
			 "Which point Position places, as a fraction of own size; (0.5, 0.5) is the centre."},
			{"Rotation", "Clockwise rotation about the centre, in degrees. Does not change layout."},
			{"ZIndex", "Draw order among siblings; higher draws on top."},
			{"LayoutOrder", "Sort key a parent's layout uses when its SortOrder is LayoutOrder."},
			{"Visible", "Whether this element and everything under it is drawn."},
			{"ClipsDescendants", "Cuts what children draw to this element's rectangle."},
			{"Active",
			 "Stops pointer input here instead of passing it to what is behind; buttons always do."},
			{"Selectable", "Whether gamepad or keyboard selection may land on this element."},
			{"Interactable",
			 "Whether the element reacts to the pointer; off greys a button out but still swallows clicks."},
			{"GuiState",
			 "What this viewer's pointer is doing to it: Idle, Hover, Press or NonInteractable. Read-only."},
			{"NextSelectionUp", "Element selection moves to on up; empty lets geometry decide."},
			{"NextSelectionDown", "Element selection moves to on down; empty lets geometry decide."},
			{"NextSelectionLeft", "Element selection moves to on left; empty lets geometry decide."},
			{"NextSelectionRight", "Element selection moves to on right; empty lets geometry decide."},
			{"SelectionImageObject",
			 "GuiObject drawn over this element while selected; empty uses the default highlight."},
			{"SelectionOrder", "Priority when selection starts from nothing; lower is picked first."},
			{"SizeConstraint",
			 "Which parent axes a scale resolves against; RelativeXX uses the parent's width for both."},
			{"AutomaticSize", "Which axes grow to fit the content."},
			{"BackgroundColor3", "Fill colour of the element's box."},
			{"BackgroundTransparency", "How see-through the fill is, 0 solid to 1 invisible."},
			{"BorderColor3", "Outline colour."},
			{"BorderSizePixel", "Outline thickness, in pixels; 0 draws none."},
			{"BorderMode", "Whether the outline grows outward, straddles the edge or eats inward."},
		};

		// On TextButton, TextLabel and TextBox alike.
		constexpr ecs::PropertyDoc TEXT_PROPERTY_DOCS[] = {
			{"Text", "The string shown; read as markup when RichText is on."},
			{"LocalizationKey", "Catalogue key looked up in the viewer's locale; Text is the fallback."},
			{"LocalizationArgumentCount", "How many localization arguments the message uses, 0 to 8."},
			{"TextColor3", "Glyph colour."},
			{"TextTransparency", "How see-through the glyphs are, 0 solid to 1 invisible."},
			{"TextSize",
			 "Height of one line of text, in pixels. With TextScaled on it is the largest size tried."},
			{"TextWrapped", "Breaks long text onto further lines."},
			{"TextScaled",
			 "Wraps and shrinks the text until it fits inside the padding, with TextSize as the largest "
			 "size."},
			{"TextStrokeColor3", "Colour of the outline drawn behind the glyphs."},
			{"TextStrokeTransparency", "How see-through the glyph outline is; 1, the default, draws none."},
			{"LineHeight", "Distance between lines as a multiple of TextSize."},
			{"MaxVisibleGraphemes", "How many characters are shown, counted as codepoints; -1 shows all."},
			{"RichText", "Reads Text as markup tags rather than literal characters."},
			{"ContentText", "Text with its markup stripped, as a person sees it. Read-only."},
			{"TextBounds", "Room the text takes at its drawn size, in pixels. Read-only."},
			{"TextFits", "Whether the text fits inside the element. Read-only."},
			{"Font", "Font face by role: Regular, Bold, Italic or Code."},
			{"TextXAlignment", "Horizontal placement of the text inside the element."},
			{"TextYAlignment", "Vertical placement of the text inside the element."},
			{"TextTruncate", "What happens to text that still does not fit; AtEnd cuts it off at the end."},
			{"TextDirection", "Base reading direction; Auto takes it from the first strong character."},
			{"OpenTypeFeatures",
			 "Comma-separated OpenType features to shape with, such as zero, ss03, -kern."},
			{"OpenTypeFeaturesError", "Why OpenTypeFeatures was refused; empty when accepted. Read-only."},
		};

		constexpr ecs::PropertyDoc TEXT_BOX_PROPERTY_DOCS[] = {
			{"PlaceholderText", "Shown while the text is empty."},
			{"PlaceholderColor3", "Colour of the placeholder text."},
			{"ClearTextOnFocus", "Empties the text when the box takes focus."},
			{"MultiLine", "Return inserts a line break instead of releasing focus."},
			{"TextEditable", "Whether a person may type into the box."},
			{"Password", "Draws every character as an asterisk and keeps the text out of accessibility."},
			{"CursorPosition", "Caret position in characters, starting at 1; -1 while unfocused."},
			{"SelectionStart", "Where the selection started, counted like CursorPosition; -1 for none."},
		};

		// On ImageButton and ImageLabel alike.
		constexpr ecs::PropertyDoc IMAGE_PROPERTY_DOCS[] = {
			{"Image", "Content id of the image shown."},
			{"ImageColor3", "Tint multiplied into the image; white leaves it unchanged."},
			{"ImageTransparency", "How see-through the image is, 0 solid to 1 invisible."},
			{"SliceCenter",
			 "Nine-slice centre rectangle, in image pixels. Read only when ScaleType is Slice."},
			{"SliceScale", "Magnification of the nine-slice corners."},
			{"TileSize", "Size of one tile, as scale of the element plus pixels. Read only for Tile."},
			{"ImageRectOffset", "Top-left of the sampled part of the image, in image pixels."},
			{"ImageRectSize", "Size of the sampled part of the image, in image pixels; 0 uses all of it."},
			{"ScaleType", "How the image fills the element: Stretch, Slice, Tile, Fit or Crop."},
			{"ResampleMode", "Texel filtering when drawn at another size; Pixelated keeps hard edges."},
			{"Shader",
			 "ShaderScript or built-in shader that samples and colours the image; empty uses the default."},
			{"IsLoaded", "Whether this machine holds the image and can draw it. Read-only."},
		};

		constexpr ecs::PropertyDoc IMAGE_BUTTON_PROPERTY_DOCS[] = {
			{"HoverImage", "Image shown under the pointer; empty keeps Image."},
			{"PressedImage", "Image shown while the button is held; empty keeps Image."},
		};

		constexpr ecs::PropertyDoc GUI_BUTTON_PROPERTY_DOCS[] = {
			{"AutoButtonColor", "Shifts the background colour on hover, and further on press."},
			{"Modal", "While the button shows, the mouse is not locked unless the right button is down."},
			{"Selected", "Whether this button is GuiService.SelectedObject; writing it selects or clears."},
		};

		constexpr ecs::PropertyDoc SCROLLING_FRAME_PROPERTY_DOCS[] = {
			{"CanvasSize", "Scrollable area, as scale of the frame's size plus pixels."},
			{"CanvasPosition", "How far the canvas is scrolled, in pixels."},
			{"ScrollBarThickness", "Scroll bar width, in pixels; 0 hides the bars."},
			{"ScrollBarImageColor3", "Scroll bar colour."},
			{"ScrollBarImageTransparency", "How see-through the bars are, 0 solid to 1 invisible."},
			{"ScrollingEnabled", "Whether wheel and drag scroll; scripts can still set CanvasPosition."},
			{"TopImage", "Image for the bar's top cap; with no images the bar is a plain rounded strip."},
			{"MidImage", "Image stretched along the bar between its caps."},
			{"BottomImage", "Image for the bar's bottom cap."},
			{"ScrollingDirection", "Which axes may scroll: X, Y or XY."},
			{"AutomaticCanvasSize",
			 "Which canvas axes grow to fit the content, with CanvasSize as the smallest extent."},
			{"ElasticBehavior", "Whether a drag may pull the canvas past its end before it springs back."},
			{"HorizontalScrollBarInset",
			 "Whether the horizontal bar takes room from the content: never, while shown, or always."},
			{"VerticalScrollBarInset",
			 "Whether the vertical bar takes room from the content: never, while shown, or always."},
			{"VerticalScrollBarPosition", "Which side the vertical bar sits on."},
			{"AbsoluteCanvasSize", "Scrollable extent the layout resolved, in pixels. Read-only."},
			{"AbsoluteWindowSize", "Visible extent after bar insets, in pixels. Read-only."},
		};

		constexpr ecs::PropertyDoc NODE_CANVAS_PROPERTY_DOCS[] = {
			{"CanvasPosition", "Canvas coordinate shown at the top-left corner; panning moves it."},
			{"Zoom", "View scale, kept between MinimumZoom and MaximumZoom."},
			{"MinimumZoom", "Lowest zoom a person can reach."},
			{"MaximumZoom", "Highest zoom a person can reach."},
			{"GridSize", "Spacing between background grid marks, in canvas pixels."},
			{"GridVisible", "Draws the background grid."},
			{"SnapToGrid", "Dragged and resized nodes land on the grid."},
			{"GridStyle", "Grid drawn as dots at each point or as lines."},
			{"GridColor3", "Colour of the grid marks; every fourth mark draws stronger."},
			{"GridTransparency", "How see-through the grid marks are, 0 solid to 1 invisible."},
			{"SelectionColor3", "Outline and glow colour of a selected node with no accent of its own."},
		};

		constexpr ecs::PropertyDoc NODE_CANVAS_NODE_PROPERTY_DOCS[] = {
			{"NodeId", "Stable id that links and groups use to find this node."},
			{"NodeType", "Node type name that picks its editor presentation."},
			{"Title", "Text shown in the header."},
			{"Enabled", "Whether the graph's runtime executes this node."},
			{"BypassMode", "Bypass passes BypassInput straight to BypassOutput instead of running the node."},
			{"BypassInput", "Input port forwarded while bypassed."},
			{"BypassOutput", "Output port that receives the bypassed input."},
			{"MinimumSize", "Smallest node size, in canvas pixels."},
			{"Resizable", "Whether a person may resize the node in the editor."},
			{"InputPortLayout",
			 "How ports without manual positions are placed; Rows lays out the whole node."},
			{"State", "Run state shown as the outline colour; Idle draws none."},
			{"Progress", "Fill of the progress bar along the bottom edge, 0 to 1; negative hides it."},
			{"StatusText", "One line under the node, coloured by State; empty draws nothing."},
			{"AccentColor3", "Node colour for its icon, progress fill and selected or running outline."},
			{"TitleColor3", "Title text colour."},
			{"Icon", "Built-in icon name or image content id in the header; empty draws none."},
			{"Subtitle", "One line under the header, in code type."},
			{"Footer", "One dim line along the bottom."},
			{"Badge", "Short tag beside the title, such as a timing."},
			{"CornerRadius", "Body corner radius, in canvas pixels; a UICorner child overrides it."},
			{"ShowHeader", "Draws the header row: icon, title, badge and state glyph."},
			{"Collapsed", "Draws only the header, with every port on that row."},
		};

		constexpr ecs::PropertyDoc NODE_CANVAS_GROUP_PROPERTY_DOCS[] = {
			{"GroupId", "Stable id of this group."},
			{"Title", "Caption drawn on the group."},
			{"Padding", "Inset between the group border and its nodes, in canvas pixels."},
			{"Layout",
			 "How the rectangle follows its nodes: Manual, AroundEdge with Padding, or SmallestSpace."},
		};

		constexpr ecs::PropertyDoc NODE_CANVAS_PORT_PROPERTY_DOCS[] = {
			{"PortId", "Port id, unique among the node's ports of the same direction."},
			{"ValueType", "Value type name checked for compatibility when linking."},
			{"Direction", "Whether the port takes a value in or sends one out."},
			{"Edge", "Node edge the port is drawn on when it has no manual position."},
			{"MaxConnections", "Most links the port keeps; 0 allows any and 1 replaces the old link."},
			{"Label", "Text beside the dot; empty shows the port id."},
			{"Shape", "Dot shape: circle, square or diamond."},
			{"ShowLabel", "Draws the label."},
		};

		constexpr ecs::PropertyDoc NODE_CANVAS_LINK_PROPERTY_DOCS[] = {
			{"FromNode", "Id of the node the link starts at."},
			{"FromPort", "Id of the port the link starts at."},
			{"FromDirection", "Direction the start port must have when the link is validated."},
			{"ToNode", "Id of the node the link ends at."},
			{"ToPort", "Id of the port the link ends at."},
			{"ToDirection", "Direction the end port must have when the link is validated."},
			{"LineColor3", "Wire colour."},
			{"LineTransparency", "How see-through the wire is, 0 solid to 1 invisible."},
			{"LineThickness", "Wire width, in display pixels."},
			{"Route", "Wire path: bezier curve, straight or orthogonal."},
			{"Dashed", "Draws the wire dashed."},
			{"ShowInsertButton", "Shows a + on the wire that fires the canvas's InsertRequested."},
			{"BlendPortColors", "Fades the wire from its output port's colour to its input port's."},
			{"ValueText", "Value travelling the wire, shown as a tag; written by a runner."},
			{"ShowValue", "Draws ValueText."},
		};

		constexpr ecs::PropertyDoc NODE_CANVAS_WAYPOINT_PROPERTY_DOCS[] = {
			{"Position", "Point the wire is routed through, in canvas coordinates."},
			{"ShowValue", "Shows the link's ValueText at this point."},
		};

		constexpr ecs::PropertyDoc NODE_CANVAS_WIDGET_PROPERTY_DOCS[] = {
			{"Kind", "What the control edits and how it draws, such as Slider, Toggle or Dropdown."},
			{"Key", "Stable key a script reads the value by, such as a parameter name."},
			{"Caption", "Name drawn on the left of the row."},
			{"Value", "Slider or number value."},
			{"Minimum", "Lowest Value."},
			{"Maximum", "Highest Value."},
			{"Step", "Increment Value snaps to; 0 does not snap."},
			{"Precision", "Decimal places a number shows, 0 to 6."},
			{"Checked", "A toggle's state."},
			{"Text", "Text field value, or the chosen dropdown option."},
			{"Color", "Colour value."},
			{"Options", "Dropdown options, one per line."},
			{"TextColor3", "Colour of the value text."},
			{"TextSize", "Size of the value text, in pixels."},
		};

		constexpr ecs::PropertyDoc CANVAS_GROUP_PROPERTY_DOCS[] = {
			{"GroupColor3", "Tint multiplied into the whole subtree."},
			{"GroupTransparency",
			 "Fades the subtree as one image, 0 solid to 1 invisible, so overlaps do not show."},
		};

		constexpr ecs::PropertyDoc UI_MASK_PROPERTY_DOCS[] = {
			{"CornerRadius", "Corner radius of the rounded clip, as scale of the parent plus pixels."},
			{"Enabled", "Whether the mask clips the parent and its subtree."},
		};

		constexpr ecs::PropertyDoc VIDEO_FRAME_PROPERTY_DOCS[] = {
			{"Video", "Content id of the MPEG-1 video shown."},
			{"Volume", "Loudness of the sound track, 1 as recorded, 0 to 10."},
			{"Looped", "Starts again when it ends."},
			{"Playing",
			 "Whether it is playing. A server write reaches every client; a client's own write stays there."},
			{"TimePosition", "Position in the video, in seconds; assigning it seeks. Local to this machine."},
			{"TimeLength", "Length of the video, in seconds; 0 until it has loaded. Read-only."},
			{"Resolution", "The video's own size, in pixels; 0 until it has loaded. Read-only."},
			{"IsLoaded", "Whether this machine holds the video and can play it. Read-only."},
		};

		constexpr ecs::PropertyDoc VIEWPORT_FRAME_PROPERTY_DOCS[] = {
			{"CurrentCamera", "Camera the frame renders from; empty renders nothing."},
			{"Ambient", "Ambient light colour inside the frame."},
			{"LightColor", "Colour of the frame's own directional light."},
			{"LightDirection", "Direction of that light, in the frame's own space."},
			{"ImageColor3", "Tint multiplied into the rendered image."},
			{"ImageTransparency", "How see-through the rendered image is, 0 solid to 1 invisible."},
			{"ResolutionScale", "Render target scale against the frame's size; clamped to device limits."},
			{"UpdateMode",
			 "When the frame renders again: on change, every frame, at a fixed rate, or manually."},
			{"UpdateEveryFrames", "Frames between renders when UpdateMode is FixedRate."},
			{"InvalidationRevision", "Change this number to request a new render when UpdateMode is Manual."},
			{"PhysicsEnabled", "Makes the frame the root of its own physics world."},
		};

		constexpr ecs::PropertyDoc LAYER_COLLECTOR_PROPERTY_DOCS[] = {
			{"Enabled", "Whether this collector and its subtree are drawn."},
			{"DisplayOrder", "Which collector draws on top; higher draws later."},
			{"ResetOnSpawn", "Rebuilds the tree when the player respawns."},
			{"ZIndexBehavior", "Whether ZIndex orders siblings only or compares across the whole collector."},
			{"ReferenceResolution", "Design canvas size, in pixels; 0 on an axis uses the available canvas."},
			{"ScaleMode", "How ReferenceResolution maps to the screen: Stretch, Fit, Fill, Integer or None."},
			{"Theme", "UITheme whose tokens style this collector's tree."},
		};

		constexpr ecs::PropertyDoc SCREEN_GUI_PROPERTY_DOCS[] = {
			{"ClipToDeviceSafeArea",
			 "Cuts contents at the device's safe area. Without it they may run under a cutout."},
			{"IgnoreGuiInset",
			 "Reaches under a host's top bar: writing true turns ScreenInsets from CoreUISafeInsets to "
			 "DeviceSafeInsets, and false turns it back."},
			{"SafeAreaCompatibility",
			 "Whether an element covering the safe area draws its background over the whole screen."},
			{"ScreenInsets", "Which part of the screen it covers: all of it, or clear of cutouts and bars."},
		};

		constexpr ecs::PropertyDoc SURFACE_GUI_PROPERTY_DOCS[] = {
			{"Adornee", "Part it is drawn on; empty uses the parent."},
			{"PixelsPerStud", "Canvas pixels per metre when SizingMode is PixelsPerStud."},
			{"CanvasSize", "Canvas size, in pixels, when SizingMode is FixedSize."},
			{"AlwaysOnTop", "Draws over geometry in front of it."},
			{"LightInfluence", "How much scene lighting tints it, 0 fullbright to 1 fully lit."},
			{"Brightness", "Multiplier on the fullbright part of the colour."},
			{"ZOffset", "Extra distance the canvas floats off the face, in metres."},
			{"MaxDistance", "Beyond this many metres from the camera it is not drawn; 0 means no limit."},
			{"ClipsDescendants", "Cuts what the subtree draws to the canvas."},
			{"Active", "Whether a pointer in the world can land on it."},
			{"ToolPunchThroughDistance",
			 "How near the character must be, in metres, for a click to press this instead of using the held "
			 "Tool; 0 always uses the Tool."},
			{"Face", "Which face of the part it is on."},
			{"SizingMode", "Whether the canvas is CanvasSize pixels or the face size times PixelsPerStud."},
		};

		constexpr ecs::PropertyDoc BILLBOARD_GUI_PROPERTY_DOCS[] = {
			{"Adornee", "Part it hangs off; empty uses the parent."},
			{"PlayerToHideFrom", "Player who does not see it; empty shows it to everyone."},
			{"Size", "Billboard size; scale is in metres and offset in pixels."},
			{"StudsOffset", "Offset in the camera's own axes, in metres."},
			{"StudsOffsetWorldSpace", "Offset in world axes, in metres."},
			{"ExtentsOffset", "Offset in multiples of the adornee's size, in the adornee's axes."},
			{"ExtentsOffsetWorldSpace", "Offset in multiples of the adornee's size, in world axes."},
			{"SizeOffset",
			 "Shift in multiples of the billboard's own size; (0, 0) centres it on the anchor."},
			{"AlwaysOnTop", "Draws over geometry in front of it."},
			{"LightInfluence", "How much scene lighting tints it, 0 fullbright to 1 fully lit."},
			{"Brightness", "Multiplier on the fullbright part of the colour."},
			{"MaxDistance", "Beyond this many metres from the camera it is not drawn; 0 means no limit."},
			{"DistanceStep",
			 "Rounds the distance used for sizing to this many metres, so size changes in steps."},
			{"ClipsDescendants", "Cuts what the subtree draws to the canvas."},
			{"Active", "Whether a pointer in the world can land on it."},
			{"CurrentDistance",
			 "Distance from the camera that last placed it, in metres; 0 before any did. Read-only."},
		};

		constexpr ecs::PropertyDoc UI_PADDING_PROPERTY_DOCS[] = {
			{"PaddingTop", "Space inside the top edge, as scale of the parent's size plus pixels."},
			{"PaddingBottom", "Space inside the bottom edge, as scale of the parent's size plus pixels."},
			{"PaddingLeft", "Space inside the left edge, as scale of the parent's size plus pixels."},
			{"PaddingRight", "Space inside the right edge, as scale of the parent's size plus pixels."},
		};

		constexpr ecs::PropertyDoc UI_LIST_LAYOUT_PROPERTY_DOCS[] = {
			{"Padding", "Space between one child and the next, as scale plus pixels."},
			{"Wraps", "Starts a new line instead of overflowing the fill axis."},
			{"FillDirection", "Whether children stack horizontally or vertically."},
			{"HorizontalAlignment", "Where the stack sits horizontally in the parent."},
			{"VerticalAlignment", "Where the stack sits vertically in the parent."},
			{"SortOrder", "What order children are placed in."},
			{"HorizontalFlex", "How spare horizontal room is spent: none, growing children, or spacing."},
			{"VerticalFlex", "How spare vertical room is spent: none, growing children, or spacing."},
			{"ItemLineAlignment", "Where each child sits across its line; Automatic follows the alignment."},
		};

		constexpr ecs::PropertyDoc UI_GRID_LAYOUT_PROPERTY_DOCS[] = {
			{"CellSize", "Size of each cell, as scale of the parent plus pixels."},
			{"CellPadding", "Space between cells, as scale plus pixels."},
			{"FillDirectionMaxCells",
			 "Cells before wrapping to the next line; 0 fits as many as the parent holds."},
			{"FillDirection", "Whether cells fill along rows or down columns first."},
			{"StartCorner", "Corner the fill starts from."},
			{"HorizontalAlignment", "Where the grid sits horizontally in the parent."},
			{"VerticalAlignment", "Where the grid sits vertically in the parent."},
			{"SortOrder", "What order children are placed in."},
		};

		constexpr ecs::PropertyDoc UI_TABLE_LAYOUT_PROPERTY_DOCS[] = {
			{"Padding", "Space between rows and between cells, as scale plus pixels."},
			{"FillEmptySpaceColumns", "Shares spare width among the columns instead of ending short."},
			{"FillEmptySpaceRows", "Shares spare height among the rows instead of ending short."},
			{"FillDirection",
			 "Whether the parent's children are rows stacked down or columns stacked across."},
			{"HorizontalAlignment", "Where the table sits horizontally in the parent."},
			{"VerticalAlignment", "Where the table sits vertically in the parent."},
			{"SortOrder", "What order rows and cells are placed in."},
		};

		constexpr ecs::PropertyDoc UI_PAGE_LAYOUT_PROPERTY_DOCS[] = {
			{"CurrentPage", "Child page shown; empty shows the first. Setting it moves to that page."},
			{"Padding", "Space between pages along the fill direction, as scale plus pixels."},
			{"Circular", "Wraps the strip so the last page's neighbour is the first."},
			{"FillDirection", "Which way the pages are stacked."},
			{"SortOrder", "What order the pages are in."},
			{"Animated", "Slides to a new page instead of cutting."},
			{"TweenTime", "Slide duration, in seconds; 0 or less cuts."},
			{"EasingStyle", "Curve the slide follows."},
			{"EasingDirection", "Which end of the curve is eased."},
		};

		constexpr ecs::PropertyDoc UI_ASPECT_PROPERTY_DOCS[] = {
			{"AspectRatio", "Width divided by height that the parent is held to."},
			{"AspectType",
			 "FitWithinMaxSize is the largest shape inside the parent's size; ScaleWithParentSize keeps "
			 "DominantAxis."},
			{"DominantAxis", "Which axis ScaleWithParentSize keeps; the other is derived from it."},
		};

		constexpr ecs::PropertyDoc UI_SIZE_PROPERTY_DOCS[] = {
			{"MinSize", "Smallest size the parent may resolve to, in pixels."},
			{"MaxSize", "Largest size the parent may resolve to, in pixels."},
		};

		constexpr ecs::PropertyDoc UI_TEXT_SIZE_PROPERTY_DOCS[] = {
			{"MinTextSize", "Smallest text size a scaled label may pick, in pixels."},
			{"MaxTextSize", "Largest text size a scaled label may pick, in pixels."},
		};

		constexpr ecs::PropertyDoc UI_CORNER_PROPERTY_DOCS[] = {
			{"CornerRadius", "Corner radius, as scale of the parent's smaller side plus pixels."},
		};

		constexpr ecs::PropertyDoc UI_STROKE_PROPERTY_DOCS[] = {
			{"Color", "Outline colour."},
			{"Thickness", "Outline width, in pixels or scaled per StrokeSizingMode."},
			{"Transparency",
			 "How see-through the outline is, 0 solid to 1 invisible, independent of the parent."},
			{"Enabled", "Whether the outline is drawn."},
			{"ApplyStrokeMode",
			 "Outlines the rectangle (Border) or the content, such as text glyphs (Contextual)."},
			{"LineJoinMode", "How corners are turned: Round, Bevel or Miter."},
			{"StrokeSizingMode", "Whether Thickness is pixels or a fraction of the element's smaller side."},
			{"ZIndex", "Paint order among the parent's other UIStrokes; higher is in front."},
		};

		constexpr ecs::PropertyDoc UI_SCALE_PROPERTY_DOCS[] = {
			{"Scale", "Multiplier on the parent and everything inside it, text and offsets included."},
		};

		constexpr ecs::PropertyDoc UI_GRADIENT_PROPERTY_DOCS[] = {
			{"Color", "Colour ramp multiplied into what the parent draws."},
			{"Transparency", "Transparency ramp added to the parent's own."},
			{"Offset", "Slides the ramp, in multiples of the parent's size."},
			{"Rotation", "Clockwise rotation of the ramp, in degrees; 0 runs left to right."},
			{"Enabled", "Whether the ramp is applied."},
		};

		constexpr ecs::PropertyDoc UI_DRAG_DETECTOR_PROPERTY_DOCS[] = {
			{"BoundingUI", "Element the dragged one is kept inside; empty for no bound."},
			{"DragAxis", "Direction a TranslateLine drag runs along; only its direction matters."},
			{"MinDragTranslation",
			 "Furthest the element may move left and up from the drag start, in pixels."},
			{"MaxDragTranslation",
			 "Furthest the element may move right and down from the drag start, in pixels."},
			{"Enabled", "Whether dragging works."},
			{"DragStyle", "What a drag does: move freely, along a line, rotate, or leave it to a script."},
			{"ResponseStyle",
			 "Whether the drag writes Position's offset or scale, or leaves it to a script."},
		};

		constexpr ecs::PropertyDoc UI_BINDING_PROPERTY_DOCS[] = {
			{"SourcePath", "Relative path to the instance whose attribute is read."},
			{"Attribute", "Attribute read from the source."},
			{"Target", "Property on the parent that receives the value."},
			{"Fallback", "Value used when the source or attribute cannot be resolved."},
			{"Value", "Last resolved text value. Read-only."},
			{"Valid", "Whether Value came from a valid source. Read-only."},
		};

		constexpr ecs::PropertyDoc UI_MODAL_SCOPE_PROPERTY_DOCS[] = {
			{"Enabled", "Keeps pointer, focus and selection inside the parent's subtree."},
		};

		constexpr ecs::PropertyDoc UI_ANIMATION_PROPERTY_DOCS[] = {
			{"StartTime",
			 "Timeline time playback began, in seconds; negative starts on the first local sample."},
			{"Playing", "Whether the clip advances from StartTime."},
		};

		constexpr ecs::PropertyDoc UI_VIRTUAL_COLLECTION_PROPERTY_DOCS[] = {
			{"ItemCount", "Total number of source items, including those outside the current page."},
			{"FixedExtent", "Height of each record under the Fixed extent policy, in pixels."},
			{"Revision", "Source revision that produced the current page."},
		};

		constexpr ecs::PropertyDoc UI_FLEX_ITEM_PROPERTY_DOCS[] = {
			{"GrowRatio",
			 "Share of spare room this element takes against its siblings, when FlexMode is Custom."},
			{"ShrinkRatio", "Share of an overflow this element absorbs, when FlexMode is Custom."},
			{"FlexMode", "Preset grow and shrink behaviour, or Custom to use the two ratios."},
			{"ItemLineAlignment", "Where this element sits across its line, overriding the layout's."},
		};

		constexpr ecs::PropertyDoc PV_ADORNMENT_PROPERTY_DOCS[] = {
			{"Adornee", "What it is drawn around; empty uses the parent."},
			{"Color3", "Adornment colour."},
			{"Transparency", "How see-through it is, 0 solid to 1 invisible."},
			{"Visible", "Whether it is drawn."},
			{"AlwaysOnTop", "Draws over the world instead of being hidden by it."},
			{"ZIndex", "Draw order among adornments; higher draws on top."},
			{"InteractionEnabled", "Whether the adornment receives pointer hit tests."},
		};

		constexpr ecs::PropertyDoc HIGHLIGHT_PROPERTY_DOCS[] = {
			{"Adornee", "What it covers, with everything under it; empty uses the parent."},
			{"Enabled", "Whether it is drawn."},
			{"FillColor", "Tint laid over the adornee's surfaces."},
			{"FillTransparency", "How see-through the tint is, 0 solid to 1 invisible."},
			{"OutlineColor", "Colour of the line around the adornee's silhouette."},
			{"OutlineTransparency", "How see-through the outline is, 0 solid to 1 invisible."},
			{"DepthMode", "AlwaysOnTop draws through what is in front; Occluded is hidden by it."},
		};

		// On SelectionBox and SelectionSphere alike.
		constexpr ecs::PropertyDoc SELECTION_OUTLINE_PROPERTY_DOCS[] = {
			{"LineThickness", "Width of the outline lines, in metres."},
			{"SurfaceColor3", "Colour of the filled faces."},
			{"SurfaceTransparency", "How see-through the filled faces are; 1, the default, omits them."},
		};

		constexpr ecs::PropertyDoc HANDLE_ADORNMENT_PROPERTY_DOCS[] = {
			{"CFrame", "Offset from the adornee's own frame."},
			{"SizeRelativeOffset",
			 "Position offset in multiples of the adornee's half size, so 1 reaches a face."},
		};

		constexpr ecs::PropertyDoc BOX_HANDLE_PROPERTY_DOCS[] = {
			{"Size", "Full width, height and depth, in metres."},
		};

		constexpr ecs::PropertyDoc SPHERE_HANDLE_PROPERTY_DOCS[] = {
			{"Radius", "Radius, in metres."},
		};

		constexpr ecs::PropertyDoc CYLINDER_HANDLE_PROPERTY_DOCS[] = {
			{"Radius", "Outer radius, in metres."},
			{"InnerRadius", "Inner radius, in metres; 0 makes it solid."},
			{"Height", "Length along its local Z axis, in metres."},
			{"Angle", "How much of the circle is drawn, in degrees."},
		};

		constexpr ecs::PropertyDoc LINE_HANDLE_PROPERTY_DOCS[] = {
			{"Length", "Length along its local Z axis, in metres."},
			{"Thickness", "Width of the drawn line, in metres."},
		};

		constexpr ecs::PropertyDoc CONE_HANDLE_PROPERTY_DOCS[] = {
			{"Height", "Length from base to tip, in metres."},
			{"Radius", "Radius of the base, in metres."},
			{"Hollow", "Leaves off the base cap."},
		};

		constexpr ecs::PropertyDoc HANDLES_PROPERTY_DOCS[] = {
			{"Faces", "Bit mask of faces that get a handle, in NormalId order in the low six bits."},
		};

		constexpr ecs::PropertyDoc ARC_HANDLES_PROPERTY_DOCS[] = {
			{"Axes", "Bit mask of rotation rings drawn: X, Y and Z in the low three bits."},
		};

		constexpr ecs::PropertyDoc GUI_SERVICE_PROPERTY_DOCS[] = {
			{"SelectedObject", "Element gamepad or keyboard selection is on; empty for none."},
			{"MenuIsOpen", "Whether a platform menu covers the game; set by the host."},
			{"AutoSelectGuiEnabled", "Lets moving the selection pick an element when nothing is selected."},
			{"TopbarInset", "Strip along the top of the safe area where a top bar sits, in screen pixels."},
		};

		// The node canvas classes start dark, rounded and laid out, so one made
		// by hand in Studio or by `Instance.new` looks like a node editor
		// without a script styling it. Saved instances keep what they saved.
		void RegisterNodeCanvasDefaults(ClassId canvas, ClassId node, ClassId port, ClassId widget) {
			Background canvasBackground;
			canvasBackground.Color = core::Color3{0.0f, 0.0f, 0.0f};
			canvasBackground.BorderSizePixel = 0;
			Classes::Default<Background>(canvas, canvasBackground);

			Background body;
			body.Color = core::Color3{0.075f, 0.078f, 0.090f};
			body.Transparency = 0.0f;
			body.BorderColor = core::Color3{0.19f, 0.20f, 0.22f};
			body.BorderSizePixel = 1;
			body.Border = BorderMode::Inset;
			Classes::Default<Background>(node, body);
			Element nodeElement;
			nodeElement.Size = core::UDim2{0.0f, 240.0f, 0.0f, 96.0f};
			Classes::Default<Element>(node, nodeElement);
			NodeCanvasNode rows;
			rows.InputLayout = InputPortLayout::Rows;
			Classes::Default<NodeCanvasNode>(node, rows);

			Background dot;
			dot.Color = core::Color3{0.55f, 0.58f, 0.62f};
			dot.BorderSizePixel = 0;
			Classes::Default<Background>(port, dot);
			Element portElement;
			portElement.Size = core::UDim2{0.0f, 10.0f, 0.0f, 10.0f};
			portElement.Active = true;
			Classes::Default<Element>(port, portElement);

			Background clear;
			clear.Transparency = 1.0f;
			clear.BorderSizePixel = 0;
			Classes::Default<Background>(widget, clear);
			Element widgetElement;
			widgetElement.Size = core::UDim2{0.0f, 200.0f, 0.0f, 24.0f};
			widgetElement.Active = true;
			Classes::Default<Element>(widget, widgetElement);
			Label value;
			value.Color = core::Color3{0.91f, 0.93f, 0.95f};
			value.Size = 12;
			value.XAlignment = TextXAlignment::Right;
			value.Truncate = TextTruncate::AtEnd;
			Classes::Default<Label>(widget, value);
			Entry field;
			field.ClearTextOnFocus = false;
			field.TextEditable = false;
			Classes::Default<Entry>(widget, field);
		}

		// The tree, built once for the process.
		//
		// A function-local static in `RegisterGuiClasses`, exactly as
		// `scene::RegisterTree` is: the tree exists before the first caller
		// reads an id from it and cannot be registered twice.
		ClassId BuildTree() {
			RegisterGuiComponents();

			RegisterEnum<SizeConstraint>();
			RegisterEnum<AutomaticSize>();
			RegisterEnum<BorderMode>();
			RegisterEnum<ScaleType>();
			RegisterEnum<ResampleMode>();
			RegisterEnum<TextXAlignment>();
			RegisterEnum<TextYAlignment>();
			RegisterEnum<TextTruncate>();
			RegisterEnum<TextDirection>();
			RegisterEnum<GuiState>();
			RegisterEnum<LocalizedArgumentType>();
			RegisterEnum<FontFace>();
			RegisterEnum<FillDirection>();
			RegisterEnum<HorizontalAlignment>();
			RegisterEnum<VerticalAlignment>();
			RegisterEnum<SortOrder>();
			RegisterEnum<StartCorner>();
			RegisterEnum<AspectType>();
			RegisterEnum<DominantAxis>();
			RegisterEnum<ScrollingDirection>();
			RegisterEnum<NodePortDirection>();
			RegisterEnum<NodeBypassMode>();
			RegisterEnum<NodePortEdge>();
			RegisterEnum<InputPortLayout>();
			RegisterEnum<NodeGroupLayout>();
			RegisterEnum<NodeState>();
			RegisterEnum<NodePortShape>();
			RegisterEnum<NodeLinkRoute>();
			RegisterEnum<NodeWidgetKind>();
			RegisterEnum<NodeGridStyle>();
			RegisterEnum<StrokeMode>();
			RegisterEnum<LineJoin>();
			RegisterEnum<StrokeSizing>();

			// **Registered here as well as by the script surface, and that
			// is agreement rather than a clash.** `EnumTable::Register`
			// says so in as many words: two modules may each declare that
			// a set has a member, and refusing the second would make the
			// order two files happened to link in decide whether a build
			// works. Both walk `core::Describe`, so the ordinals - which
			// are the storage - cannot disagree.
			RegisterEnum<core::EasingStyle>();
			RegisterEnum<core::EasingDirection>();
			RegisterEnum<DragStyle>();
			RegisterEnum<DragResponse>();
			RegisterEnum<ElasticBehavior>();
			RegisterEnum<ScrollBarInset>();
			RegisterEnum<BarPosition>();
			RegisterEnum<FlexAlignment>();
			RegisterEnum<ItemLineAlignment>();
			RegisterEnum<FlexMode>();
			RegisterEnum<ZIndexBehavior>();
			RegisterEnum<ScreenInsets>();
			RegisterEnum<SafeAreaCompatibility>();
			RegisterEnum<CollectorScaleMode>();
			RegisterEnum<SurfaceSizingMode>();
			RegisterEnum<ViewportUpdateMode>();

			// **The one set this module shares with `scene`.** Both register
			// `NormalId` and `EnumTable` takes the second declaration as
			// agreement - which is legal exactly as long as the orders match,
			// since the ordinal is what a game file carries. `Enums.hpp` says
			// so at the declaration and `gui/tests/Enums.cpp` pins it.
			RegisterEnum<Face>();
			RegisterEnum<HighlightDepthMode>();

			const ClassId instance = Classes::RegisterInstanceRoot();

			// --- the 2D branch -----------------------------------------------
			//
			// `GuiBase` and `GuiBase2d` add no components of their own, which
			// is Roblox's shape and is worth keeping rather than collapsing:
			// `GuiBase3d` and the adornments hang off `GuiBase` when they
			// arrive, and a tree that had flattened the two would have to grow
			// the split back at exactly the point somebody is adding a feature.
			const ClassId guiBase = Classes::Register("GuiBase", instance, {});
			Classes::SetCreatable(guiBase, false);
			Classes::SetKind(guiBase, ClassKind::Abstract);
			Classes::SetStudioVisible(guiBase, false);

			// **A service, so it hangs off `Instance` rather than off
			// `GuiBase`.** It is not a thing that draws - it is the thing that
			// *owns the selection*, which is what finally gives
			// `GuiObject::Selectable` a reader. `scene`'s services sit at the
			// root the same way, and `GetService` finds either by name.
			const std::array guiServiceState{
				Components::Of<GuiServiceState>(),
				Components::Of<VirtualFocusState>(),
				Components::Of<TextCompositionState>(),
				Components::Of<PointerInteraction>()
			};
			const ClassId guiService = Classes::Register("GuiService", instance, guiServiceState);
			Classes::SetCreatable(guiService, false);
			Classes::SetKind(guiService, ClassKind::Service);
			Classes::SetStudioVisible(guiService, false);

			// --- the 3D branch -----------------------------------------------
			//
			// **Hung off `GuiBase`, which is what that class was kept for.** The
			// comment above said so when the 2D branch went in: `GuiBase` and
			// `GuiBase2d` add no components of their own and a tree that had
			// collapsed the two "would have to grow the split back at exactly
			// the point somebody is adding a feature". This is that point.
			//
			// An adornment is a description rather than a drawing - see
			// `Adornment` - so what is registered here is what to outline and
			// how, and nothing that resolves it into geometry.
			const ClassId guiBase3d = Classes::Register("GuiBase3d", guiBase, {});
			Classes::SetCreatable(guiBase3d, false);
			Classes::SetKind(guiBase3d, ClassKind::Abstract);
			Classes::SetStudioVisible(guiBase3d, false);

			// `PVAdornment` is Roblox's name for "an adornment about a
			// `BasePart`", and the `Adornee` lives here rather than on
			// `GuiBase3d` because that is where Roblox puts it.
			const std::array adornment{Components::Of<Adornment>(), Components::Of<AdornmentInteraction>()};
			const ClassId pvAdornment = Classes::Register("PVAdornment", guiBase3d, adornment);
			Classes::SetCreatable(pvAdornment, false);
			Classes::SetKind(pvAdornment, ClassKind::Abstract);
			Classes::SetStudioVisible(pvAdornment, false);

			const std::array outline{Components::Of<SelectionOutline>()};
			const ClassId selectionBox = Classes::Register("SelectionBox", pvAdornment, outline);
			const ClassId selectionSphere = Classes::Register("SelectionSphere", pvAdornment, outline);

			// A handle is an adornment with a common frame and relative offset.
			// Each leaf owns the dimensions only that shape understands, so a
			// cylinder cannot accidentally expose a box's `Size`.
			const std::array handle{Components::Of<HandleShape>()};
			const ClassId handleAdornment = Classes::Register("HandleAdornment", pvAdornment, handle);
			Classes::SetCreatable(handleAdornment, false);
			Classes::SetKind(handleAdornment, ClassKind::Abstract);
			Classes::SetStudioVisible(handleAdornment, false);

			const std::array boxShape{Components::Of<BoxHandleShape>()};
			const ClassId boxHandle = Classes::Register("BoxHandleAdornment", handleAdornment, boxShape);
			const std::array sphereShape{Components::Of<SphereHandleShape>()};
			const ClassId sphereHandle =
				Classes::Register("SphereHandleAdornment", handleAdornment, sphereShape);
			const std::array cylinderShape{Components::Of<CylinderHandleShape>()};
			const ClassId cylinderHandle =
				Classes::Register("CylinderHandleAdornment", handleAdornment, cylinderShape);
			const std::array lineShape{Components::Of<LineHandleShape>()};
			const ClassId lineHandle = Classes::Register("LineHandleAdornment", handleAdornment, lineShape);
			const std::array coneShape{Components::Of<ConeHandleShape>()};
			const ClassId coneHandle = Classes::Register("ConeHandleAdornment", handleAdornment, coneShape);

			// `Handles` and `ArcHandles` are the draggable ones - the editor's
			// move and rotate gizmos. They carry the same `Adornment` their
			// siblings do and differ in what a drawer offers to grab, which is
			// the drawer's business rather than the tree's.
			const std::array faceHandles{Components::Of<HandlesShape>()};
			const ClassId handles = Classes::Register("Handles", pvAdornment, faceHandles);
			const std::array arcShape{Components::Of<ArcHandlesShape>()};
			const ClassId arcHandles = Classes::Register("ArcHandles", pvAdornment, arcShape);

			// **Off `Instance`, not `GuiBase3d`**, which is Roblox's tree: a
			// highlight covers a whole subtree's geometry rather than drawing a
			// shape of its own, so it has none of an adornment's properties.
			const std::array highlightState{Components::Of<Highlight>()};
			const ClassId highlight = Classes::Register("Highlight", instance, highlightState);

			// `Resolved` arrives here because both halves below need it: a
			// `LayerCollector` has an absolute rectangle just as an element
			// does, and the layout pass writes both.
			const std::array base2d{Components::Of<Resolved>()};
			const ClassId guiBase2d = Classes::Register("GuiBase2d", guiBase, base2d);
			Classes::SetCreatable(guiBase2d, false);
			Classes::SetKind(guiBase2d, ClassKind::Abstract);
			Classes::SetStudioVisible(guiBase2d, false);

			const std::array object{
				Components::Of<Element>(),
				Components::Of<Background>(),
				Components::Of<Selection>(),
				Components::Of<StyleClass>(),
				Components::Of<StyleDirect>()
			};
			const ClassId guiObject = Classes::Register("GuiObject", guiBase2d, object);
			Classes::SetCreatable(guiObject, false);
			Classes::SetKind(guiObject, ClassKind::Abstract);
			Classes::SetStudioVisible(guiObject, false);

			const ClassId frame = Classes::Register("Frame", guiObject, {});

			const std::array group{Components::Of<Group>()};
			const ClassId canvasGroup = Classes::Register("CanvasGroup", frame, group);

			const std::array scrolling{Components::Of<Scrolling>()};
			const ClassId scrollingFrame = Classes::Register("ScrollingFrame", frame, scrolling);
			// A canvas larger than its frame that drew past it would not be scrolling.
			Element window;
			window.ClipsDescendants = true;
			Classes::Default<Element>(scrollingFrame, window);

			const std::array nodeCanvas{Components::Of<NodeCanvas>(), Components::Of<NodeCanvasStyle>()};
			const ClassId nodeCanvasClass = Classes::Register("NodeCanvas", frame, nodeCanvas);
			const std::array node{
				Components::Of<NodeCanvasNode>(),
				Components::Of<NodeCanvasNodeStatus>(),
				Components::Of<NodeCanvasNodeStyle>()
			};
			const ClassId nodeCanvasNode = Classes::Register("NodeCanvasNode", frame, node);
			const std::array nodeGroup{Components::Of<NodeCanvasGroup>()};
			const ClassId nodeCanvasGroup = Classes::Register("NodeCanvasGroup", frame, nodeGroup);
			const std::array port{Components::Of<NodeCanvasPort>(), Components::Of<NodeCanvasPortStyle>()};
			const ClassId nodeCanvasPort = Classes::Register("NodeCanvasPort", guiObject, port);
			const std::array link{Components::Of<NodeCanvasLink>(), Components::Of<NodeCanvasLinkStyle>()};
			const ClassId nodeCanvasLink = Classes::Register("NodeCanvasLink", instance, link);
			const std::array waypoint{Components::Of<NodeCanvasWaypoint>()};
			const ClassId nodeCanvasWaypoint = Classes::Register("NodeCanvasWaypoint", instance, waypoint);
			// A widget is a text box whose label shows its value: typing into
			// a number, text or colour field reuses the ordinary editing path.
			const std::array widget{
				Components::Of<Label>(),
				Components::Of<LabelPresentation>(),
				Components::Of<LabelLocalizationArguments>(),
				Components::Of<Entry>(),
				Components::Of<NodeCanvasWidget>()
			};
			const ClassId nodeCanvasWidget = Classes::Register("NodeCanvasWidget", guiObject, widget);
			RegisterNodeCanvasDefaults(nodeCanvasClass, nodeCanvasNode, nodeCanvasPort, nodeCanvasWidget);

			const std::array button{Components::Of<Button>()};
			const ClassId guiButton = Classes::Register("GuiButton", guiObject, button);
			Classes::SetCreatable(guiButton, false);
			Classes::SetKind(guiButton, ClassKind::Abstract);
			Classes::SetStudioVisible(guiButton, false);

			const std::array label{
				Components::Of<Label>(),
				Components::Of<LabelPresentation>(),
				Components::Of<LabelLocalizationArguments>(),
				Components::Of<LabelShaping>()
			};
			const std::array picture{Components::Of<Picture>()};

			const ClassId textButton = Classes::Register("TextButton", guiButton, label);
			const ClassId imageButton = Classes::Register("ImageButton", guiButton, picture);

			const ClassId guiLabel = Classes::Register("GuiLabel", guiObject, {});
			Classes::SetCreatable(guiLabel, false);
			Classes::SetKind(guiLabel, ClassKind::Abstract);
			Classes::SetStudioVisible(guiLabel, false);
			const ClassId textLabel = Classes::Register("TextLabel", guiLabel, label);
			const ClassId imageLabel = Classes::Register("ImageLabel", guiLabel, picture);

			// A text box is a label you can type into, so it carries both.
			const std::array entry{
				Components::Of<Label>(),
				Components::Of<LabelPresentation>(),
				Components::Of<LabelLocalizationArguments>(),
				Components::Of<LabelShaping>(),
				Components::Of<Entry>()
			};
			const ClassId textBox = Classes::Register("TextBox", guiObject, entry);

			const std::array viewport{Components::Of<Viewport>()};
			const ClassId viewportFrame = Classes::Register("ViewportFrame", guiObject, viewport);

			const std::array video{
				Components::Of<VideoSource>(), Components::Of<VideoPlaying>(), Components::Of<VideoPlayback>()
			};
			const ClassId videoFrame = Classes::Register("VideoFrame", guiObject, video);

			// --- the collectors ----------------------------------------------

			const std::array collector{
				Components::Of<Layer>(), Components::Of<Canvas>(), Components::Of<ThemeBinding>()
			};
			const ClassId layerCollector = Classes::Register("LayerCollector", guiBase2d, collector);
			Classes::SetCreatable(layerCollector, false);
			Classes::SetKind(layerCollector, ClassKind::Abstract);
			Classes::SetStudioVisible(layerCollector, false);

			const ClassId screenGui = Classes::Register("ScreenGui", layerCollector, {});

			const std::array surface{Components::Of<Surface>()};
			const ClassId surfaceGui = Classes::Register("SurfaceGui", layerCollector, surface);

			const std::array billboard{Components::Of<Billboard>()};
			const ClassId billboardGui = Classes::Register("BillboardGui", layerCollector, billboard);

			// A `PluginGui` gets its canvas from a host window rather than from
			// world containment. Studio supplies that rectangle through
			// `LayoutCollector`; ordinary screen and spatial layout deliberately
			// skip it because neither owns the dock's content area.
			const ClassId pluginGui = Classes::Register("PluginGui", layerCollector, {});
			Classes::SetCreatable(pluginGui, false);
			Classes::SetKind(pluginGui, ClassKind::Abstract);
			Classes::SetStudioVisible(pluginGui, false);
			const ClassId dockWidget = Classes::Register("DockWidgetPluginGui", pluginGui, {});

			// --- the modifiers -----------------------------------------------

			const ClassId uiBase = Classes::Register("UIBase", instance, {});
			const ClassId uiComponent = Classes::Register("UIComponent", uiBase, {});
			const ClassId uiLayout = Classes::Register("UILayout", uiComponent, {});
			Classes::SetCreatable(uiBase, false);
			Classes::SetCreatable(uiComponent, false);
			Classes::SetCreatable(uiLayout, false);
			Classes::SetKind(uiBase, ClassKind::Abstract);
			Classes::SetKind(uiComponent, ClassKind::Abstract);
			Classes::SetKind(uiLayout, ClassKind::Abstract);
			Classes::SetStudioVisible(uiBase, false);
			Classes::SetStudioVisible(uiComponent, false);
			Classes::SetStudioVisible(uiLayout, false);

			const std::array listLayout{Components::Of<ListLayout>()};
			const ClassId uiListLayout = Classes::Register("UIListLayout", uiLayout, listLayout);

			const std::array gridLayout{Components::Of<GridLayout>()};
			const ClassId uiGridLayout = Classes::Register("UIGridLayout", uiLayout, gridLayout);

			const std::array tableLayout{Components::Of<TableLayout>()};
			const ClassId uiTableLayout = Classes::Register("UITableLayout", uiLayout, tableLayout);

			const std::array pageLayout{Components::Of<PageLayout>()};
			const ClassId uiPageLayout = Classes::Register("UIPageLayout", uiLayout, pageLayout);

			const ClassId uiConstraint = Classes::Register("UIConstraint", uiComponent, {});
			Classes::SetCreatable(uiConstraint, false);
			Classes::SetKind(uiConstraint, ClassKind::Abstract);
			Classes::SetStudioVisible(uiConstraint, false);

			const std::array mask{Components::Of<Mask>()};
			const ClassId uiMask = Classes::Register("UIMask", uiComponent, mask);

			const std::array aspect{Components::Of<AspectRatio>()};
			const ClassId uiAspect = Classes::Register("UIAspectRatioConstraint", uiConstraint, aspect);

			const std::array sizeLimits{Components::Of<SizeLimits>()};
			const ClassId uiSize = Classes::Register("UISizeConstraint", uiConstraint, sizeLimits);

			const std::array textLimits{Components::Of<TextSizeLimits>()};
			const ClassId uiTextSize = Classes::Register("UITextSizeConstraint", uiConstraint, textLimits);

			const std::array padding{Components::Of<Padding>()};
			const ClassId uiPadding = Classes::Register("UIPadding", uiComponent, padding);

			const std::array corner{Components::Of<Corner>()};
			const ClassId uiCorner = Classes::Register("UICorner", uiComponent, corner);

			const std::array stroke{Components::Of<Stroke>()};
			const ClassId uiStroke = Classes::Register("UIStroke", uiComponent, stroke);

			const std::array scale{Components::Of<Scale>()};
			const ClassId uiScale = Classes::Register("UIScale", uiComponent, scale);

			// On the *child* being flexed, not on the layout - Roblox's shape,
			// and the one that lets one spring sit beside fixed buttons.
			const std::array flexItem{Components::Of<FlexItem>()};
			const ClassId uiFlexItem = Classes::Register("UIFlexItem", uiComponent, flexItem);

			// A `UIComponent` rather than a `UIConstraint`, which is Roblox's
			// placement and the right one: a constraint changes where something
			// ends up and this changes what colour it is, so the layout never
			// looks at it and the compile always does.
			const std::array gradient{Components::Of<Gradient>()};
			const ClassId uiGradient = Classes::Register("UIGradient", uiComponent, gradient);

			const std::array dragDetector{Components::Of<DragDetector>()};
			const ClassId uiDragDetector = Classes::Register("UIDragDetector", uiComponent, dragDetector);

			const std::array binding{
				Components::Of<Binding>(),
				Components::Of<BindingOutput>(),
				Components::Of<BindingDependency>()
			};
			const ClassId uiBinding = Classes::Register("UIBinding", instance, binding);
			const std::array modalScope{Components::Of<ModalScope>()};
			const ClassId uiModalScope = Classes::Register("UIModalScope", uiComponent, modalScope);
			const std::array animation{Components::Of<AnimationPlayback>()};
			const ClassId uiAnimation = Classes::Register("UIAnimation", uiComponent, animation);
			const std::array style{Components::Of<UIStyle>()};
			Classes::Register("UIStyle", uiComponent, style);
			const std::array theme{Components::Of<UITheme>()};
			Classes::Register("UITheme", instance, theme);

			const std::array virtualCollection{Components::Of<VirtualCollection>()};
			const ClassId uiVirtualCollection =
				Classes::Register("UIVirtualCollection", instance, virtualCollection);

			// --- the property surface ----------------------------------------
			//
			// Each declared on the class that first holds what it projects, so
			// a derived class inherits it and `Classes` merges base-first.
			// Declaring them all on the leaves would work today and would be
			// wrong the moment a second subclass exists - which, in this tree,
			// is almost every class.

			// The three every 2D thing reports and nothing may assign.
			Classes::Computed(guiBase2d, PlacedField<&Resolved::AbsolutePosition>("AbsolutePosition"));
			Classes::Computed(guiBase2d, PlacedField<&Resolved::AbsoluteSize>("AbsoluteSize"));
			Classes::Computed(guiBase2d, PlacedField<&Resolved::AbsoluteRotation>("AbsoluteRotation"));

			Classes::Computed(
				guiBase2d, LocalizationScopeField<&LocalizationScope::AutoLocalize>("AutoLocalize")
			);
			Classes::Computed(
				guiBase2d,
				LocalizationScopeField<&LocalizationScope::RootLocalizationTable>("RootLocalizationTable")
			);

			// The authored geometry.
			Classes::Property<&Element::Position, true>(guiObject, "Position");
			Classes::Property<&Element::Size, true>(guiObject, "Size");
			Classes::Property<&Element::AnchorPoint, true>(guiObject, "AnchorPoint");
			Classes::Property<&Element::Rotation, true>(guiObject, "Rotation");
			Classes::Property<&Element::ZIndex, true>(guiObject, "ZIndex");
			Classes::Property<&Element::LayoutOrder, true>(guiObject, "LayoutOrder");
			Classes::Property<&Element::Visible, true>(guiObject, "Visible");
			Classes::Property<&Element::ClipsDescendants, true>(guiObject, "ClipsDescendants");
			Classes::Property<&Element::Active, true>(guiObject, "Active");
			Classes::Property<&Element::Selectable, true>(guiObject, "Selectable");
			Classes::Property<&Element::Interactable, true>(guiObject, "Interactable");
			Classes::Computed(guiObject, GuiStateField());
			Classes::Property<&ThemeBinding::Theme>(layerCollector, "Theme");

			// **The four overrides and the highlight, on `GuiObject` because
			// every one of them is a `GuiObject`'s to answer.** `SelectNext`
			// scores by direction and takes one of these instead whenever it is
			// set, which is Roblox's rule and the one a menu with an awkward
			// layout needs - geometry gets the common case right and an author
			// gets the last word.
			Classes::Property<&Selection::NextUp>(guiObject, "NextSelectionUp");
			Classes::Property<&Selection::NextDown>(guiObject, "NextSelectionDown");
			Classes::Property<&Selection::NextLeft>(guiObject, "NextSelectionLeft");
			Classes::Property<&Selection::NextRight>(guiObject, "NextSelectionRight");
			Classes::Property<&Selection::ImageObject>(guiObject, "SelectionImageObject");
			Classes::Property<&Selection::Order>(guiObject, "SelectionOrder");
			Classes::Computed(guiObject, EnumField<&Element::Constraint>("SizeConstraint"));
			Classes::Computed(guiObject, EnumField<&Element::Automatic>("AutomaticSize"));

			// The box it draws for itself.
			Classes::Computed(
				guiObject,
				StyledField<&Background::Color, StyleDirectProperty::BackgroundColor>("BackgroundColor3")
			);
			Classes::Computed(
				guiObject,
				StyledField<&Background::Transparency, StyleDirectProperty::BackgroundTransparency>(
					"BackgroundTransparency"
				)
			);
			Classes::Property<&Background::BorderColor, true>(guiObject, "BorderColor3");
			Classes::Property<&Background::BorderSizePixel, true>(guiObject, "BorderSizePixel");
			Classes::Computed(guiObject, EnumField<&Background::Border>("BorderMode"));

			// Text, declared on all three classes that carry a `Label`.
			//
			// **Three declarations rather than one on a shared base**, because
			// there is no shared base to put them on: `TextButton` derives from
			// `GuiButton`, `TextLabel` from `GuiLabel` and `TextBox` straight
			// from `GuiObject`, which is Roblox's tree. A synthetic
			// "TextThing" base would be a class no script has heard of
			// appearing in `:IsA` and in the manifest, which is a worse trade
			// than a loop over three ids.
			for (const ClassId owner : {textButton, textLabel, textBox}) {
				Classes::Property<&Label::Text, true>(owner, "Text");
				Classes::Property<&LabelPresentation::LocalizationKey, true>(owner, "LocalizationKey");
				Classes::Computed(owner, LocalizedArgumentCountField<0>("LocalizationArgumentCount"));
				Classes::Computed(
					owner, StyledField<&Label::Color, StyleDirectProperty::TextColor>("TextColor3")
				);
				Classes::Computed(
					owner,
					StyledField<&Label::Transparency, StyleDirectProperty::TextTransparency>(
						"TextTransparency"
					)
				);
				Classes::Property<&Label::Size, true>(owner, "TextSize");
				Classes::Property<&Label::Wrapped, true>(owner, "TextWrapped");
				Classes::Property<&Label::Scaled, true>(owner, "TextScaled");
				Classes::Property<&Label::StrokeColor, true>(owner, "TextStrokeColor3");
				Classes::Property<&Label::StrokeTransparency, true>(owner, "TextStrokeTransparency");
				Classes::Property<&Label::LineHeight, true>(owner, "LineHeight");
				Classes::Property<&Label::MaxVisible, true>(owner, "MaxVisibleGraphemes");
				Classes::Property<&Label::Rich, true>(owner, "RichText");
				Classes::Computed(owner, ContentTextField());

				// What the layout measured, read-only for `AbsoluteSize`'s
				// reason: a script assigning either would be overwritten by the
				// next pass.
				Classes::Computed(owner, PlacedField<&Resolved::TextBounds>("TextBounds"));
				Classes::Computed(owner, PlacedField<&Resolved::TextFits>("TextFits"));
				Classes::Computed(owner, EnumField<&Label::Font>("Font"));
				Classes::Computed(owner, EnumField<&Label::XAlignment>("TextXAlignment"));
				Classes::Computed(owner, EnumField<&Label::YAlignment>("TextYAlignment"));
				Classes::Computed(owner, EnumField<&Label::Truncate>("TextTruncate"));
				Classes::Computed(owner, EnumField<&LabelShaping::Direction>("TextDirection"));
				Classes::Property<&LabelShaping::OpenTypeFeatures, true>(owner, "OpenTypeFeatures");
				Classes::Computed(owner, OpenTypeFeaturesErrorField());
			}

			// Images, on both classes that carry a `Picture`, for the same
			// reason.
			for (const ClassId owner : {imageButton, imageLabel}) {
				Classes::Property<&Picture::Image, true>(owner, "Image");
				Classes::Computed(
					owner, StyledField<&Picture::Color, StyleDirectProperty::ImageColor>("ImageColor3")
				);
				Classes::Computed(
					owner,
					StyledField<&Picture::Transparency, StyleDirectProperty::ImageTransparency>(
						"ImageTransparency"
					)
				);
				Classes::Property<&Picture::SliceCenter, true>(owner, "SliceCenter");
				Classes::Property<&Picture::SliceScale, true>(owner, "SliceScale");
				Classes::Property<&Picture::TileSize, true>(owner, "TileSize");
				Classes::Property<&Picture::RectOffset, true>(owner, "ImageRectOffset");
				Classes::Property<&Picture::RectSize, true>(owner, "ImageRectSize");
				Classes::Computed(owner, EnumField<&Picture::Scale>("ScaleType"));
				Classes::Computed(owner, EnumField<&Picture::Resample>("ResampleMode"));

				// **`scene.SurfaceAppearance.Shader`'s exact vocabulary, one
				// indirection flatter** - see `Picture::Shader`'s own header
				// for why an `ImageLabel` names it directly rather than
				// through a child instance.
				Classes::Property<&Picture::Shader, true>(owner, "Shader");
				Classes::Computed(owner, ImageLoadedField());
			}

			Classes::Property<&VideoSource::Video>(videoFrame, "Video");
			Classes::ClampedProperty<&VideoSource::Volume, 0.0f, 10.0f>(videoFrame, "Volume");
			Classes::Property<&VideoSource::Looped>(videoFrame, "Looped");
			Classes::Property<&VideoPlaying::Playing>(videoFrame, "Playing");
			Classes::Computed(videoFrame, VideoTimePositionField());
			Classes::Computed(videoFrame, DerivedField<&VideoPlayback::TimeLength>("TimeLength"));
			Classes::Computed(videoFrame, DerivedField<&VideoPlayback::Resolution>("Resolution"));
			Classes::Computed(videoFrame, DerivedField<&VideoPlayback::IsLoaded>("IsLoaded"));

			// **On `ImageButton` alone**, because an image swapped under the
			// pointer is what a button does with one and an `ImageLabel` has no
			// pointer state to swap on.
			Classes::Property<&Picture::HoverImage, true>(imageButton, "HoverImage");
			Classes::Property<&Picture::PressedImage, true>(imageButton, "PressedImage");

			Classes::Property<&Button::AutoButtonColor>(guiButton, "AutoButtonColor");
			Classes::Property<&Button::Modal>(guiButton, "Modal");
			Classes::Property<&Button::Selected>(guiButton, "Selected");

			Classes::Property<&Scrolling::CanvasSize>(scrollingFrame, "CanvasSize");
			Classes::Property<&Scrolling::CanvasPosition>(scrollingFrame, "CanvasPosition");
			Classes::Property<&Scrolling::BarThickness>(scrollingFrame, "ScrollBarThickness");
			Classes::Property<&Scrolling::BarColor>(scrollingFrame, "ScrollBarImageColor3");
			Classes::Property<&Scrolling::BarTransparency>(scrollingFrame, "ScrollBarImageTransparency");
			Classes::Property<&Scrolling::Enabled>(scrollingFrame, "ScrollingEnabled");
			Classes::Property<&Scrolling::TopImage>(scrollingFrame, "TopImage");
			Classes::Property<&Scrolling::MidImage>(scrollingFrame, "MidImage");
			Classes::Property<&Scrolling::BottomImage>(scrollingFrame, "BottomImage");
			Classes::Computed(scrollingFrame, EnumField<&Scrolling::Direction>("ScrollingDirection"));
			Classes::Computed(scrollingFrame, EnumField<&Scrolling::AutomaticCanvas>("AutomaticCanvasSize"));
			Classes::Computed(scrollingFrame, EnumField<&Scrolling::Elastic>("ElasticBehavior"));
			Classes::Computed(
				scrollingFrame, EnumField<&Scrolling::HorizontalInset>("HorizontalScrollBarInset")
			);
			Classes::Computed(scrollingFrame, EnumField<&Scrolling::VerticalInset>("VerticalScrollBarInset"));
			Classes::Computed(
				scrollingFrame, EnumField<&Scrolling::VerticalBar>("VerticalScrollBarPosition")
			);

			// What the layout worked out, read-only for `Resolved`'s reason: a
			// script assigning either would be overwritten by the next pass.
			Classes::Computed(scrollingFrame, PlacedField<&ScrollState::CanvasSize>("AbsoluteCanvasSize"));
			Classes::Computed(scrollingFrame, PlacedField<&ScrollState::WindowSize>("AbsoluteWindowSize"));

			Classes::Property<&NodeCanvas::Pan>(nodeCanvasClass, "CanvasPosition");
			Classes::Property<&NodeCanvas::Zoom>(nodeCanvasClass, "Zoom");
			Classes::Property<&NodeCanvas::MinimumZoom>(nodeCanvasClass, "MinimumZoom");
			Classes::Property<&NodeCanvas::MaximumZoom>(nodeCanvasClass, "MaximumZoom");
			Classes::Property<&NodeCanvas::GridSize>(nodeCanvasClass, "GridSize");
			Classes::Property<&NodeCanvas::GridVisible>(nodeCanvasClass, "GridVisible");
			Classes::Property<&NodeCanvas::SnapToGrid>(nodeCanvasClass, "SnapToGrid");
			Classes::Computed(nodeCanvasClass, EnumField<&NodeCanvasStyle::GridStyle>("GridStyle"));
			Classes::Property<&NodeCanvasStyle::GridColor>(nodeCanvasClass, "GridColor3");
			Classes::Property<&NodeCanvasStyle::GridTransparency>(nodeCanvasClass, "GridTransparency");
			Classes::Property<&NodeCanvasStyle::SelectionColor>(nodeCanvasClass, "SelectionColor3");

			Classes::Property<&NodeCanvasNode::Id>(nodeCanvasNode, "NodeId");
			Classes::Property<&NodeCanvasNode::Type>(nodeCanvasNode, "NodeType");
			Classes::Property<&NodeCanvasNode::Title>(nodeCanvasNode, "Title");
			Classes::Property<&NodeCanvasNode::Enabled>(nodeCanvasNode, "Enabled");
			Classes::Computed(nodeCanvasNode, EnumField<&NodeCanvasNode::BypassMode>("BypassMode"));
			Classes::Property<&NodeCanvasNode::BypassInput>(nodeCanvasNode, "BypassInput");
			Classes::Property<&NodeCanvasNode::BypassOutput>(nodeCanvasNode, "BypassOutput");
			Classes::Property<&NodeCanvasNode::MinimumSize>(nodeCanvasNode, "MinimumSize");
			Classes::Property<&NodeCanvasNode::Resizable>(nodeCanvasNode, "Resizable");
			Classes::Computed(nodeCanvasNode, EnumField<&NodeCanvasNode::InputLayout>("InputPortLayout"));
			Classes::Computed(nodeCanvasNode, EnumField<&NodeCanvasNodeStatus::State>("State"));
			Classes::Property<&NodeCanvasNodeStatus::Progress, true>(nodeCanvasNode, "Progress");
			Classes::Property<&NodeCanvasNodeStatus::Text, true>(nodeCanvasNode, "StatusText");
			Classes::Property<&NodeCanvasNodeStyle::Accent>(nodeCanvasNode, "AccentColor3");
			Classes::Property<&NodeCanvasNodeStyle::TitleColor>(nodeCanvasNode, "TitleColor3");
			Classes::Property<&NodeCanvasNodeStyle::Icon>(nodeCanvasNode, "Icon");
			Classes::Property<&NodeCanvasNodeStyle::Subtitle>(nodeCanvasNode, "Subtitle");
			Classes::Property<&NodeCanvasNodeStyle::Footer>(nodeCanvasNode, "Footer");
			Classes::Property<&NodeCanvasNodeStyle::Badge>(nodeCanvasNode, "Badge");
			Classes::Property<&NodeCanvasNodeStyle::CornerRadius>(nodeCanvasNode, "CornerRadius");
			Classes::Property<&NodeCanvasNodeStyle::ShowHeader>(nodeCanvasNode, "ShowHeader");
			Classes::Property<&NodeCanvasNodeStyle::Collapsed>(nodeCanvasNode, "Collapsed");

			Classes::Property<&NodeCanvasGroup::Id>(nodeCanvasGroup, "GroupId");
			Classes::Property<&NodeCanvasGroup::Title>(nodeCanvasGroup, "Title");
			Classes::Property<&NodeCanvasGroup::Padding>(nodeCanvasGroup, "Padding");
			Classes::Computed(nodeCanvasGroup, EnumField<&NodeCanvasGroup::Layout>("Layout"));

			Classes::Property<&NodeCanvasPort::Id>(nodeCanvasPort, "PortId");
			Classes::Property<&NodeCanvasPort::ValueType>(nodeCanvasPort, "ValueType");
			Classes::Computed(nodeCanvasPort, EnumField<&NodeCanvasPort::Direction>("Direction"));
			Classes::Computed(nodeCanvasPort, EnumField<&NodeCanvasPort::Edge>("Edge"));
			Classes::Property<&NodeCanvasPort::MaxConnections>(nodeCanvasPort, "MaxConnections");
			Classes::Property<&NodeCanvasPortStyle::Label>(nodeCanvasPort, "Label");
			Classes::Computed(nodeCanvasPort, EnumField<&NodeCanvasPortStyle::Shape>("Shape"));
			Classes::Property<&NodeCanvasPortStyle::ShowLabel>(nodeCanvasPort, "ShowLabel");

			Classes::Property<&NodeCanvasLink::FromNode>(nodeCanvasLink, "FromNode");
			Classes::Property<&NodeCanvasLink::FromPort>(nodeCanvasLink, "FromPort");
			Classes::Computed(nodeCanvasLink, EnumField<&NodeCanvasLink::FromDirection>("FromDirection"));
			Classes::Property<&NodeCanvasLink::ToNode>(nodeCanvasLink, "ToNode");
			Classes::Property<&NodeCanvasLink::ToPort>(nodeCanvasLink, "ToPort");
			Classes::Computed(nodeCanvasLink, EnumField<&NodeCanvasLink::ToDirection>("ToDirection"));
			Classes::Property<&NodeCanvasLink::LineColor>(nodeCanvasLink, "LineColor3");
			Classes::Property<&NodeCanvasLink::LineTransparency>(nodeCanvasLink, "LineTransparency");
			Classes::Property<&NodeCanvasLink::LineThickness>(nodeCanvasLink, "LineThickness");
			Classes::Computed(nodeCanvasLink, EnumField<&NodeCanvasLinkStyle::Route>("Route"));
			Classes::Property<&NodeCanvasLinkStyle::Dashed>(nodeCanvasLink, "Dashed");
			Classes::Property<&NodeCanvasLinkStyle::ShowInsertButton>(nodeCanvasLink, "ShowInsertButton");
			Classes::Property<&NodeCanvasLinkStyle::BlendPortColors>(nodeCanvasLink, "BlendPortColors");
			Classes::Property<&NodeCanvasLinkStyle::ValueText>(nodeCanvasLink, "ValueText");
			Classes::Property<&NodeCanvasLinkStyle::ShowValue>(nodeCanvasLink, "ShowValue");

			Classes::Property<&NodeCanvasWaypoint::Position>(nodeCanvasWaypoint, "Position");
			Classes::Property<&NodeCanvasWaypoint::ShowValue>(nodeCanvasWaypoint, "ShowValue");

			Classes::Computed(nodeCanvasWidget, EnumField<&NodeCanvasWidget::Kind>("Kind"));
			Classes::Property<&NodeCanvasWidget::Key>(nodeCanvasWidget, "Key");
			Classes::Property<&NodeCanvasWidget::Caption>(nodeCanvasWidget, "Caption");
			Classes::Property<&NodeCanvasWidget::Value>(nodeCanvasWidget, "Value");
			Classes::Property<&NodeCanvasWidget::Minimum>(nodeCanvasWidget, "Minimum");
			Classes::Property<&NodeCanvasWidget::Maximum>(nodeCanvasWidget, "Maximum");
			Classes::Property<&NodeCanvasWidget::Step>(nodeCanvasWidget, "Step");
			Classes::Property<&NodeCanvasWidget::Precision>(nodeCanvasWidget, "Precision");
			Classes::Property<&NodeCanvasWidget::Checked>(nodeCanvasWidget, "Checked");
			Classes::Property<&NodeCanvasWidget::Text>(nodeCanvasWidget, "Text");
			Classes::Property<&NodeCanvasWidget::Color>(nodeCanvasWidget, "Color");
			Classes::Property<&NodeCanvasWidget::Options>(nodeCanvasWidget, "Options");
			Classes::Property<&Label::Color, true>(nodeCanvasWidget, "TextColor3");
			Classes::Property<&Label::Size, true>(nodeCanvasWidget, "TextSize");

			Classes::Property<&Entry::PlaceholderText>(textBox, "PlaceholderText");
			Classes::Property<&Entry::PlaceholderColor>(textBox, "PlaceholderColor3");
			Classes::Property<&Entry::ClearTextOnFocus>(textBox, "ClearTextOnFocus");
			Classes::Property<&Entry::MultiLine>(textBox, "MultiLine");
			Classes::Property<&Entry::TextEditable>(textBox, "TextEditable");
			Classes::Property<&Entry::Password>(textBox, "Password");
			Classes::Property<&Entry::CursorPosition>(textBox, "CursorPosition");
			Classes::Property<&Entry::SelectionStart>(textBox, "SelectionStart");

			Classes::Property<&Group::Color, true>(canvasGroup, "GroupColor3");
			Classes::Property<&Group::Transparency, true>(canvasGroup, "GroupTransparency");
			Classes::Property<&Mask::Radius>(uiMask, "CornerRadius");
			Classes::Property<&Mask::Enabled>(uiMask, "Enabled");

			Classes::Property<&Viewport::CurrentCamera>(viewportFrame, "CurrentCamera");
			Classes::Property<&Viewport::Ambient>(viewportFrame, "Ambient");
			Classes::Property<&Viewport::LightColor>(viewportFrame, "LightColor");
			Classes::Property<&Viewport::LightDirection>(viewportFrame, "LightDirection");
			Classes::Property<&Viewport::Color>(viewportFrame, "ImageColor3");
			Classes::Property<&Viewport::Transparency>(viewportFrame, "ImageTransparency");
			Classes::Property<&Viewport::ResolutionScale>(viewportFrame, "ResolutionScale");
			Classes::Computed(viewportFrame, EnumField<&Viewport::UpdateMode>("UpdateMode"));
			Classes::Property<&Viewport::UpdateEveryFrames>(viewportFrame, "UpdateEveryFrames");
			Classes::Property<&Viewport::InvalidationRevision>(viewportFrame, "InvalidationRevision");

			// Engine extension: true makes the frame the root of its own
			// physics world. The answer is the `ViewportPhysicsEnabled` tag,
			// so a save, a replica and a script all see one fact.
			PropertyDescriptor physicsEnabled;
			physicsEnabled.Name = core::Name("PhysicsEnabled");
			physicsEnabled.Type = PropertyType::Bool;
			physicsEnabled.Size = sizeof(bool);
			physicsEnabled.Kind = PropertyKind::Computed;
			physicsEnabled.Reads = &ComponentSet::Intern({Components::Of<ViewportPhysicsEnabled>()});
			physicsEnabled.Writes = physicsEnabled.Reads;
			physicsEnabled.Get = [](const ecs::Store &store, ecs::Entity subject, void *out) -> bool {
				*static_cast<bool *>(out) = store.Has<ViewportPhysicsEnabled>(subject);
				return true;
			};
			physicsEnabled.Set = [](ecs::Store &store, ecs::Entity subject, const void *value) -> bool {
				const bool wanted = *static_cast<const bool *>(value);
				if (wanted == store.Has<ViewportPhysicsEnabled>(subject)) return true;
				if (wanted)
					store.Set(subject, ViewportPhysicsEnabled{});
				else
					store.Remove<ViewportPhysicsEnabled>(subject);
				return true;
			};
			Classes::Computed(viewportFrame, physicsEnabled);

			Classes::Property<&Layer::Enabled, true>(layerCollector, "Enabled");
			Classes::Property<&Layer::DisplayOrder, true>(layerCollector, "DisplayOrder");
			Classes::Property<&Layer::ResetOnSpawn, true>(layerCollector, "ResetOnSpawn");
			Classes::Computed(layerCollector, EnumField<&Layer::Behavior>("ZIndexBehavior"));
			Classes::Property<&Layer::ReferenceResolution, true>(layerCollector, "ReferenceResolution");
			Classes::Computed(layerCollector, EnumField<&Layer::ScaleMode>("ScaleMode"));

			// On `ScreenGui` alone, because the inset is the *screen*'s top bar
			// and a surface gui projected onto a wall has no such thing.
			Classes::Computed(screenGui, EnumField<&Layer::SafeInsets>("ScreenInsets"));
			Classes::Computed(screenGui, EnumField<&Layer::Compatibility>("SafeAreaCompatibility"));
			Classes::Property<&Layer::ClipToDeviceSafeArea, true>(screenGui, "ClipToDeviceSafeArea");

			// Roblox's older spelling of `ScreenInsets`. Files keep only the newer one.
			PropertyDescriptor ignoreInset = EnumField<&Layer::SafeInsets>("IgnoreGuiInset");
			ignoreInset.Type = PropertyType::Bool;
			ignoreInset.Size = sizeof(bool);
			ignoreInset.Kind = PropertyKind::Computed;
			ignoreInset.EnumName = {};
			ignoreInset.DocumentWritable = false;
			ignoreInset.Get = [](const ecs::Store &store, ecs::Entity subject, void *out) {
				const auto *layer = store.Get<Layer>(subject);
				if (layer == nullptr) return false;
				*static_cast<bool *>(out) = layer->SafeInsets != ScreenInsets::CoreUISafeInsets;
				return true;
			};
			ignoreInset.Set = [](ecs::Store &store, ecs::Entity subject, const void *value) {
				auto *layer = store.GetMutableImmediate<Layer>(subject);
				if (layer == nullptr) return false;
				const bool ignore = *static_cast<const bool *>(value);
				if (!ignore)
					layer->SafeInsets = ScreenInsets::CoreUISafeInsets;
				else if (layer->SafeInsets == ScreenInsets::CoreUISafeInsets)
					layer->SafeInsets = ScreenInsets::DeviceSafeInsets;
				return true;
			};
			Classes::Computed(screenGui, ignoreInset);

			Classes::Property<&Surface::Adornee, true>(surfaceGui, "Adornee");
			Classes::Property<&Surface::PixelsPerStud, true>(surfaceGui, "PixelsPerStud");
			Classes::Property<&Surface::CanvasSize, true>(surfaceGui, "CanvasSize");
			Classes::Property<&Surface::AlwaysOnTop, true>(surfaceGui, "AlwaysOnTop");
			Classes::Property<&Surface::LightInfluence, true>(surfaceGui, "LightInfluence");
			Classes::Property<&Surface::Brightness, true>(surfaceGui, "Brightness");
			Classes::Property<&Surface::ZOffset, true>(surfaceGui, "ZOffset");
			Classes::Property<&Surface::MaxDistance, true>(surfaceGui, "MaxDistance");
			Classes::Property<&Surface::ClipsDescendants, true>(surfaceGui, "ClipsDescendants");
			Classes::Property<&Surface::Active, true>(surfaceGui, "Active");
			Classes::Property<&Surface::ToolPunchThroughDistance, true>(
				surfaceGui, "ToolPunchThroughDistance"
			);
			Classes::Computed(surfaceGui, EnumField<&Surface::On>("Face"));
			Classes::Computed(surfaceGui, EnumField<&Surface::Sizing>("SizingMode"));

			Classes::Property<&Billboard::Adornee, true>(billboardGui, "Adornee");
			Classes::Property<&Billboard::PlayerToHideFrom, true>(billboardGui, "PlayerToHideFrom");
			Classes::Property<&Billboard::Size, true>(billboardGui, "Size");
			Classes::Property<&Billboard::StudsOffset, true>(billboardGui, "StudsOffset");
			Classes::Property<&Billboard::StudsOffsetWorldSpace, true>(billboardGui, "StudsOffsetWorldSpace");
			Classes::Property<&Billboard::ExtentsOffset, true>(billboardGui, "ExtentsOffset");
			Classes::Property<&Billboard::ExtentsOffsetWorldSpace, true>(
				billboardGui, "ExtentsOffsetWorldSpace"
			);
			Classes::Property<&Billboard::SizeOffset, true>(billboardGui, "SizeOffset");
			Classes::Property<&Billboard::AlwaysOnTop, true>(billboardGui, "AlwaysOnTop");
			Classes::Property<&Billboard::LightInfluence, true>(billboardGui, "LightInfluence");
			Classes::Property<&Billboard::Brightness, true>(billboardGui, "Brightness");
			Classes::Property<&Billboard::MaxDistance, true>(billboardGui, "MaxDistance");
			Classes::Property<&Billboard::DistanceStep, true>(billboardGui, "DistanceStep");
			Classes::Property<&Billboard::ClipsDescendants, true>(billboardGui, "ClipsDescendants");
			Classes::Property<&Billboard::Active, true>(billboardGui, "Active");

			// Read-only, and from the *derived* component rather than the
			// authored one - which is what makes it worth having at all. A script
			// fading a name tag by range wants the number its size was computed
			// from, and `SpatialCanvas::CurrentDistance` is that number. A world
			// nobody is drawing has no such component and the property answers
			// zero, which is the honest reading of "no camera has measured this".
			Classes::Computed(billboardGui, DerivedField<&SpatialCanvas::CurrentDistance>("CurrentDistance"));

			Classes::Property<&Padding::Top, true>(uiPadding, "PaddingTop");
			Classes::Property<&Padding::Bottom, true>(uiPadding, "PaddingBottom");
			Classes::Property<&Padding::Left, true>(uiPadding, "PaddingLeft");
			Classes::Property<&Padding::Right, true>(uiPadding, "PaddingRight");

			Classes::Property<&ListLayout::Padding>(uiListLayout, "Padding");
			Classes::Property<&ListLayout::Wraps>(uiListLayout, "Wraps");
			Classes::Computed(uiListLayout, EnumField<&ListLayout::Direction>("FillDirection"));
			Classes::Computed(uiListLayout, EnumField<&ListLayout::Horizontal>("HorizontalAlignment"));
			Classes::Computed(uiListLayout, EnumField<&ListLayout::Vertical>("VerticalAlignment"));
			Classes::Computed(uiListLayout, EnumField<&ListLayout::Order>("SortOrder"));
			Classes::Computed(uiListLayout, EnumField<&ListLayout::HorizontalFlex>("HorizontalFlex"));
			Classes::Computed(uiListLayout, EnumField<&ListLayout::VerticalFlex>("VerticalFlex"));
			Classes::Computed(uiListLayout, EnumField<&ListLayout::ItemLine>("ItemLineAlignment"));

			Classes::Property<&GridLayout::CellSize>(uiGridLayout, "CellSize");
			Classes::Property<&GridLayout::CellPadding>(uiGridLayout, "CellPadding");
			Classes::Property<&GridLayout::MaxCells>(uiGridLayout, "FillDirectionMaxCells");
			Classes::Computed(uiGridLayout, EnumField<&GridLayout::Direction>("FillDirection"));
			Classes::Computed(uiGridLayout, EnumField<&GridLayout::Corner>("StartCorner"));
			Classes::Computed(uiGridLayout, EnumField<&GridLayout::Horizontal>("HorizontalAlignment"));
			Classes::Computed(uiGridLayout, EnumField<&GridLayout::Vertical>("VerticalAlignment"));
			Classes::Computed(uiGridLayout, EnumField<&GridLayout::Order>("SortOrder"));

			Classes::Property<&TableLayout::Padding>(uiTableLayout, "Padding");
			Classes::Property<&TableLayout::FillEmptySpaceColumns>(uiTableLayout, "FillEmptySpaceColumns");
			Classes::Property<&TableLayout::FillEmptySpaceRows>(uiTableLayout, "FillEmptySpaceRows");
			Classes::Computed(uiTableLayout, EnumField<&TableLayout::Direction>("FillDirection"));
			Classes::Computed(uiTableLayout, EnumField<&TableLayout::Horizontal>("HorizontalAlignment"));
			Classes::Computed(uiTableLayout, EnumField<&TableLayout::Vertical>("VerticalAlignment"));
			Classes::Computed(uiTableLayout, EnumField<&TableLayout::Order>("SortOrder"));

			Classes::Property<&PageLayout::CurrentPage>(uiPageLayout, "CurrentPage");
			Classes::Property<&PageLayout::Padding>(uiPageLayout, "Padding");
			Classes::Property<&PageLayout::Circular>(uiPageLayout, "Circular");
			Classes::Computed(uiPageLayout, EnumField<&PageLayout::Direction>("FillDirection"));
			Classes::Computed(uiPageLayout, EnumField<&PageLayout::Order>("SortOrder"));
			Classes::Property<&PageLayout::Animated>(uiPageLayout, "Animated");
			Classes::Property<&PageLayout::TweenTime>(uiPageLayout, "TweenTime");
			Classes::Computed(uiPageLayout, EnumField<&PageLayout::Easing>("EasingStyle"));
			Classes::Computed(uiPageLayout, EnumField<&PageLayout::EasingWay>("EasingDirection"));

			Classes::Property<&AspectRatio::Ratio>(uiAspect, "AspectRatio");
			Classes::Computed(uiAspect, EnumField<&AspectRatio::Type>("AspectType"));
			Classes::Computed(uiAspect, EnumField<&AspectRatio::Dominant>("DominantAxis"));

			Classes::Property<&SizeLimits::Min>(uiSize, "MinSize");
			Classes::Property<&SizeLimits::Max>(uiSize, "MaxSize");

			Classes::Property<&TextSizeLimits::Min>(uiTextSize, "MinTextSize");
			Classes::Property<&TextSizeLimits::Max>(uiTextSize, "MaxTextSize");

			Classes::Property<&Corner::Radius, true>(uiCorner, "CornerRadius");

			Classes::Property<&Stroke::Color, true>(uiStroke, "Color");
			Classes::Property<&Stroke::Thickness, true>(uiStroke, "Thickness");
			Classes::Property<&Stroke::Transparency, true>(uiStroke, "Transparency");
			Classes::Property<&Stroke::Enabled, true>(uiStroke, "Enabled");
			Classes::Computed(uiStroke, EnumField<&Stroke::Apply>("ApplyStrokeMode"));
			Classes::Computed(uiStroke, EnumField<&Stroke::Join>("LineJoinMode"));
			Classes::Computed(uiStroke, EnumField<&Stroke::Sizing>("StrokeSizingMode"));
			Classes::Property<&Stroke::ZIndex, true>(uiStroke, "ZIndex");

			Classes::Property<&Scale::Factor, true>(uiScale, "Scale");

			Classes::Property<&Gradient::Color, true>(uiGradient, "Color");
			Classes::Property<&Gradient::Transparency, true>(uiGradient, "Transparency");
			Classes::Property<&Gradient::Offset, true>(uiGradient, "Offset");
			Classes::Property<&Gradient::Rotation, true>(uiGradient, "Rotation");
			Classes::Property<&Gradient::Enabled, true>(uiGradient, "Enabled");

			Classes::Property<&DragDetector::BoundingUI>(uiDragDetector, "BoundingUI");
			Classes::Property<&DragDetector::Axis>(uiDragDetector, "DragAxis");
			Classes::Property<&DragDetector::MinTranslation>(uiDragDetector, "MinDragTranslation");
			Classes::Property<&DragDetector::MaxTranslation>(uiDragDetector, "MaxDragTranslation");
			Classes::Property<&DragDetector::Enabled>(uiDragDetector, "Enabled");
			Classes::Computed(uiDragDetector, EnumField<&DragDetector::Style>("DragStyle"));
			Classes::Computed(uiDragDetector, EnumField<&DragDetector::Response>("ResponseStyle"));

			Classes::Property<&Binding::SourcePath>(uiBinding, "SourcePath");
			Classes::Property<&Binding::Attribute>(uiBinding, "Attribute");
			Classes::Property<&Binding::Target>(uiBinding, "Target");
			Classes::Property<&Binding::Fallback>(uiBinding, "Fallback");
			Classes::Computed(uiBinding, DerivedField<&BindingOutput::Value>("Value"));
			Classes::Computed(uiBinding, DerivedField<&BindingOutput::Valid>("Valid"));
			Classes::Property<&ModalScope::Enabled>(uiModalScope, "Enabled");
			Classes::Property<&AnimationPlayback::StartedAt>(uiAnimation, "StartTime");
			Classes::Property<&AnimationPlayback::Playing>(uiAnimation, "Playing");

			Classes::Property<&VirtualCollection::ItemCount>(uiVirtualCollection, "ItemCount");
			Classes::Property<&VirtualCollection::FixedExtent>(uiVirtualCollection, "FixedExtent");
			Classes::Property<&VirtualCollection::Revision>(uiVirtualCollection, "Revision");

			Classes::Property<&FlexItem::GrowRatio>(uiFlexItem, "GrowRatio");
			Classes::Property<&FlexItem::ShrinkRatio>(uiFlexItem, "ShrinkRatio");
			Classes::Computed(uiFlexItem, EnumField<&FlexItem::Mode>("FlexMode"));
			Classes::Computed(uiFlexItem, EnumField<&FlexItem::ItemLine>("ItemLineAlignment"));

			Classes::Property<&Adornment::Adornee, true>(pvAdornment, "Adornee");
			Classes::Property<&Adornment::Color, true>(pvAdornment, "Color3");
			Classes::Property<&Adornment::Transparency, true>(pvAdornment, "Transparency");
			Classes::Property<&Adornment::Visible, true>(pvAdornment, "Visible");
			Classes::Property<&Adornment::AlwaysOnTop, true>(pvAdornment, "AlwaysOnTop");
			Classes::Property<&Adornment::ZIndex, true>(pvAdornment, "ZIndex");
			Classes::Property<&AdornmentInteraction::Enabled>(pvAdornment, "InteractionEnabled");

			Classes::Property<&HandleShape::Offset>(handleAdornment, "CFrame");
			Classes::Property<&HandleShape::SizeRelativeOffset, true>(handleAdornment, "SizeRelativeOffset");
			Classes::Property<&BoxHandleShape::Size>(boxHandle, "Size");
			Classes::Property<&SphereHandleShape::Radius>(sphereHandle, "Radius");
			Classes::Property<&CylinderHandleShape::Radius>(cylinderHandle, "Radius");
			Classes::Property<&CylinderHandleShape::InnerRadius>(cylinderHandle, "InnerRadius");
			Classes::Property<&CylinderHandleShape::Height>(cylinderHandle, "Height");
			Classes::Property<&CylinderHandleShape::Angle>(cylinderHandle, "Angle");
			Classes::Property<&LineHandleShape::Length>(lineHandle, "Length");
			Classes::Property<&LineHandleShape::Thickness>(lineHandle, "Thickness");
			Classes::Property<&ConeHandleShape::Height>(coneHandle, "Height");
			Classes::Property<&ConeHandleShape::Radius>(coneHandle, "Radius");
			Classes::Property<&ConeHandleShape::Hollow>(coneHandle, "Hollow");
			Classes::Property<&HandlesShape::Faces>(handles, "Faces");
			Classes::Property<&ArcHandlesShape::Axes>(arcHandles, "Axes");

			Classes::Property<&Highlight::Adornee, true>(highlight, "Adornee");
			Classes::Property<&Highlight::Enabled, true>(highlight, "Enabled");
			Classes::Property<&Highlight::FillColor, true>(highlight, "FillColor");
			Classes::Property<&Highlight::FillTransparency, true>(highlight, "FillTransparency");
			Classes::Property<&Highlight::OutlineColor, true>(highlight, "OutlineColor");
			Classes::Property<&Highlight::OutlineTransparency, true>(highlight, "OutlineTransparency");
			Classes::Computed(highlight, EnumField<&Highlight::DepthMode>("DepthMode"));

			Classes::Property<&GuiServiceState::SelectedObject>(guiService, "SelectedObject");
			Classes::Property<&GuiServiceState::MenuIsOpen>(guiService, "MenuIsOpen");
			Classes::Property<&GuiServiceState::AutoSelectGuiEnabled>(guiService, "AutoSelectGuiEnabled");
			PropertyDescriptor topbarInset;
			topbarInset.Name = core::Name("TopbarInset");
			topbarInset.Type = PropertyType::Rect;
			topbarInset.Size = sizeof(core::Rect);
			topbarInset.Kind = PropertyKind::Computed;
			topbarInset.Writable = false;
			topbarInset.Reads = &ComponentSet::Intern({Components::Of<ScreenAreas>()});
			topbarInset.Writes = &ComponentSet::Intern({});
			topbarInset.Get = [](const ecs::Store &store, ecs::Entity service, void *out) {
				const auto *areas = store.Get<ScreenAreas>(service);
				*static_cast<core::Rect *>(out) =
					areas != nullptr ? areas->Of(ScreenInsets::TopbarSafeInsets) : core::Rect{};
				return true;
			};
			Classes::Computed(guiService, topbarInset);

			// Referenced so the compiler does not warn about ids the tree needs
			// and no property hangs off. Each is a real class a script may
			// name; none of them adds a property its base has not got.
			(void)canvasGroup;
			(void)dockWidget;
			(void)uiScale;
			(void)uiBinding;
			(void)uiModalScope;
			(void)uiVirtualCollection;
			// **The three that were `Reserved until the renderer consumes them`,
			// declared at v0.17 now that it does.** They were absent rather than
			// answering a default on `SoundService.cpp`'s rule - a property with
			// nothing behind it reads as decided - and what was actually behind
			// them was nothing at all: `AdornmentGeometry` had no caller and
			// there was no pass to draw its lines.
			//
			// `SelectionSphere` shares the component and therefore the three
			// properties, which is Roblox's arrangement: both are a
			// `PVAdornment` with an outline and a surface, and only the shape a
			// drawer makes of them differs.
			for (const ClassId klass : {selectionBox, selectionSphere}) {
				Classes::Property<&SelectionOutline::LineThickness>(klass, "LineThickness");
				Classes::Property<&SelectionOutline::SurfaceColor>(klass, "SurfaceColor3");
				Classes::Property<&SelectionOutline::SurfaceTransparency>(klass, "SurfaceTransparency");
			}

			(void)boxHandle;
			(void)sphereHandle;
			(void)cylinderHandle;
			(void)lineHandle;
			(void)coneHandle;
			(void)handles;
			(void)arcHandles;

			// Every builtin declaration gets a stable inspector section here;
			// focused overrides keep mixed classes grouped by what each property means.
			for (const ClassId owner : {guiService, uiDragDetector, uiModalScope, layerCollector})
				TagDeclaredProperties(owner, core::Name("Behavior"));
			for (const ClassId owner :
				 {guiBase2d,
				  guiObject,
				  scrollingFrame,
				  uiPadding,
				  uiListLayout,
				  uiGridLayout,
				  uiTableLayout,
				  uiPageLayout,
				  uiAspect,
				  uiSize,
				  uiTextSize,
				  screenGui})
				TagDeclaredProperties(owner, core::Name("Layout"));
			for (const ClassId owner :
				 {pvAdornment,
				  highlight,
				  selectionBox,
				  selectionSphere,
				  canvasGroup,
				  uiMask,
				  uiCorner,
				  uiStroke,
				  uiGradient})
				TagDeclaredProperties(owner, core::Name("Appearance"));
			for (const ClassId owner :
				 {handleAdornment,
				  boxHandle,
				  sphereHandle,
				  cylinderHandle,
				  lineHandle,
				  coneHandle,
				  handles,
				  arcHandles})
				TagDeclaredProperties(owner, core::Name("Geometry"));
			for (const ClassId owner : {textButton, textLabel, textBox})
				TagDeclaredProperties(owner, core::Name("Text"));
			for (const ClassId owner : {imageButton, imageLabel})
				TagDeclaredProperties(owner, core::Name("Image"));
			TagDeclaredProperties(videoFrame, core::Name("Video"));
			for (const ClassId owner : {layerCollector, surfaceGui, billboardGui, viewportFrame})
				TagDeclaredProperties(owner, core::Name("Rendering"));
			for (const ClassId owner :
				 {nodeCanvasClass,
				  nodeCanvasNode,
				  nodeCanvasGroup,
				  nodeCanvasPort,
				  nodeCanvasLink,
				  nodeCanvasWaypoint,
				  nodeCanvasWidget,
				  uiBinding,
				  uiVirtualCollection})
				TagDeclaredProperties(owner, core::Name("Data"));
			// What a node canvas looks like reads as appearance, apart from its graph.
			for (const std::string_view property :
				 {"GridStyle", "GridColor3", "GridTransparency", "SelectionColor3"})
				TagProperty(nodeCanvasClass, property, "Appearance");
			for (const std::string_view property :
				 {"AccentColor3",
				  "TitleColor3",
				  "Icon",
				  "Subtitle",
				  "Footer",
				  "Badge",
				  "CornerRadius",
				  "ShowHeader",
				  "Collapsed"})
				TagProperty(nodeCanvasNode, property, "Appearance");
			for (const std::string_view property : {"Label", "Shape", "ShowLabel"})
				TagProperty(nodeCanvasPort, property, "Appearance");
			for (const std::string_view property :
				 {"Route", "Dashed", "ShowInsertButton", "BlendPortColors", "ValueText", "ShowValue"})
				TagProperty(nodeCanvasLink, property, "Appearance");
			for (const std::string_view property : {"TextColor3", "TextSize"})
				TagProperty(nodeCanvasWidget, property, "Appearance");
			for (const ClassId owner : {uiScale, uiFlexItem})
				TagDeclaredProperties(owner, core::Name("Layout"));
			TagDeclaredProperties(uiAnimation, core::Name("Animation"));
			TagDeclaredProperties(Classes::Find(core::Name("UITheme")), core::Name("Appearance"));
			TagDeclaredProperties(Classes::Find(core::Name("UIStyle")), core::Name("Data"));

			for (const std::string_view property : {"AbsolutePosition", "AbsoluteSize", "AbsoluteRotation"})
				TagProperty(guiBase2d, property, "Layout");
			for (const std::string_view property : {"AutoLocalize", "RootLocalizationTable"})
				TagProperty(guiBase2d, property, "Localization");
			for (const ClassId owner : {guiObject}) {
				for (const std::string_view property :
					 {"Visible",
					  "Active",
					  "Selectable",
					  "Interactable",
					  "NextSelectionUp",
					  "NextSelectionDown",
					  "NextSelectionLeft",
					  "NextSelectionRight",
					  "SelectionOrder"})
					TagProperty(owner, property, "Behavior");
				for (const std::string_view property :
					 {"BackgroundColor3",
					  "BackgroundTransparency",
					  "BorderColor3",
					  "BorderSizePixel",
					  "BorderMode",
					  "SelectionImageObject"})
					TagProperty(owner, property, "Appearance");
			}
			TagProperty(layerCollector, "Theme", "Appearance");
			TagProperty(guiButton, "AutoButtonColor", "Appearance");
			TagProperty(guiButton, "Modal", "Behavior");
			TagProperty(guiButton, "Selected", "Behavior");
			TagProperty(guiObject, "ZIndex", "Rendering");
			TagProperty(guiObject, "LayoutOrder", "Layout");
			TagProperty(guiObject, "ClipsDescendants", "Behavior");
			for (const std::string_view property : {"ReferenceResolution", "ScaleMode"})
				TagProperty(layerCollector, property, "Layout");
			for (const std::string_view property :
				 {"Enabled", "DisplayOrder", "ResetOnSpawn", "ZIndexBehavior"})
				TagProperty(layerCollector, property, "Behavior");
			TagProperty(screenGui, "IgnoreGuiInset", "Layout");
			TagProperty(screenGui, "ClipToDeviceSafeArea", "Layout");
			TagProperty(screenGui, "SafeAreaCompatibility", "Layout");
			TagProperty(screenGui, "ScreenInsets", "Layout");
			TagProperty(uiMask, "CornerRadius", "Geometry");
			TagProperty(uiMask, "Enabled", "Behavior");
			TagProperty(uiStroke, "Enabled", "Behavior");
			TagProperty(uiGradient, "Enabled", "Behavior");
			for (const std::string_view property :
				 {"ScrollingEnabled", "ElasticBehavior", "ScrollingDirection"})
				TagProperty(scrollingFrame, property, "Behavior");
			TagProperty(scrollingFrame, "ScrollBarThickness", "Geometry");
			TagProperty(pvAdornment, "Adornee", "Geometry");
			TagProperty(highlight, "Adornee", "Geometry");
			TagProperty(highlight, "Enabled", "Behavior");
			TagProperty(highlight, "DepthMode", "Rendering");
			TagProperty(pvAdornment, "Visible", "Rendering");
			TagProperty(pvAdornment, "AlwaysOnTop", "Rendering");
			TagProperty(pvAdornment, "ZIndex", "Rendering");
			TagProperty(pvAdornment, "InteractionEnabled", "Behavior");
			for (const ClassId owner : {selectionBox, selectionSphere})
				TagProperty(owner, "LineThickness", "Geometry");
			for (const ClassId owner : {textButton, textLabel, textBox}) {
				for (const std::string_view property :
					 {"TextColor3", "TextTransparency", "TextStrokeColor3", "TextStrokeTransparency"})
					TagProperty(owner, property, "Appearance");
			}
			TagProperty(textBox, "PlaceholderColor3", "Appearance");
			for (const ClassId owner : {imageButton, imageLabel})
				for (const std::string_view property : {"ImageColor3", "ImageTransparency"})
					TagProperty(owner, property, "Appearance");
			for (const std::string_view property :
				 {"ScrollBarImageColor3",
				  "ScrollBarImageTransparency",
				  "TopImage",
				  "MidImage",
				  "BottomImage"})
				TagProperty(scrollingFrame, property, "Appearance");
			for (const std::string_view property :
				 {"CanvasPosition", "Zoom", "MinimumZoom", "MaximumZoom", "GridSize", "GridVisible"})
				TagProperty(nodeCanvasClass, property, "Layout");
			TagProperty(viewportFrame, "CurrentCamera", "Camera");
			TagProperty(viewportFrame, "ResolutionScale", "Rendering");
			for (const std::string_view property : {"Ambient", "LightColor", "LightDirection"})
				TagProperty(viewportFrame, property, "Lighting");
			for (const std::string_view property : {"ImageColor3", "ImageTransparency"})
				TagProperty(viewportFrame, property, "Appearance");
			for (const std::string_view property :
				 {"UpdateMode", "UpdateEveryFrames", "InvalidationRevision"})
				TagProperty(viewportFrame, property, "Rendering");
			TagProperty(viewportFrame, "PhysicsEnabled", "Behavior");
			for (const std::string_view property : {"AlwaysOnTop", "LightInfluence", "Brightness"}) {
				TagProperty(surfaceGui, property, "Lighting");
				TagProperty(billboardGui, property, "Lighting");
			}
			for (const std::string_view property : {"ClipsDescendants", "Active"}) {
				TagProperty(surfaceGui, property, "Behavior");
				TagProperty(billboardGui, property, "Behavior");
			}
			TagProperty(surfaceGui, "ToolPunchThroughDistance", "Behavior");
			TagProperty(billboardGui, "PlayerToHideFrom", "Player");
			for (const std::string_view property :
				 {"Adornee", "PixelsPerStud", "CanvasSize", "ZOffset", "MaxDistance", "SizingMode", "Face"})
				TagProperty(surfaceGui, property, "Layout");
			for (const std::string_view property :
				 {"Adornee",
				  "Size",
				  "StudsOffset",
				  "StudsOffsetWorldSpace",
				  "ExtentsOffset",
				  "ExtentsOffsetWorldSpace",
				  "SizeOffset",
				  "MaxDistance",
				  "DistanceStep"})
				TagProperty(billboardGui, property, "Layout");

			Classes::Document(guiBase2d, GUI_BASE_2D_PROPERTY_DOCS);
			Classes::Document(guiObject, GUI_OBJECT_PROPERTY_DOCS);
			const std::array texts{textButton, textLabel, textBox};
			detail::DeclareModifierProperties(guiObject, texts);

			// Settings the mode beside them can switch off.
			constexpr auto flexes = [](const ecs::Store &store, ecs::Entity instance) {
				const FlexItem *item = store.Get<FlexItem>(instance);
				return item != nullptr && item->Mode == FlexMode::Custom;
			};
			for (const std::string_view property : {"GrowRatio", "ShrinkRatio"})
				Classes::SetApplies(uiFlexItem, property, flexes);
			Classes::SetApplies(surfaceGui, "CanvasSize", [](const ecs::Store &store, ecs::Entity instance) {
				const Surface *surface = store.Get<Surface>(instance);
				return surface != nullptr && surface->Sizing == SurfaceSizingMode::FixedSize;
			});
			Classes::SetApplies(
				surfaceGui, "PixelsPerStud", [](const ecs::Store &store, ecs::Entity instance) {
					const Surface *surface = store.Get<Surface>(instance);
					return surface != nullptr && surface->Sizing != SurfaceSizingMode::FixedSize;
				}
			);
			for (const ClassId owner : {textButton, textLabel, textBox})
				Classes::Document(owner, TEXT_PROPERTY_DOCS);
			Classes::Document(textBox, TEXT_BOX_PROPERTY_DOCS);
			for (const ClassId owner : {imageButton, imageLabel})
				Classes::Document(owner, IMAGE_PROPERTY_DOCS);
			Classes::Document(imageButton, IMAGE_BUTTON_PROPERTY_DOCS);
			Classes::Document(guiButton, GUI_BUTTON_PROPERTY_DOCS);
			Classes::Document(scrollingFrame, SCROLLING_FRAME_PROPERTY_DOCS);
			Classes::Document(nodeCanvasClass, NODE_CANVAS_PROPERTY_DOCS);
			Classes::Document(nodeCanvasNode, NODE_CANVAS_NODE_PROPERTY_DOCS);
			Classes::Document(nodeCanvasGroup, NODE_CANVAS_GROUP_PROPERTY_DOCS);
			Classes::Document(nodeCanvasPort, NODE_CANVAS_PORT_PROPERTY_DOCS);
			Classes::Document(nodeCanvasLink, NODE_CANVAS_LINK_PROPERTY_DOCS);
			Classes::Document(nodeCanvasWaypoint, NODE_CANVAS_WAYPOINT_PROPERTY_DOCS);
			Classes::Document(nodeCanvasWidget, NODE_CANVAS_WIDGET_PROPERTY_DOCS);
			Classes::Document(canvasGroup, CANVAS_GROUP_PROPERTY_DOCS);
			Classes::Document(uiMask, UI_MASK_PROPERTY_DOCS);
			Classes::Document(viewportFrame, VIEWPORT_FRAME_PROPERTY_DOCS);
			Classes::Document(videoFrame, VIDEO_FRAME_PROPERTY_DOCS);
			Classes::Document(layerCollector, LAYER_COLLECTOR_PROPERTY_DOCS);
			Classes::Document(screenGui, SCREEN_GUI_PROPERTY_DOCS);
			Classes::Document(surfaceGui, SURFACE_GUI_PROPERTY_DOCS);
			Classes::Document(billboardGui, BILLBOARD_GUI_PROPERTY_DOCS);
			Classes::Document(uiPadding, UI_PADDING_PROPERTY_DOCS);
			Classes::Document(uiListLayout, UI_LIST_LAYOUT_PROPERTY_DOCS);
			Classes::Document(uiGridLayout, UI_GRID_LAYOUT_PROPERTY_DOCS);
			Classes::Document(uiTableLayout, UI_TABLE_LAYOUT_PROPERTY_DOCS);
			Classes::Document(uiPageLayout, UI_PAGE_LAYOUT_PROPERTY_DOCS);
			Classes::Document(uiAspect, UI_ASPECT_PROPERTY_DOCS);
			Classes::Document(uiSize, UI_SIZE_PROPERTY_DOCS);
			Classes::Document(uiTextSize, UI_TEXT_SIZE_PROPERTY_DOCS);
			Classes::Document(uiCorner, UI_CORNER_PROPERTY_DOCS);
			Classes::Document(uiStroke, UI_STROKE_PROPERTY_DOCS);
			Classes::Document(uiScale, UI_SCALE_PROPERTY_DOCS);
			Classes::Document(uiGradient, UI_GRADIENT_PROPERTY_DOCS);
			Classes::Document(uiDragDetector, UI_DRAG_DETECTOR_PROPERTY_DOCS);
			Classes::Document(uiBinding, UI_BINDING_PROPERTY_DOCS);
			Classes::Document(uiModalScope, UI_MODAL_SCOPE_PROPERTY_DOCS);
			Classes::Document(uiAnimation, UI_ANIMATION_PROPERTY_DOCS);
			Classes::Document(uiVirtualCollection, UI_VIRTUAL_COLLECTION_PROPERTY_DOCS);
			Classes::Document(uiFlexItem, UI_FLEX_ITEM_PROPERTY_DOCS);
			Classes::Document(pvAdornment, PV_ADORNMENT_PROPERTY_DOCS);
			Classes::Document(highlight, HIGHLIGHT_PROPERTY_DOCS);
			for (const ClassId owner : {selectionBox, selectionSphere})
				Classes::Document(owner, SELECTION_OUTLINE_PROPERTY_DOCS);
			Classes::Document(handleAdornment, HANDLE_ADORNMENT_PROPERTY_DOCS);
			Classes::Document(boxHandle, BOX_HANDLE_PROPERTY_DOCS);
			Classes::Document(sphereHandle, SPHERE_HANDLE_PROPERTY_DOCS);
			Classes::Document(cylinderHandle, CYLINDER_HANDLE_PROPERTY_DOCS);
			Classes::Document(lineHandle, LINE_HANDLE_PROPERTY_DOCS);
			Classes::Document(coneHandle, CONE_HANDLE_PROPERTY_DOCS);
			Classes::Document(handles, HANDLES_PROPERTY_DOCS);
			Classes::Document(arcHandles, ARC_HANDLES_PROPERTY_DOCS);
			Classes::Document(guiService, GUI_SERVICE_PROPERTY_DOCS);

			return guiObject;
		}
	}

	ecs::ClassId RegisterGuiClasses() {
		static const ClassId object = BuildTree();
		return object;
	}

	ecs::ClassId GuiClass(std::string_view name) {
		return Classes::Find(core::Name(name));
	}

	std::span<const std::string_view> GuiClassNames() {
		return CLASS_NAMES;
	}
}
