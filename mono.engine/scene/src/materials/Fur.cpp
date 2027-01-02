#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/StrandStyle.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		// Each field needs functions of its own, because a descriptor holds plain pointers.
		constexpr size_t MOST_FIELDS = 64;

		// A number of the shader that is no part of the style.
		struct CoatNumber {
			const char *Key;
			const char *Property;
			float Least, Most;
			const char *Help;
		};
		constexpr CoatNumber NUMBERS[] = {
			{"size", "Size", 0.001f, 1000.0f, "Metres that every length of the coat is a share of"},
			{"height", "Height", 0.0f, 4.0f, "How far the outermost layer stands off the skin, in sizes"},
			{"droop", "Droop", 0.0f, 8.0f, "How far strands lean down"},
			{"wind", "Wind", 0.0f, 8.0f, "How far strands lean with the wind"},
		};

		ecs::PropertyDescriptor CoatProperty(std::string_view name, ecs::PropertyType type, size_t size) {
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = type;
			property.Size = static_cast<uint32_t>(size);
			property.Kind = ecs::PropertyKind::Computed;
			// Documents hold `MaterialTexture0`, `MaterialTexture1` and `Parameters`.
			property.DocumentWritable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<MaterialRef>()});
			property.Writes = property.Reads;
			return property;
		}

		// The style of a coat. Without one, or with a faulty one, it is the usual.
		StrandStyle StyleOf(const MaterialRef &coat) {
			StrandStyle style;
			(void)ParseStrandStyle(coat.MaterialTexture1.Text(), style);
			return style;
		}

		// Writes only what differs, as a write draws every part again that wears the coat.
		bool PutStyle(ecs::Store &store, ecs::Entity coat, const StrandStyle &style) {
			const core::Name text(FormatStrandStyle(style));
			if (store.Get<MaterialRef>(coat)->MaterialTexture1 != text)
				store.GetMutable<MaterialRef>(coat)->MaterialTexture1 = text;
			return true;
		}

		// The property of a style field: its key with a capital, in the spelling scripts have, and
		// `Color` after a colour.
		std::string PropertyOf(const StrandField &field) {
			std::string name(field.Key);
			if (const size_t at = name.find("colour"); at != name.npos) name.erase(at + 4, 1);
			name.front() = static_cast<char>(name.front() - 'a' + 'A');
			if (field.Count == 3) name += "Color";
			return name;
		}

		// What the property does, with its range.
		std::string HelpOf(std::string_view help, std::optional<std::pair<float, float>> range = {}) {
			std::string text(help);
			if (range) {
				char number[32];
				const char *between = ", ";
				for (const float bound : {range->first, range->second}) {
					text += std::exchange(between, " to ");
					text.append(number, std::to_chars(number, number + sizeof(number), bound).ptr);
				}
			}
			return text + '.';
		}

		template <size_t Index> bool GetField(const ecs::Store &store, ecs::Entity instance, void *out) {
			const MaterialRef *const coat = store.Get<MaterialRef>(instance);
			if (coat == nullptr) return false;
			const StrandField &field = StrandFields()[Index];
			const StrandStyle style = StyleOf(*coat);
			const std::span<const float> value = StrandValue(style, field);
			if (field.Choice != nullptr)
				*static_cast<core::Name *>(out) = core::Name(StyleMember(field, value[0]));
			else if (field.Count == 3)
				*static_cast<core::Color3 *>(out) = {value[0], value[1], value[2]};
			else if (field.Kind == StyleKind::Switch)
				*static_cast<bool *>(out) = value[0] >= 0.5f;
			else if (field.Kind == StyleKind::Whole)
				*static_cast<int32_t *>(out) = static_cast<int32_t>(value[0]);
			else
				*static_cast<float *>(out) = value[0];
			return true;
		}

		template <size_t Index> bool SetField(ecs::Store &store, ecs::Entity instance, const void *value) {
			const MaterialRef *const coat = store.Get<MaterialRef>(instance);
			if (coat == nullptr) return false;
			const StrandField &field = StrandFields()[Index];
			StrandStyle style = StyleOf(*coat);
			const std::span<float> to = StrandValue(style, field);
			if (field.Choice != nullptr) {
				if (!SetStyleMember(field, static_cast<const core::Name *>(value)->Text(), to[0]))
					return false;
			} else if (field.Count == 3) {
				const core::Color3 &colour = *static_cast<const core::Color3 *>(value);
				std::ranges::copy(std::array{colour.R, colour.G, colour.B}, to.begin());
			} else if (field.Kind == StyleKind::Switch) {
				to[0] = *static_cast<const bool *>(value) ? 1.0f : 0.0f;
			} else if (field.Kind == StyleKind::Whole) {
				to[0] = static_cast<float>(*static_cast<const int32_t *>(value));
			} else {
				to[0] = *static_cast<const float *>(value);
			}
			for (float &number : to) {
				if (!std::isfinite(number)) return false;
				number = FitStyleValue(field, number);
			}
			return PutStyle(store, instance, style);
		}

		// Whether the drawing of this coat reads the field.
		template <size_t Index> bool FieldApplies(const ecs::Store &store, ecs::Entity instance) {
			const MaterialRef *const coat = store.Get<MaterialRef>(instance);
			return coat != nullptr &&
				   StyleUses(StrandFields()[Index], static_cast<StrandDrawing>(StyleOf(*coat).Drawn));
		}

		struct FieldAccess {
			bool (*Get)(const ecs::Store &, ecs::Entity, void *);
			bool (*Set)(ecs::Store &, ecs::Entity, const void *);
			bool (*Applies)(const ecs::Store &, ecs::Entity);
		};
		constexpr auto ACCESS = []<size_t... Index>(std::index_sequence<Index...>) {
			return std::array{FieldAccess{GetField<Index>, SetField<Index>, FieldApplies<Index>}...};
		}(std::make_index_sequence<MOST_FIELDS>{});

		ecs::PropertyDescriptor FieldProperty(size_t index) {
			const StrandField &field = StrandFields()[index];
			ecs::PropertyType type = ecs::PropertyType::Float;
			size_t size = sizeof(float);
			if (field.Choice != nullptr)
				type = ecs::PropertyType::Enum, size = sizeof(core::Name);
			else if (field.Count == 3)
				type = ecs::PropertyType::Color3, size = sizeof(core::Color3);
			else if (field.Kind == StyleKind::Switch)
				type = ecs::PropertyType::Bool, size = sizeof(bool);
			else if (field.Kind == StyleKind::Whole)
				type = ecs::PropertyType::Int32, size = sizeof(int32_t);
			ecs::PropertyDescriptor property = CoatProperty(PropertyOf(field), type, size);
			if (field.Choice != nullptr) property.EnumName = core::Name(field.Choice->Name);
			property.Get = ACCESS[index].Get;
			property.Set = ACCESS[index].Set;
			if (field.For != 0) property.Applies = ACCESS[index].Applies;
			return property;
		}

		template <size_t Index> ecs::PropertyDescriptor NumberProperty() {
			ecs::PropertyDescriptor property =
				CoatProperty(NUMBERS[Index].Property, ecs::PropertyType::Float, sizeof(float));
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const MaterialRef *const coat = store.Get<MaterialRef>(instance);
				const MaterialParameter *const number = FurLayout().Find(NUMBERS[Index].Key);
				if (coat == nullptr || number == nullptr) return false;
				*static_cast<float *>(out) = (coat->ParameterMask >> number->Offset & 1u) != 0
												 ? coat->Parameters[number->Offset]
												 : number->Default[0];
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const MaterialRef *const held = store.Get<MaterialRef>(instance);
				const MaterialParameter *const number = FurLayout().Find(NUMBERS[Index].Key);
				const float given = *static_cast<const float *>(value);
				if (held == nullptr || number == nullptr || !std::isfinite(given)) return false;
				const float fitted = std::clamp(given, NUMBERS[Index].Least, NUMBERS[Index].Most);
				const auto mask = static_cast<uint16_t>(held->ParameterMask | 1u << number->Offset);
				if (held->ParameterMask == mask && held->Parameters[number->Offset] == fitted) return true;
				MaterialRef *const coat = store.GetMutableImmediate<MaterialRef>(instance);
				coat->Parameters[number->Offset] = fitted;
				coat->ParameterMask = mask;
				return true;
			};
			return property;
		}

		// `CoatMap`: the texture `coat` of the shader.
		ecs::PropertyDescriptor CoatMapProperty() {
			ecs::PropertyDescriptor property =
				CoatProperty("CoatMap", ecs::PropertyType::Name, sizeof(core::Name));
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const MaterialRef *const coat = store.Get<MaterialRef>(instance);
				if (coat == nullptr) return false;
				*static_cast<core::Name *>(out) = coat->MaterialTexture0;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const MaterialRef *const coat = store.Get<MaterialRef>(instance);
				if (coat == nullptr) return false;
				const core::Name map = *static_cast<const core::Name *>(value);
				if (coat->MaterialTexture0 != map)
					store.GetMutableImmediate<MaterialRef>(instance)->MaterialTexture0 = map;
				return true;
			};
			return property;
		}

		// `Style`: every style property as the one line of text.
		ecs::PropertyDescriptor StyleProperty() {
			ecs::PropertyDescriptor property =
				CoatProperty("Style", ecs::PropertyType::String, sizeof(std::string));
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const MaterialRef *const coat = store.Get<MaterialRef>(instance);
				if (coat == nullptr) return false;
				*static_cast<std::string *>(out) = FormatStrandStyle(StyleOf(*coat));
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				StrandStyle style;
				return store.Has<MaterialRef>(instance) &&
					   ParseStrandStyle(*static_cast<const std::string *>(value), style) &&
					   PutStyle(store, instance, style);
			};
			return property;
		}

		ecs::ClassId RegisterFurClass() {
			const ecs::ClassId fur = ecs::Classes::Register(
				"Fur", MaterialClass(), std::array{ecs::Components::Of<MaterialRef>()}
			);
			MaterialRef usual;
			usual.Shader = core::Name(FUR_SHADER);
			ecs::Classes::Default(fur, usual);

			// The text of a description has to outlive the class table.
			struct Entry {
				std::string Property, Help;
				std::string_view Group;
			};
			static std::vector<Entry> entries;
			const auto declare =
				[&](const ecs::PropertyDescriptor &property, std::string_view group, std::string help) {
					ecs::Classes::Computed(fur, property);
					entries.push_back({std::string(property.Name.Text()), std::move(help), group});
				};
			[&]<size_t... Index>(std::index_sequence<Index...>) {
				(declare(
					 NumberProperty<Index>(),
					 "Coat",
					 HelpOf(NUMBERS[Index].Help, {{NUMBERS[Index].Least, NUMBERS[Index].Most}})
				 ),
				 ...);
			}(std::make_index_sequence<std::size(NUMBERS)>{});
			declare(
				CoatMapProperty(),
				"Coat",
				"The picture that says in red how much of the height grows, and in green and blue which way "
				"it "
				"lies along the picture. Half is upright."
			);
			declare(
				StyleProperty(),
				"Coat",
				"Every property below as one line of text, as the Strand Editor copies it. A faulty text is "
				"refused."
			);
			const std::span<const StrandField> fields = StrandFields();
			for (size_t index = 0; index < std::min(fields.size(), MOST_FIELDS); ++index) {
				const StrandField &field = fields[index];
				if (field.Choice != nullptr)
					ecs::EnumTable::Register(field.Choice->Name, field.Choice->Members);
				const bool ranged =
					field.Choice == nullptr && field.Count == 1 && field.Kind != StyleKind::Switch;
				declare(
					FieldProperty(index),
					field.Group,
					ranged ? HelpOf(field.Help, {{field.Least, field.Most}}) : HelpOf(field.Help)
				);
			}
			std::vector<ecs::PropertyDoc> docs;
			for (const Entry &entry : entries) {
				(void)ecs::Classes::SetPropertiesTag(fur, entry.Property, core::Name(entry.Group));
				docs.push_back({entry.Property, entry.Help});
			}
			ecs::Classes::Document(fur, docs);
			return fur;
		}
	}

	const MaterialLayout &FurLayout() {
		static const MaterialLayout layout =
			ParseMaterialLayout(StockSurfaceShader(FUR_SHADER).value_or(std::string_view{}));
		return layout;
	}

	ecs::ClassId FurClass() {
		static const ecs::ClassId fur = RegisterFurClass();
		return fur;
	}
}
