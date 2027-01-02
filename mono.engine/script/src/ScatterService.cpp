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
		using scene::StyleKind;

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

		// Appends every field of a style: a choice as the member of its enum, a switch as a boolean.
		void PutFields(ScriptValue &table, std::span<const StyleField> fields, const float *values) {
			for (const StyleField &field : fields) {
				const float *const from = values + field.Index;
				ScriptValue value;
				if (field.Count == 3) {
					value.Tag = ValueTag::Color3;
					value.Colour = {from[0], from[1], from[2]};
				} else if (field.Choice != nullptr) {
					value = ScriptValue::Of(
						EnumMember{
							core::Name(field.Choice->Name), core::Name(scene::StyleMember(field, from[0]))
						}
					);
				} else if (field.Kind == StyleKind::Switch) {
					value.Tag = from[0] >= 0.5f ? ValueTag::True : ValueTag::False;
					value.Boolean = from[0] >= 0.5f;
				} else {
					value = ScatterNumber(from[0]);
				}
				table.Entries.emplace_back(TableKey(field.Key), std::move(value));
			}
		}

		// Reads the named fields of `table`, which keep their default when they are left out.
		// `words` are those that are strings, and `lists` names what the caller reads itself.
		void TakeFields(
			ScriptCall &call,
			const ScriptValue &table,
			std::span<const StyleField> fields,
			float *values,
			const char *what,
			std::initializer_list<std::pair<std::string_view, std::string *>> words,
			std::initializer_list<std::string_view> lists = {}
		) {
			if (table.Tag != ValueTag::Map && !(table.Tag == ValueTag::Array && table.Items.empty()))
				RefuseScatter(call, std::string(what) + " must be a table of named fields");
			for (const auto &[key, value] : table.Entries) {
				if (std::ranges::find(lists, key) != lists.end()) continue;
				const auto word =
					std::ranges::find_if(words, [&](const auto &one) { return one.first == key; });
				if (word != words.end()) {
					if (value.Tag != ValueTag::String) RefuseScatter(call, "'" + key + "' must be a string");
					*word->second = value.Text;
					continue;
				}
				const auto field = std::ranges::find_if(fields, [&](const StyleField &one) {
					return TableKey(one.Key) == key;
				});
				if (field == fields.end())
					RefuseScatter(call, std::string(what) + " has no field '" + key + "'");
				float *const to = values + field->Index;
				if (field->Count == 3 && value.Tag == ValueTag::Color3) {
					const float channels[] = {value.Colour.R, value.Colour.G, value.Colour.B};
					for (size_t at = 0; at < 3; ++at) {
						if (!std::isfinite(channels[at])) RefuseScatter(call, "'" + key + "' must be finite");
						to[at] = std::clamp(channels[at], field->Least, field->Most);
					}
					continue;
				}
				if (field->Choice != nullptr) {
					// A member by itself or its name, as every property that is an enum takes both.
					const EnumMember *const member = value.As<EnumMember>();
					const bool named =
						value.Tag == ValueTag::String && scene::SetStyleMember(*field, value.Text, to[0]);
					if (named || (member != nullptr && member->Enum.Text() == field->Choice->Name &&
								  scene::SetStyleMember(*field, member->Member.Text(), to[0])))
						continue;
					RefuseScatter(
						call,
						"'" + key + "' must be an Enum." + std::string(field->Choice->Name) + ": " +
							scene::StyleMembers(*field)
					);
				}
				if (field->Count == 1 && value.Tag == ValueTag::Number && std::isfinite(value.Number)) {
					to[0] = scene::FitStyleValue(*field, static_cast<float>(value.Number));
					continue;
				}
				if (field->Kind == StyleKind::Switch &&
					(value.Tag == ValueTag::True || value.Tag == ValueTag::False)) {
					to[0] = value.Tag == ValueTag::True ? 1.0f : 0.0f;
					continue;
				}
				RefuseScatter(
					call,
					"'" + key + "' must be " +
						(field->Count == 3					? "a Color3"
						 : field->Kind == StyleKind::Switch ? "a boolean"
															: "a number")
				);
			}
		}

		ScriptValue MaskTable(const scene::CellMask &mask) {
			ScriptValue table{ValueTag::Map};
			table.Entries = {
				{"Name", ScatterText(mask.Name)},
				{"Cells", ScatterNumber(mask.Cells)},
				{"Layers", ScatterNumber(mask.Layers)},
				{"Solid", ScatterText(scene::WriteMaskCells(mask))},
			};
			return table;
		}

		// How many cells or layers a mask is asked to have.
		uint32_t MaskCount(ScriptCall &call, const char *what, double number, uint32_t least, uint32_t most) {
			if (!(number >= least && number <= most) || number != std::floor(number))
				RefuseScatter(
					call,
					std::string("'") + what + "' must be a whole number from " + std::to_string(least) +
						" to " + std::to_string(most)
				);
			return static_cast<uint32_t>(number);
		}
		uint32_t MaskCells(ScriptCall &call, double number) {
			return MaskCount(
				call, "Cells", number, scene::CellMask::LEAST_CELLS, scene::CellMask::MOST_CELLS
			);
		}
		uint32_t MaskLayers(ScriptCall &call, double number) {
			return MaskCount(call, "Layers", number, 1, scene::CellMask::MOST_LAYERS);
		}

		// Layers from the foot up, each a list of as many rows as a row has letters. A dot, a space and
		// a 0 are empty.
		scene::CellMask DrawnMask(ScriptCall &call, const std::string &name, const ScriptValue &layers) {
			const std::string wrong = "the drawing of the mask '" + name + "' ";
			if (layers.Tag != ValueTag::Array || layers.Items.empty() || layers.Items[0].Items.empty())
				RefuseScatter(call, wrong + "must be a list of layers, each a list of rows");
			const size_t cells = layers.Items[0].Items.size();
			scene::CellMask mask = scene::EmptyMask(
				name, MaskCells(call, double(cells)), MaskLayers(call, double(layers.Items.size()))
			);
			size_t at = 0;
			for (const ScriptValue &layer : layers.Items) {
				if (layer.Tag != ValueTag::Array || layer.Items.size() != cells)
					RefuseScatter(call, wrong + "must have the same number of rows in every layer");
				for (const ScriptValue &row : layer.Items) {
					if (row.Tag != ValueTag::String || row.Text.size() != cells)
						RefuseScatter(
							call,
							wrong + "must have rows of " + std::to_string(cells) + " letters, as it has rows"
						);
					for (const char letter : row.Text)
						mask.Solid[at++] = letter == '.' || letter == ' ' || letter == '0' ? 0 : 1;
				}
			}
			return mask;
		}

		// A mask as `CreateMask` answers it, or with a `Drawing` in place of its cells.
		scene::CellMask TakeMask(ScriptCall &call, const ScriptValue &table) {
			if (table.Tag != ValueTag::Map) RefuseScatter(call, "a mask must be a table of named fields");
			const auto field = [&](std::string_view name, ValueTag tag, const char *kind) {
				const auto found = std::ranges::find_if(table.Entries, [&](const auto &entry) {
					return entry.first == name;
				});
				const ScriptValue *const value = found == table.Entries.end() ? nullptr : &found->second;
				if (value != nullptr && value->Tag != tag)
					RefuseScatter(call, "'" + std::string(name) + "' must be " + kind);
				return value;
			};
			for (const auto &[key, value] : table.Entries)
				if (key != "Name" && key != "Cells" && key != "Layers" && key != "Solid" && key != "Drawing")
					RefuseScatter(call, "a mask has no field '" + key + "'");
			const ScriptValue *const name = field("Name", ValueTag::String, "a string"),
									 *const cells = field("Cells", ValueTag::Number, "a number"),
									 *const layers = field("Layers", ValueTag::Number, "a number"),
									 *const solid = field("Solid", ValueTag::String, "a string"),
									 *const drawing = field("Drawing", ValueTag::Array, "a list of layers");
			const std::string called = name != nullptr ? name->Text : std::string();
			if (drawing != nullptr) return DrawnMask(call, called, *drawing);
			if (cells == nullptr || layers == nullptr || solid == nullptr)
				RefuseScatter(
					call, "the mask '" + called + "' needs a 'Drawing', or what CreateMask gave for it"
				);
			scene::CellMask mask =
				scene::EmptyMask(called, MaskCells(call, cells->Number), MaskLayers(call, layers->Number));
			if (!scene::ReadMaskCells(solid->Text, mask))
				RefuseScatter(call, "the cells of the mask '" + called + "' cannot be read");
			return mask;
		}

		ScriptValue TableOf(const ScatterStyle &style) {
			ScriptValue out{ValueTag::Map};
			PutFields(out, scene::ScatterCommonFields(), reinterpret_cast<const float *>(&style.Common));
			ScriptValue biomes{ValueTag::Array}, pieces{ValueTag::Array};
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
			for (const scene::ScatterPiece &piece : style.Pieces) {
				ScriptValue &entry = pieces.Items.emplace_back(open(piece.Name, piece.In));
				if (!piece.Mask.empty()) entry.Entries.emplace_back("Mask", ScatterText(piece.Mask));
				PutFields(entry, scene::PieceFields(), reinterpret_cast<const float *>(&piece.Numbers));
			}
			out.Entries.emplace_back("Biomes", std::move(biomes));
			out.Entries.emplace_back("Pieces", std::move(pieces));
			ScriptValue masks{ValueTag::Array};
			for (const scene::CellMask &mask : style.Masks)
				masks.Items.push_back(MaskTable(mask));
			out.Entries.emplace_back("Masks", std::move(masks));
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
				{},
				{"Biomes", "Pieces", "Masks"}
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
					{{"Name", &biome.Name}, {"In", &biome.In}}
				);
			});
			each("Pieces", [&](const ScriptValue &item) {
				scene::ScatterPiece &piece = style.Pieces.emplace_back();
				TakeFields(
					call,
					item,
					scene::PieceFields(),
					scene::StyleValues(piece.Numbers),
					"a piece",
					{{"Name", &piece.Name}, {"In", &piece.In}, {"Mask", &piece.Mask}}
				);
				// To name a mask is to ask for it.
				const bool shaped = std::ranges::any_of(item.Entries, [](const auto &entry) {
					return entry.first == "Shape";
				});
				if (!shaped && !piece.Mask.empty())
					piece.Numbers.Shape = static_cast<float>(scene::ShellShape::Custom);
			});
			each("Masks", [&](const ScriptValue &item) { style.Masks.push_back(TakeMask(call, item)); });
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

		// `ScatterService:CreateMask(name, solid, cells?, layers?)` -> table, for the `Masks` of a stack.
		// `solid(x, y, z)` is asked once for each cell.
		void ScatterCreateMask(ScriptCall &call) {
			const std::string name = call.AsBoundedString(0, scene::MAXIMUM_SCATTER_NAME * 2);
			if (!scene::IsScatterName(name)) RefuseScatter(call, "'" + name + "' is no name for a mask");
			const uint32_t cells = MaskCells(call, call.IsNil(2) ? 24.0 : call.AsNumber(2));
			const uint32_t layers = MaskLayers(call, call.IsNil(3) ? 12.0 : call.AsNumber(3));
			const CallbackRef solid = call.RetainCallback(1);
			std::string error;
			const scene::CellMask mask = scene::MakeMask(name, cells, layers, [&](float x, float y, float z) {
				if (!error.empty()) return false;
				const std::array<ScriptValue, 3> place{ScatterNumber(x), ScatterNumber(y), ScatterNumber(z)};
				ScriptValue answer;
				if (!call.InvokeCallback(solid, place, answer, error, true)) {
					if (error.empty()) error = "the function of the mask failed";
					return false;
				}
				if (answer.Tag != ValueTag::True && answer.Tag != ValueTag::False &&
					answer.Tag != ValueTag::Nil)
					error = "the function of the mask must answer a boolean";
				return answer.Tag == ValueTag::True;
			});
			call.ReleaseCallback(solid);
			if (!error.empty()) RefuseScatter(call, error);
			call.ReturnValue(MaskTable(mask));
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

		constexpr std::array<ServiceMethod, 8> SCATTER_METHODS{{
			{"GetPresets", ScatterGetPresets},
			{"Read", ScatterRead},
			{"Write", ScatterWrite},
			{"Add", ScatterAdd},
			{"Take", ScatterTake},
			{"CreateMask", ScatterCreateMask},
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
