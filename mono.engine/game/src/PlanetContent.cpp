#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/ContentForm.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Packaged.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/game/PlanetContent.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace engine::game {
	bool AddPlanetMap(scene::PlanetMaps &into, core::Name name, std::span<const std::byte> bytes) {
		std::string why;
		std::shared_ptr<const scene::PlanetMap> map = scene::PlanetMap::Read(bytes, &why);
		if (map == nullptr) {
			ENGINE_WARN("planets: {} is not a map this engine reads: {}", name.Text(), why);
			return false;
		}
		scene::SetPlanetMap(into, name, std::move(map));
		return true;
	}

	size_t AddPlanetMapsFrom(
		scene::PlanetMaps &into, const assets::ChunkStore &chunks, const assets::Manifest &manifest
	) {
		size_t added = 0;
		for (const assets::AssetEntry &entry : manifest.Assets()) {
			if (assets::FormOfName(entry.Name) != assets::ContentForm::Planet ||
				assets::IsPackagedName(entry.Name))
				continue;
			const core::Name name(entry.Name);
			if (!name.IsValid()) continue;
			const std::optional<std::vector<std::byte>> bytes = chunks.ReadAsset(entry);
			if (!bytes) {
				ENGINE_WARN("planets: {} is in the manifest and not in the store", entry.Name);
				continue;
			}
			added += AddPlanetMap(into, name, *bytes) ? 1 : 0;
		}
		return added;
	}
}
