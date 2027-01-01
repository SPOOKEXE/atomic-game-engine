#include "MaterialSource.hpp"

#include <engine/core/Chars.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>

namespace assetc {

	namespace {
		using engine::bake::ImportSeverity;

		std::string_view Trimmed(std::string_view value) {
			const auto blank = [](char letter) { return letter == ' ' || letter == '\t' || letter == '\r'; };
			while (!value.empty() && blank(value.front()))
				value.remove_prefix(1);
			while (!value.empty() && blank(value.back()))
				value.remove_suffix(1);
			return value;
		}

		std::string LoweredKey(std::string_view text) {
			std::string out(text);
			std::transform(out.begin(), out.end(), out.begin(), [](char value) {
				return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value;
			});
			return out;
		}

		// Comma-separated finite numbers, or nothing when any part is not one.
		std::optional<std::vector<float>> Numbers(std::string_view text) {
			std::vector<float> out;
			while (true) {
				const size_t comma = std::min(text.find(','), text.size());
				const std::string_view part = Trimmed(text.substr(0, comma));
				float value = 0.0f;
				const auto [end, error] =
					engine::core::FromChars(part.data(), part.data() + part.size(), value);
				if (part.empty() || error != std::errc{} || end != part.data() + part.size() ||
					!std::isfinite(value))
					return std::nullopt;
				out.push_back(value);
				if (comma == text.size()) return out;
				text.remove_prefix(comma + 1);
			}
		}

		template <typename Range> std::string Joined(const Range &names) {
			std::string out;
			for (const auto &name : names) {
				if (!out.empty()) out += ", ";
				out += name;
			}
			return out.empty() ? "none" : out;
		}
	}

	MaterialSource ReadMaterialSource(std::span<const std::byte> bytes) {
		MaterialSource out;
		// Both spellings of colour and of occlusion exist in written files. No
		// other key has a second name.
		constexpr std::array<std::string_view, 7> FACTORS{
			"ior", "scattering", "sparkle", "sparkle_grains", "specular", "thickness", "transmission"
		};
		const std::map<std::string_view, std::string *> named{
			{"color", &out.Colour},
			{"colour", &out.Colour},
			{"normal", &out.Normal},
			{"roughness", &out.Roughness},
			{"occlusion", &out.Occlusion},
			{"ao", &out.Occlusion},
			{"height", &out.Height},
			{"emissive", &out.Emissive},
			{"metalness", &out.Metalness},
			{"scatter", &out.Scatter},
			{"packed_pbr", &out.PackedPbr},
			{"packed_roughness", &out.PackedRoughness},
			{"packed_occlusion", &out.PackedOcclusion},
			{"packed_height", &out.PackedHeight},
			{"packed_metalness", &out.PackedMetalness},
			{"shader", &out.Shader},
		};

		std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		while (!text.empty()) {
			const size_t end = std::min(text.find('\n'), text.size());
			std::string_view line = text.substr(0, end);
			text.remove_prefix(std::min(end + 1, text.size()));

			// A remark starts the line or follows a blank. In `stones.imagegraph#normal` it is
			// part of the name.
			for (size_t mark = line.find('#'); mark != std::string_view::npos;
				 mark = line.find('#', mark + 1))
				if (mark == 0 || line[mark - 1] == ' ' || line[mark - 1] == '\t') {
					line = line.substr(0, mark);
					break;
				}
			const size_t equals = line.find('=');
			if (equals == std::string_view::npos) continue;

			const std::string_view spelled = Trimmed(line.substr(0, equals));
			const std::string key = LoweredKey(spelled);
			std::string value(Trimmed(line.substr(equals + 1)));

			// A shader's names are case sensitive, so the part after the dot
			// keeps the author's spelling.
			if (const auto found = named.find(key); found != named.end()) {
				*found->second = std::move(value);
			} else if (key.starts_with("texture.")) {
				out.Textures.emplace_back(spelled.substr(8), std::move(value));
			} else if (key.starts_with("parameter.")) {
				out.Parameters.emplace_back(spelled.substr(10), std::move(value));
			} else if (std::ranges::binary_search(FACTORS, key)) {
				out.Factors.emplace_back(key, std::move(value));
			} else if (key == "whole_maps" && (value == "true" || value == "false")) {
				out.WholeMaps = value == "true";
			} else {
				out.Unknown.emplace_back(spelled);
			}
		}
		return out;
	}

