#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/audio/Duration.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/game/SoundLengths.hpp>
#include <engine/scene/Sounds.hpp>

#include <optional>
#include <span>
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
}
