// Stacks of biomes for scripts: `ScatterService`.
//
// A stack is a table with the fields of its text, spelt with a capital: `cover` is `Cover`. The
// field tables of `scene/materials/ScatterStyle.hpp` are walked both ways, so a number the editor
// has a slider for is one a script can set, and nothing here names them.
//
// Every method takes and answers values. Only `GetBiomesAt` looks at the world, and none changes it:
// a script puts a stack on a Material with `material:SetMaterialTexture("scatter", text)`.
//
// @tier L9 · shared

#include "OptionTable.hpp"

#include <engine/ecs/PropertyType.hpp>
#include <engine/scene/materials/ScatterMaterial.hpp>
#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScatterService.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	namespace {
		using scene::ScatterStyle;
		using scene::StyleField;

		constexpr size_t MAXIMUM_STACK_BYTES = 256 * 1024;

		[[noreturn]] void RefuseScatter(ScriptCall &call, const std::string &message) {
			call.Raise(message.c_str());
			std::abort();
		}

		ScriptValue ScatterText(std::string_view text) {
			ScriptValue value{ValueTag::String};
			value.Text = std::string(text);
			return value;
		}
		ScriptValue ScatterNumber(double number) {
			ScriptValue value{ValueTag::Number};
			value.Number = number;
			return value;
		}

		// `cover` in the text is `Cover` in a table.
		std::string TableKey(std::string_view key) {
			std::string name(key);
			if (name[0] >= 'a' && name[0] <= 'z') name[0] = static_cast<char>(name[0] - 'a' + 'A');
			return name;
		}

		// Appends every field of a style: a choice as its word, a switch as a boolean.
		void PutFields(ScriptValue &table, std::span<const StyleField> fields, const float *values) {
			for (const StyleField &field : fields) {
				const float *const from = values + field.Index;
				ScriptValue value;
				if (field.Count == 3) {
					value.Tag = ValueTag::Color3;
					value.Colour = {from[0], from[1], from[2]};
				} else if (!field.Options.empty()) {
					value = ScatterText(scene::StyleOption(field, static_cast<uint32_t>(from[0])));
				} else if (field.Key == "show") {
					value.Tag = from[0] >= 0.5f ? ValueTag::True : ValueTag::False;
					value.Boolean = from[0] >= 0.5f;
				} else {
					value = ScatterNumber(from[0]);
				}
				table.Entries.emplace_back(TableKey(field.Key), std::move(value));
			}
		}

		// Reads the named fields of `table`, which keep their default when they are left out.
		// `Name` and `In` go to their strings, and `lists` names what the caller reads itself.
		void TakeFields(
			ScriptCall &call,
			const ScriptValue &table,
			std::span<const StyleField> fields,
			float *values,
			const char *what,
			std::string *name,
			std::string *in,
			std::initializer_list<std::string_view> lists = {}
		) {
			if (table.Tag != ValueTag::Map && !(table.Tag == ValueTag::Array && table.Items.empty()))
				RefuseScatter(call, std::string(what) + " must be a table of named fields");
			for (const auto &[key, value] : table.Entries) {
				if (std::ranges::find(lists, key) != lists.end()) continue;
				std::string *const text = key == "Name" ? name : key == "In" ? in : nullptr;
				if (text != nullptr) {
					if (value.Tag != ValueTag::String) RefuseScatter(call, "'" + key + "' must be a string");
					*text = value.Text;
					continue;
				}
				const auto field = std::ranges::find_if(fields, [&](const StyleField &one) {
					return TableKey(one.Key) == key;
				});
				if (field == fields.end())
					RefuseScatter(call, std::string(what) + " has no field '" + key + "'");
				std::string written = std::string(field->Key) + "=";
				float *const to = values + field->Index;
				if (field->Count == 3 && value.Tag == ValueTag::Color3) {
					const float channels[] = {value.Colour.R, value.Colour.G, value.Colour.B};
					for (size_t at = 0; at < 3; ++at) {
						if (!std::isfinite(channels[at])) RefuseScatter(call, "'" + key + "' must be finite");
						to[at] = std::clamp(channels[at], field->Least, field->Most);
					}
					continue;
				}
				if (field->Count == 1 && value.Tag == ValueTag::Number && std::isfinite(value.Number)) {
					const auto number = static_cast<float>(value.Number);
					to[0] = std::clamp(field->Whole ? std::round(number) : number, field->Least, field->Most);
					continue;
				}
				if (field->Key == "show" && (value.Tag == ValueTag::True || value.Tag == ValueTag::False)) {
					to[0] = value.Tag == ValueTag::True ? 1.0f : 0.0f;
					continue;
				}
				if (!field->Options.empty() && value.Tag == ValueTag::String) {
					std::string problem;
					if (scene::ReadStyleFields(written + value.Text, fields, values, what, &problem))
						continue;
					RefuseScatter(call, problem);
				}
				RefuseScatter(
					call,
					"'" + key + "' must be " +
						(field->Count == 3		   ? std::string("a Color3")
						 : !field->Options.empty() ? "one of " + std::string(field->Options)
												   : std::string("a number"))
				);
			}
		}

		ScriptValue TableOf(const ScatterStyle &style) {
			ScriptValue out{ValueTag::Map};
			PutFields(out, scene::ScatterCommonFields(), reinterpret_cast<const float *>(&style.Common));
			ScriptValue biomes{ValueTag::Array}, plants{ValueTag::Array};
			const auto open = [](const std::string &name, const std::string &in) {
				ScriptValue entry{ValueTag::Map};
				entry.Entries.emplace_back("Name", ScatterText(name));
				if (!in.empty()) entry.Entries.emplace_back("In", ScatterText(in));
				return entry;
			};
			for (const scene::ScatterBiome &biome : style.Biomes) {
				ScriptValue &entry = biomes.Items.emplace_back(open(biome.Name, biome.In));
				PutFields(entry, scene::BiomeFields(), reinterpret_cast<const float *>(&biome.Numbers));
			}
			for (const scene::ScatterPlant &plant : style.Plants) {
				ScriptValue &entry = plants.Items.emplace_back(open(plant.Name, plant.In));
				PutFields(entry, scene::PlantFields(), reinterpret_cast<const float *>(&plant.Numbers));
			}
			out.Entries.emplace_back("Biomes", std::move(biomes));
			out.Entries.emplace_back("Plants", std::move(plants));
			return out;
		}

		// A stack argument: a table, the text of one, or the name of a preset.
		ScatterStyle StackAt(ScriptCall &call, size_t index) {
			ScriptValue table;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadBoundedValue(index, table, why, MAXIMUM_STACK_BYTES))
				RefuseScatter(call, "the stack " + call.Refused(why, "cannot be a stack"));
			ScatterStyle style;
			std::string problem;
			if (table.Tag == ValueTag::String) {
				const scene::ScatterPreset *const preset = scene::FindScatterPreset(table.Text);
				if (preset == nullptr && !scene::IsScatterStyle(table.Text))
					RefuseScatter(call, "there is no stack named '" + table.Text.substr(0, 64) + "'");
				if (!scene::ParseScatterStyle(preset != nullptr ? preset->Text : table.Text, style, &problem))
					RefuseScatter(call, problem);
				return style;
			}
			TakeFields(
				call,
				table,
				scene::ScatterCommonFields(),
				scene::StyleValues(style.Common),
				"a stack",
				nullptr,
				nullptr,
				{"Biomes", "Plants"}
			);
			const auto each = [&](const char *list, const auto &take) {
				for (const auto &[key, value] : table.Entries) {
					if (key != list) continue;
					// An empty table is either.
					if (value.Tag != ValueTag::Array &&
						!(value.Tag == ValueTag::Map && value.Entries.empty()))
						RefuseScatter(call, std::string("'") + list + "' must be a list");
					for (const ScriptValue &item : value.Items)
						take(item);
				}
			};
			each("Biomes", [&](const ScriptValue &item) {
				scene::ScatterBiome &biome = style.Biomes.emplace_back();
				TakeFields(
					call,
					item,
					scene::BiomeFields(),
					scene::StyleValues(biome.Numbers),
					"a biome",
					&biome.Name,
					&biome.In
				);
			});
			each("Plants", [&](const ScriptValue &item) {
				scene::ScatterPlant &plant = style.Plants.emplace_back();
				TakeFields(
					call,
					item,
					scene::PlantFields(),
					scene::StyleValues(plant.Numbers),
					"a plant",
					&plant.Name,
					&plant.In
				);
			});
			if (!scene::CheckScatterStyle(style, &problem)) RefuseScatter(call, problem);
			return style;
		}

		core::Vector3 ScatterVector(ScriptCall &call, size_t index, const char *what) {
			core::Vector3 value;
			if (!call.ReadProperty(index, ecs::PropertyType::Vector3, {}, &value))
				RefuseScatter(call, std::string(what) + " must be a Vector3");
			return value;
		}

		// `ScatterService:GetPresets()` -> `{ {Name, Size, Height} }`
		void ScatterGetPresets(ScriptCall &call) {
			ScriptValue list{ValueTag::Array};
			for (const scene::ScatterPreset &preset : scene::ScatterPresets()) {
				ScriptValue entry{ValueTag::Map};
				entry.Entries = {
					{"Name", ScatterText(preset.Name)},
					{"Size", ScatterNumber(preset.Size)},
					{"Height", ScatterNumber(preset.Height)},
				};
				list.Items.push_back(std::move(entry));
			}
			call.ReturnValue(list);
		}

		// `ScatterService:Read(stack)` -> table, with every field filled in
		void ScatterRead(ScriptCall &call) {
			call.ReturnValue(TableOf(StackAt(call, 0)));
		}

		// `ScatterService:Write(stack)` -> string, for `SetMaterialTexture`
		void ScatterWrite(ScriptCall &call) {
			call.ReturnString(scene::FormatScatterStyle(StackAt(call, 0)));
		}

		// `ScatterService:Add(stack, other, options?)` -> table: `stack` with `other` in it.
		// `options` are `Name`, `In`, `Scale` and `Amount`.
		void ScatterAdd(ScriptCall &call) {
			ScatterStyle style = StackAt(call, 0);
			const ScatterStyle other = StackAt(call, 1);
			OptionTable options(call, 2);
			const std::string name = options.Text("Name"), in = options.Text("In");
			const float scale = options.Number("Scale", 1.0f), amount = options.Number("Amount", 1.0f);
			options.Finish();
			if (!name.empty() && !scene::IsScatterName(name))
				RefuseScatter(call, "'" + name + "' is no name for a biome");
			std::string problem;
			const std::string fallback = !other.Biomes.empty() ? other.Biomes.front().Name : "Biome";
			const std::string added = scene::AddStack(
				style,
				other,
				name.empty() ? fallback : name,
				in,
				std::clamp(scale, 0.05f, 10.0f),
				std::clamp(amount, 0.0f, 1.0f),
				&problem
			);
			if (added.empty()) RefuseScatter(call, problem);
			call.ReturnValue(TableOf(style));
		}

		// `ScatterService:Take(stack, biome)` -> table: the biome with all that is in it
		void ScatterTake(ScriptCall &call) {
			const ScatterStyle style = StackAt(call, 0);
			const std::string name = call.AsBoundedString(1, scene::MAXIMUM_SCATTER_NAME * 2);
			if (scene::FindBiome(style, name) == nullptr)
				RefuseScatter(call, "the stack has no biome '" + name + "'");
			call.ReturnValue(TableOf(scene::TakeBiome(style, name)));
		}

		void ReturnWeights(ScriptCall &call, const std::vector<std::pair<std::string, float>> &weights) {
			ScriptValue out{ValueTag::Map};
			for (const auto &[name, weight] : weights)
				out.Entries.emplace_back(name, ScatterNumber(weight));
			call.ReturnValue(out);
		}

		// `ScatterService:Sample(stack, place, up?)` -> `{ [biome]: number }`, `place` in sizes
		void ScatterSample(ScriptCall &call) {
			const ScatterStyle style = StackAt(call, 0);
			const core::Vector3 place = ScatterVector(call, 1, "the place");
			const double up = call.IsNil(2) ? 1.0 : call.AsNumber(2);
			const std::vector<float> weights =
				scene::SampleBiomes(style, place, static_cast<float>(std::clamp(up, -1.0, 1.0)));
			std::vector<std::pair<std::string, float>> named;
			for (size_t at = 0; at < weights.size(); ++at)
				named.emplace_back(style.Biomes[at].Name, weights[at]);
			ReturnWeights(call, named);
		}

		// `ScatterService:GetBiomesAt(part, position, normal?)` -> `{ [biome]: number }`, or nil
		// for a part that wears no stack
		void ScatterGetBiomesAt(ScriptCall &call) {
			const ecs::Entity part = call.AsInstance(0);
			const core::Vector3 position = ScatterVector(call, 1, "the position");
			core::Vector3 normal{0.0f, 1.0f, 0.0f};
			if (!call.IsNil(2)) {
				normal = ScatterVector(call, 2, "the normal");
				const float length = normal.Magnitude();
				if (!(length > 1e-6f) || !std::isfinite(length)) call.Raise("the normal must not be zero");
				normal = normal * (1.0f / length);
			}
			const auto weights = scene::BiomesAt(call.World(), part, position, normal);
			if (weights)
				ReturnWeights(call, *weights);
			else
				call.ReturnNil();
		}

		constexpr std::array<ServiceMethod, 7> SCATTER_METHODS{{
			{"GetPresets", ScatterGetPresets},
			{"Read", ScatterRead},
			{"Write", ScatterWrite},
			{"Add", ScatterAdd},
			{"Take", ScatterTake},
			{"Sample", ScatterSample},
			{"GetBiomesAt", ScatterGetBiomesAt},
		}};
	}

	const ServiceSurface &ScatterServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "ScatterService";
			surface.Methods = SCATTER_METHODS;
			return surface;
		}();
		return SURFACE;
	}
}
