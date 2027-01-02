#include "resources/BuiltInShaders.hpp"

#include "resources/ShaderPrograms.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/resources/Shaders.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <utility>

namespace engine::render {
	namespace {
		// More than any built-in nests. A file that includes itself ends here.
		constexpr int DEEPEST_INCLUDE = 16;

		std::optional<std::string> ReadText(const std::filesystem::path &path) {
			std::ifstream file(path, std::ios::binary);
			if (!file) return std::nullopt;
			return std::string(std::istreambuf_iterator<char>(file), {});
		}

		// The name in `#include "name"`, or nothing for another line.
		std::optional<std::string_view> IncludedBy(std::string_view line) {
			const size_t hash = line.find_first_not_of(" \t");
			if (hash == std::string_view::npos || line[hash] != '#') return std::nullopt;
			const size_t word = line.find_first_not_of(" \t", hash + 1);
			if (word == std::string_view::npos || !line.substr(word).starts_with("include"))
				return std::nullopt;
			const size_t open = line.find('"', word);
			const size_t close = open == std::string_view::npos ? open : line.find('"', open + 1);
			if (close == std::string_view::npos) return std::nullopt;
			return line.substr(open + 1, close - open - 1);
		}

		// Appends a file with its includes in place, each found beside the file that names it.
		//
		// The defines go below `#version`, which has to be a shader's first line. An include
		// that is not there leaves its line: the compiler reports it, unless it is in a branch
		// that is not taken, as the ones for another language in FidelityFX are.
		void Paste(
			std::string_view text,
			const std::filesystem::path &folder,
			std::string_view defines,
			int depth,
			std::string &out
		) {
			while (!text.empty()) {
				const size_t end = text.find('\n');
				const std::string_view line = text.substr(0, end);
				text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
				if (const auto name = depth < DEEPEST_INCLUDE ? IncludedBy(line) : std::nullopt) {
					const std::filesystem::path path = folder / std::string(*name);
					if (const auto included = ReadText(path)) {
						Paste(*included, path.parent_path(), {}, depth + 1, out);
						continue;
					}
				}
				out.append(line).push_back('\n');
				if (!defines.empty() && line.starts_with("#version")) out.append(std::exchange(defines, {}));
			}
		}

		std::optional<ShaderStage> StageOf(std::string_view name) {
			if (name.ends_with(".vert")) return ShaderStage::Vertex;
			if (name.ends_with(".frag")) return ShaderStage::Fragment;
			if (name.ends_with(".comp")) return ShaderStage::Compute;
			return std::nullopt;
		}

		// The words a build made of a text, where it ships them beside it as `<name>.spv`. A web
		// page does, because compiling every shader takes longer there than fetching them.
		std::shared_ptr<const ShaderCompilation> Shipped(std::string_view name) {
			std::filesystem::path path = resources::Shader(name);
			if (path.empty()) return nullptr;
			path += ".spv";
			const auto bytes = ReadText(path);
			if (!bytes || bytes->empty() || bytes->size() % sizeof(uint32_t) != 0) return nullptr;
			auto program = std::make_shared<ShaderCompilation>();
			program->SpirV.resize(bytes->size() / sizeof(uint32_t));
			std::memcpy(program->SpirV.data(), bytes->data(), bytes->size());
			program->Capabilities = InspectShaderCapabilities(program->SpirV);
			return program;
		}
	}

	BuiltInText ReadBuiltInShader(std::string_view name) {
		ENGINE_PROFILE_CAT("built-in shader text", core::ProfileCategory::Assets);
		BuiltInText built;
		const std::string label(name);
		const std::filesystem::path path = resources::Shader(name);
		const std::optional<ShaderStage> stage = StageOf(name);
		if (path.empty() || !stage) {
			built.Error = "'" + label + "' is not the name of a built-in shader";
			return built;
		}
		built.Stage = *stage;
		const auto text = ReadText(path);
		const auto settings = ReadText(resources::ShaderSettings());
		if (!text || !settings) {
			built.Error = "no built-in shader at " + (text ? resources::ShaderSettings() : path).string();
			return built;
		}

		std::string defines;
		for (std::string_view rest = *settings; !rest.empty();) {
			const size_t end = rest.find('\n');
			const std::string_view line = rest.substr(0, end);
			rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
			if (line.starts_with("define ")) defines.append("#").append(line).push_back('\n');
			if (line.starts_with("optimise ") && line.substr(9) == name) built.Effort = ShaderEffort::Full;
		}
		built.Source.reserve(text->size() * 2);
		Paste(*text, path.parent_path(), defines, 0, built.Source);
		return built;
	}

	std::shared_ptr<const ShaderCompilation> MakeBuiltInShader(std::string_view name) {
		if (auto shipped = Shipped(name)) return shipped;
		const BuiltInText built = ReadBuiltInShader(name);
		if (!built.Error.empty()) {
			auto failed = std::make_shared<ShaderCompilation>();
			failed->Failed = true;
			failed->Error = built.Error;
			return failed;
		}
		return ShaderPrograms::Shared()->Make(built.Stage, built.Source, name, built.Effort);
	}

	std::vector<uint8_t> BuiltInShaderCode(std::string_view name) {
		const auto program = MakeBuiltInShader(name);
		if (program->Failed) {
			ENGINE_ERROR("built-in shader {}: {}", name, program->Error);
			return {};
		}
		const auto *first = reinterpret_cast<const uint8_t *>(program->SpirV.data());
		return {first, first + program->SpirV.size() * sizeof(uint32_t)};
	}
}
