#include "ProjectWorlds.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/examples/Scene.hpp>

#include <fstream>
#include <iterator>
#include <utility>

namespace server {
	using namespace engine;

	bool IsProject(const std::filesystem::path &path) {
		const game::ProjectKind kind = game::ClassifyProject(path);
		return kind == game::ProjectKind::WorldFile || kind == game::ProjectKind::GameFile ||
			   kind == game::ProjectKind::UniverseFolder || kind == game::ProjectKind::ProjectZip;
	}

	std::optional<game::OpenedProject>
	LoadProjectWorlds(world::Universe &universe, const std::filesystem::path &path, game::GameInfo &info) {
		game::ProjectValidationReport report;
		auto opened = game::OpenProject(path, {}, report);
		if (!opened) {
			ENGINE_ERROR(
				"--game '{}' failed: {}",
				path.string(),
				report.Findings.empty() ? "project could not be opened" : report.Findings.front().Explanation
			);
			return std::nullopt;
		}

		std::string error;
		bool loaded = false;
		if (game::ClassifyProject(opened->Entrypoint()) == game::ProjectKind::WorldFile) {
			const world::WorldId imported =
				game::ImportWorld(universe, opened->Entrypoint(), core::Name{}, error);
			loaded = imported.IsValid();
			if (loaded) info.Name = universe.NameOf(imported);
		} else {
			loaded = game::LoadGame(universe, opened->Entrypoint(), info, error);
		}
		if (!loaded || universe.Worlds().empty()) {
			ENGINE_ERROR(
				"--game '{}' failed: {}", path.string(), error.empty() ? "it holds no worlds" : error
			);
			return std::nullopt;
		}
		return opened;
	}

	std::optional<std::map<std::string, std::string>> WorldDocuments(world::Universe &universe) {
		std::map<std::string, std::string> documents;
		for (const world::WorldId id : universe.Worlds()) {
			if (universe.IsRemote(id)) continue;
			const std::string name(universe.NameOf(id).Text());
			std::string error;
			std::string document = game::WriteWorldDocument(universe, id, error);
			if (document.empty()) {
				ENGINE_ERROR("world '{}' could not be written as a document: {}", name, error);
				return std::nullopt;
			}
			documents.emplace(name, std::move(document));
		}
		return documents;
	}

	std::string IdentityOf(const std::map<std::string, std::string> &documents, std::string_view split) {
		core::ByteWriter writer;
		for (const auto &[name, document] : documents) {
			writer.WriteString(name);
			writer.WriteString(document);
		}
		if (!split.empty()) writer.WriteString(split);
		return assets::Hasher::Of(writer.Bytes()).ToHex();
	}

	std::optional<std::string> IdentityOfScene(const std::filesystem::path &script, uint32_t entities) {
		const std::filesystem::path path =
			script.empty() ? std::filesystem::path(examples::ExamplePath("ServerDefault.luau")) : script;
		std::ifstream file(path, std::ios::binary);
		const std::string source{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		if (!file || source.empty()) {
			ENGINE_ERROR("the scene '{}' could not be read", path.string());
			return std::nullopt;
		}
		core::ByteWriter writer;
		writer.WriteString(source);
		// The count only reaches the default scene.
		writer.WriteUInt32(script.empty() ? entities : 0);
		return assets::Hasher::Of(writer.Bytes()).ToHex();
	}
}