	bool ConvertShaderKeys(
		const MaterialSource &source,
		const std::string &file,
		const ShaderText &shader,
		engine::assets::MaterialData &out,
		std::string (&slots)[2],
		std::vector<Note> &notes
	) {
		bool fits = true;
		const auto refuse = [&](const std::string &node, std::string reason) {
			notes.push_back({ImportSeverity::Error, file, node, std::move(reason)});
			fits = false;
		};
		const auto warn = [&](const std::string &node, std::string reason) {
			notes.push_back({ImportSeverity::Warning, file, node, std::move(reason)});
		};

		for (const std::string &key : source.Unknown)
			warn(key, "this engine reads no such key");

		struct Range {
			float *Into;
			float Low;
			float High;
		};
		const std::map<std::string_view, Range> factors{
			{"specular", {&out.SpecularFactor, 0.0f, 1.0f}},
			{"transmission", {&out.TransmissionFactor, 0.0f, 1.0f}},
			{"ior", {&out.IndexOfRefraction, 1.0f, 3.0f}},
			{"thickness", {&out.Thickness, 0.0f, 1000.0f}},
			{"scattering", {&out.Scattering, 0.0f, 1.0f}},
			{"sparkle", {&out.Sparkle, 0.0f, 1.0f}},
			{"sparkle_grains", {&out.SparkleGrains, 1.0f, 8192.0f}},
		};
		for (const auto &[key, text] : source.Factors) {
			const Range &range = factors.at(key);
			const auto values = Numbers(text);
			if (!values || values->size() != 1 || values->front() < range.Low || values->front() > range.High)
				refuse(
					key,
					"'" + text + "' is not one number from " + std::to_string(range.Low) + " to " +
						std::to_string(range.High)
				);
			else
				*range.Into = values->front();
		}

		out.Shader = source.Shader;
		if (source.Shader.empty()) {
			for (const auto &[name, value] : source.Textures)
				refuse("texture." + name, "no shader is named to read it");
			for (const auto &[name, value] : source.Parameters)
				refuse("parameter." + name, "no shader is named to read it");
			return fits;
		}

		const std::optional<std::string> text = shader(source.Shader);
		if (!text) {
			// A `ShaderScript` in a world may still answer to it, so the name
			// alone is legal. Values are not: only the declaration says where
			// each one goes.
			warn(
				source.Shader,
				"the shader is neither a stock one nor a .glsl file in the input, so nothing checks it"
			);
			for (const auto &[name, value] : source.Textures)
				refuse("texture." + name, "its shader's declaration is not here to place it");
			for (const auto &[name, value] : source.Parameters)
				refuse("parameter." + name, "its shader's declaration is not here to place it");
			return fits;
		}

		const engine::scene::MaterialLayout layout = engine::scene::ParseMaterialLayout(*text);
		if (!layout.Error.empty()) {
			refuse(source.Shader, "the shader's declarations are wrong at line " + layout.Error);
			return false;
		}
		for (const auto &[name, value] : source.Textures) {
			const int slot = layout.FindTexture(name);
			if (slot < 0 || slot > 1)
				refuse(
					"texture." + name,
					source.Shader + " samples no such map; it declares " + Joined(layout.Textures)
				);
			else
				slots[slot] = value;
		}
		for (const auto &[name, value] : source.Parameters) {
			const engine::scene::MaterialParameter *parameter = layout.Find(name);
			if (parameter == nullptr) {
				std::vector<std::string> declared;
				for (const auto &row : layout.Parameters)
					declared.push_back(row.Name);
				refuse(
					"parameter." + name,
					source.Shader + " has no such parameter; it declares " + Joined(declared)
				);
				continue;
			}
			const auto values = Numbers(value);
			if (!values || values->size() != parameter->Components) {
				refuse(
					"parameter." + name,
					source.Shader + " wants " + std::to_string(parameter->Components) + " numbers, not '" +
						value + "'"
				);
				continue;
			}
			for (uint32_t index = 0; index < parameter->Components; index++) {
				out.Parameters[parameter->Offset + index] = (*values)[index];
				out.ParameterMask |= static_cast<uint16_t>(1u << (parameter->Offset + index));
			}
		}
		return fits;
	}
}
