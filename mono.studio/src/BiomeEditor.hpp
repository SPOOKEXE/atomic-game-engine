#pragma once

// The Biome Editor: a window that mixes a stack of biomes. The picture is in the middle, the
// biomes with their noises on its left, the pieces and the presets on its right, and every number
// is a slider. A stack can be put into any biome of another one, at its own scale.
//
// @tier L12 · client

#include "ShellPicture.hpp"

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/materials/ScatterMaterial.hpp>
#include <engine/world/World.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace studio {
	class CommandLog;

	// A stack somebody kept. They live in `biome-presets.json` in the person's folder.
	struct BiomePreset {
		std::string Name;
		std::string Text;
		float Size = 1.0f;
		float Height = 0.25f;

		bool operator==(const BiomePreset &) const = default;
	};
	// Those of the person, and the file written with others. Text no stack can be read from is left out.
	std::vector<BiomePreset> ReadBiomePresets(std::string &error);
	bool WriteBiomePresets(const std::vector<BiomePreset> &presets, std::string &error);

	enum class BiomeShape : uint8_t { Ground, Ball, Block };

	struct BiomeEditorPanel : ShellPicture {
		BiomeEditorPanel();

		// The Material whose stack is edited, or null while it belongs to nobody yet.
		engine::ecs::Entity Material;
		engine::world::WorldId World;
		std::string MaterialName;
		// What the sliders show. It follows the Material until a widget is held.
		engine::scene::ScatterMaterial Draft;
		// The colour under the pieces in the picture.
		engine::core::Color3 Colour{0.16f, 0.13f, 0.09f};
		BiomeShape Shape = BiomeShape::Ground;

		// What the boards show: a biome by name, a piece by its place in the stack, a preset by name.
		std::string Biome;
		size_t Piece = 0;
		std::string Preset;
		// The name in its box while somebody types.
		std::string Named;
		std::string Status;

		std::vector<BiomePreset> Own;
		bool OwnRead = false;
		// How the chosen preset is put in.
		float PutScale = 0.5f;
		float PutAmount = 1.0f;

		// Whether the middle shows where the biomes lie in place of the picture, and its colours:
		// `MAP_SIDE` a side, for the stack `MapKey` tells of.
		static constexpr int MAP_SIDE = 72;
		bool Map = false;
		uint64_t MapKey = 0;
		std::vector<ImU32> MapCells;

		// Keeps what is chosen in the stack.
		void Settle();
		// Lays the stack elsewhere by new seeds.
		void Shuffle();
		// Puts a stack into the chosen biome, or on all the ground.
		bool PutIn(const engine::scene::ScatterStyle &stack, std::string_view name, bool everywhere);
	};

	// The colour a biome has in the lists and on the map.
	ImU32 BiomeInk(size_t index);

	// Makes a `Material` draw a stack, or makes one that does and puts it on `parts`: see
	// `StyledMaterials.hpp`.
	//@{
	bool WriteBiomes(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity material,
		const engine::scene::ScatterMaterial &scatter,
		CommandLog &commands
	);
	engine::ecs::Entity CreateBiomes(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		const std::string &name,
		const engine::scene::ScatterMaterial &scatter,
		std::span<const engine::ecs::Entity> parts,
		CommandLog &commands
	);
	//@}
}
