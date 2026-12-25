// Species recipes as JSON.
//
//   { "Name": "Oak", "Form": "Tree", "Stratum": "Canopy", "Crown": "Round", "Leaf": "Lobed",
//     "Size": { "Height": 13, ... }, "Stem": { "BarkColor": "#604e3e", ... },
//     "Niche": { "Temperature": [-2, 7, 20, 28], ... }, ... }

#include <engine/core/Chars.hpp>
#include <engine/vegetation/Colour.hpp>
#include <engine/vegetation/Species.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <nlohmann/json.hpp>

namespace engine::vegetation {

	namespace {
		// Insertion order keeps a file in the order `SpeciesFields` documents.
		using Json = nlohmann::ordered_json;

		// Deepest nesting a recipe has: the object, a group, a band.
		constexpr int MAXIMUM_DEPTH = 3;

		std::string HexOf(const float *channels) {
			return "#" + EncodedColour({channels[0], channels[1], channels[2]}).ToHex();
		}

		// Reads one field's value into `slot`. Returns why it does not fit.
		std::string ReadField(const SpeciesField &field, const Json &value, float *slot) {
			const auto finite = [](const Json &number, float &out) {
				if (!number.is_number()) return false;
				const double read = number.get<double>();
				if (!std::isfinite(read)) return false;
				out = static_cast<float>(std::clamp(read, -1.0e9, 1.0e9));
				return true;
			};
			switch (field.Kind) {
			case SpeciesFieldKind::Number:
			case SpeciesFieldKind::Count:
				if (!finite(value, *slot)) return std::format("{} must be a number", field.Name);
				return {};
			case SpeciesFieldKind::Colour: {
				core::Color3 colour;
				if (!value.is_string() ||
					!core::Color3::FromHex(value.get_ref<const std::string &>(), colour))
					return std::format("{} must be a \"#rrggbb\" colour", field.Name);
				const auto byte = [](float channel) {
					return static_cast<uint8_t>(std::lround(channel * 255.0f));
				};
				colour = core::Color3::FromRGB(byte(colour.R), byte(colour.G), byte(colour.B));
				slot[0] = colour.R;
				slot[1] = colour.G;
				slot[2] = colour.B;
				return {};
			}
			case SpeciesFieldKind::Band:
				if (!value.is_array() || value.size() != 4)
					return std::format("{} must be four numbers: [minimum, low, high, maximum]", field.Name);
				for (size_t index = 0; index < 4; ++index)
					if (!finite(value[index], slot[index]))
						return std::format("{} must hold numbers", field.Name);
				if (!std::is_sorted(slot, slot + 4))
					return std::format("{} must rise from left to right", field.Name);
				return {};
			}
			return {};
		}

		// Reads an enumerator by name into `out`.
		template <class Enum>
		std::string ReadChoice(
			std::string_view key, const Json &value, std::optional<Enum> (*named)(std::string_view), Enum &out
		) {
			const std::optional<Enum> choice =
				value.is_string() ? named(value.get_ref<const std::string &>()) : std::nullopt;
			if (!choice) return std::format("{} is not one of the known values", key);
			out = *choice;
			return {};
		}
	}

	std::string WriteSpecies(const SpeciesRecipe &recipe) {
		Json root = Json::object();
		root["Name"] = recipe.Name;
		root["Form"] = std::string(Describe(recipe.Form));
		root["Stratum"] = std::string(Describe(recipe.Layer));
		root["Crown"] = std::string(Describe(recipe.Crown));
		root["Leaf"] = std::string(Describe(recipe.Leaf));
		for (const SpeciesField &field : SpeciesFields()) {
			Json &group = root[std::string(field.Group)];
			const float *slot = field.Read(recipe);
			// The shortest decimal that reads back as the same float, so 0.36 is
			// not written as 0.36000001430511475.
			const auto number = [](float value) {
				const std::string digits = std::format("{}", value);
				double read = 0.0;
				core::FromChars(digits.data(), digits.data() + digits.size(), read);
				return read;
			};
			Json &target = group[std::string(field.Name)];
			switch (field.Kind) {
			case SpeciesFieldKind::Number:
				target = number(*slot);
				break;
			case SpeciesFieldKind::Count:
				target = static_cast<int>(*slot);
				break;
			case SpeciesFieldKind::Colour:
				target = HexOf(slot);
				break;
			case SpeciesFieldKind::Band:
				target = Json::array({number(slot[0]), number(slot[1]), number(slot[2]), number(slot[3])});
				break;
			}
		}
		return root.dump(2, ' ', false, Json::error_handler_t::replace);
	}

	std::string ReadSpecies(std::string_view text, SpeciesRecipe &out) {
		if (text.size() > MAXIMUM_RECIPE_BYTES) return "the recipe is longer than 64 KiB";
		int depth = 0;
		bool deep = false;
		// Refuses nesting before the tree is built: a file of brackets costs nothing.
		const auto guard = [&](int, Json::parse_event_t event, Json &) {
			if (event == Json::parse_event_t::object_start || event == Json::parse_event_t::array_start)
				deep = deep || ++depth > MAXIMUM_DEPTH;
			if (event == Json::parse_event_t::object_end || event == Json::parse_event_t::array_end) --depth;
			return !deep;
		};
		const Json root = Json::parse(text, guard, /*allow_exceptions=*/false, /*ignore_comments=*/true);
		if (deep) return "the recipe is nested too deeply";
		if (root.is_discarded()) return "the text is not JSON";
		if (!root.is_object()) return "a recipe is a JSON object";

		SpeciesRecipe read = out;
		for (const auto &[key, value] : root.items()) {
			std::string wrong;
			if (key == "Name") {
				if (!value.is_string() || !IsSpeciesName(value.get_ref<const std::string &>()))
					return "Name must be 1 to 64 letters, digits, spaces, '_', '-' or '.', starting with a "
						   "letter";
				read.Name = value.get<std::string>();
			} else if (key == "Form") {
				wrong = ReadChoice(key, value, &PlantFormNamed, read.Form);
			} else if (key == "Stratum") {
				wrong = ReadChoice(key, value, &StratumNamed, read.Layer);
			} else if (key == "Crown") {
				wrong = ReadChoice(key, value, &CrownShapeNamed, read.Crown);
			} else if (key == "Leaf") {
				wrong = ReadChoice(key, value, &LeafShapeNamed, read.Leaf);
			} else if (!value.is_object()) {
				wrong = std::format("unknown field \"{}\"", key.substr(0, MAXIMUM_SPECIES_NAME));
			} else {
				for (const auto &[name, entry] : value.items()) {
					const SpeciesField *field = FindSpeciesField(name);
					if (field == nullptr || field->Group != key) {
						wrong = std::format(
							"unknown field \"{}.{}\"",
							key.substr(0, MAXIMUM_SPECIES_NAME),
							name.substr(0, MAXIMUM_SPECIES_NAME)
						);
						break;
					}
					wrong = ReadField(*field, entry, field->Slot(read));
					if (!wrong.empty()) break;
				}
			}
			if (!wrong.empty()) return wrong;
		}
		ClampSpecies(read);
		out = std::move(read);
		return {};
	}
}
