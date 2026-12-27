#pragma once

// Whether the materials a demo wears came with the program. A name that is only in somebody's
// content store looks right there and is a plain colour for everybody else.

#include <engine/assets/Material.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace engine::examples::test {
	// Materials that the ground and the parts of a world name.
	inline std::set<std::string> MaterialsOf(ecs::Store &world) {
		std::set<std::string> named;
		for (const scene::TerrainLayer &layer : scene::TerrainLayersOf(world))
			if (layer.Material.IsValid()) named.insert(std::string(layer.Material.Text()));
		world.Each<const scene::MaterialRef>([&](ecs::Entity, const scene::MaterialRef &material) {
			if (material.Asset.IsValid()) named.insert(std::string(material.Asset.Text()));
		});
		return named;
	}

	// Those of `named` that the build did not bake, and the maps their materials miss.
	inline std::vector<std::string> NotShipped(const std::set<std::string> &named) {
		const std::filesystem::path assets = core::Paths::Base().parent_path() / "assets";
		std::vector<std::string> missing;
		for (const std::string &name : named) {
			std::ifstream file(assets / name, std::ios::binary);
			const std::vector<char> read{std::istreambuf_iterator<char>(file), {}};
			std::vector<std::byte> bytes;
			for (const char value : read)
				bytes.push_back(std::byte(static_cast<unsigned char>(value)));
			core::ByteReader reader(bytes);
			assets::MaterialData material;
			if (!name.starts_with("demoassets/") || !assets::Material::Read(reader, material)) {
				missing.push_back(name);
				continue;
			}
			for (const std::string &map : {material.ColourMap, material.NormalMap, material.PackedPbrMap})
				if (map.empty() || !std::filesystem::is_regular_file(assets / map))
					missing.push_back(name + ": " + map);
		}
		return missing;
	}
}
