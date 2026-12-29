#pragma once

// The coats the Strand Editor works on: what a `Material` holds of one, the ready-made
// ones, the shapes a coat is tried on and the head it can put into a world.
//
// @tier L12 · client

#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/StrandStyle.hpp>
#include <engine/world/World.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace studio {
	class CommandLog;

	// The shader every such coat is drawn with.
	inline constexpr const char *COAT_SHADER = "engine.Fur";

	// A strand style and the numbers of the shader that go with it.
	struct StrandCoat {
		engine::scene::StrandStyle Style;
		// Metres the shares of `Style` are of, and how far the outermost layer stands off.
		float Size = 1.0f;
		float Height = 0.1f;
		// How far strands lean down, and with the wind.
		float Droop = 0.35f;
		float Wind = 0.3f;

		bool operator==(const StrandCoat &) const = default;
	};

	// What `engine.Fur` declares.
	const engine::scene::MaterialLayout &CoatLayout();

	// The numbers of a coat as a `DrawInstance` or a `Material` holds them, over the ones
	// that are there already.
	void PutCoatValues(const StrandCoat &coat, std::span<float, 16> values, uint16_t &mask);

	// The coat a `Material` draws, or nothing when its shader is another one. One that was
	// made with the shader's own numbers and no style is turned into a style that looks the
	// same.
	std::optional<StrandCoat> CoatOf(const engine::ecs::Store &store, engine::ecs::Entity material);

	// Makes a `Material` draw `coat`, as one edit that undo knows. Called inside
	// `Universe::Enter` while a recording is open.
	//
	// @return False when nothing changed or a value was refused.
	bool WriteCoat(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity material,
		const StrandCoat &coat,
		CommandLog &commands
	);

	// Makes a Material with `coat` and puts it on `parts`, on the same terms. `map` is what
	// its texture `coat` is, if anything.
	//
	// @return The Material, or null.
	engine::ecs::Entity CreateCoat(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		const std::string &name,
		const StrandCoat &coat,
		std::span<const engine::ecs::Entity> parts,
		CommandLog &commands,
		engine::core::Name map = {}
	);

	// A coat to start from.
	struct CoatPreset {
		const char *Name;
		StrandCoat Coat;
		// The colour the shape has in the picture.
		engine::core::Color3 Colour;
	};
	std::span<const CoatPreset> CoatPresets();
	const CoatPreset *FindCoatPreset(std::string_view name);

	// The head: a rounded block with stubble, two halves of long hair and a moustache.
	enum class HeadPiece : uint8_t { Stubble, Hair, MoustacheRight, MoustacheLeft };
	inline constexpr size_t HEAD_PIECES = 4;
	struct HeadPieceShape {
		const char *Name;
		// The preset it starts with.
		const char *Preset;
		engine::assets::MeshData Mesh;
	};
	// Every piece in the head's own space, metres, about its middle. Built once.
	const std::array<HeadPieceShape, HEAD_PIECES> &HeadShapes();
	// Where the stubble of the head grows, as the texture `coat` holds it: over the jaw and
	// up the cheeks, bare below the mouth.
	const engine::assets::TextureData &HeadStubbleMap();

	// Puts the head at `place` as a Model whose parts wear Materials with `coats`, in the
	// order of `HeadPiece`, on the same terms as `WriteCoat`.
	//
	// @return The Model, or null.
	engine::ecs::Entity InsertHead(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		const engine::core::Vector3 &place,
		const std::array<StrandCoat, HEAD_PIECES> &coats,
		CommandLog &commands
	);
}
