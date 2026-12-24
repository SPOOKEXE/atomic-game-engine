#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/audio/Duration.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/game/SoundLengths.hpp>
#include <engine/scene/Sounds.hpp>

#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <system_error>
#include <vector>

namespace engine::game {
	bool AddSoundLength(scene::SoundLengths &into, core::Name name, std::span<const std::byte> bytes) {
		const std::optional<double> seconds = audio::AudioSeconds(bytes);
		if (!seconds) {
			ENGINE_WARN("sounds: {} is not audio this engine decodes", name.Text());
			return false;
		}
		scene::RecordSoundLength(into, name, *seconds);
		return into.Seconds.contains(name.Id());
	}

	size_t AddSoundLengthsFrom(
		scene::SoundLengths &into, const assets::ChunkStore &chunks, const assets::Manifest &manifest
	) {
		size_t added = 0;
		for (const assets::AssetEntry &entry : manifest.Assets()) {
			if (entry.Kind != assets::AssetKind::Audio || assets::IsPackagedName(entry.Name)) continue;
			const core::Name name(entry.Name);
			if (!name.IsValid()) continue;
			const std::optional<std::vector<std::byte>> bytes = chunks.ReadAsset(entry);
			if (!bytes) {
				ENGINE_WARN("sounds: {} is in the manifest and not in the store", entry.Name);
				continue;
			}
			added += AddSoundLength(into, name, *bytes) ? 1 : 0;
		}
		return added;
	}

	std::filesystem::path PackagedAudioDirectory() {
		std::error_code error;
		const std::filesystem::path packaged = core::Paths::Assets() / "audio";
		if (std::filesystem::is_directory(packaged, error)) return packaged;
		const std::filesystem::path staged = core::Paths::Base().parent_path() / "assets" / "audio";
		return std::filesystem::is_directory(staged, error) ? staged : packaged;
	}

	size_t AddPackagedSoundLengths(scene::SoundLengths &into, const std::filesystem::path &directory) {
		size_t added = 0;
		std::error_code error;
		for (std::filesystem::directory_iterator entry(directory, error), end; !error && entry != end;
			 entry.increment(error)) {
			if (!entry->is_regular_file(error) || entry->path().extension() != ".wav") continue;
			std::ifstream input(entry->path(), std::ios::binary);
			const std::vector<char> read{std::istreambuf_iterator<char>(input), {}};
			const core::Name name("audio/" + entry->path().filename().generic_string());
			added += AddSoundLength(into, name, std::as_bytes(std::span(read))) ? 1 : 0;
		}
		return added;
	}
}
