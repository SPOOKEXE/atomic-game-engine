#pragma once

// The Strand Editor: a window that shapes one strand by its handles and a whole coat by its
// sliders, with a picture that follows both.
//
// @tier L12 · client

#include "ShellPicture.hpp"
#include "StrandCoats.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/World.hpp>

#include <array>
#include <cstdint>
#include <imgui.h>
#include <string>

namespace studio {
	enum class StrandShape : uint8_t { Ball, Block, Head };

	struct StrandEditorPanel : ShellPicture {
		StrandEditorPanel() : ShellPicture("studio.strand-editor", COAT_SHADER, 0.35f, 0.12f) {}

		// The Material whose coat is edited, or null while the coat belongs to nobody yet.
		engine::ecs::Entity Material;
		engine::world::WorldId World;
		std::string MaterialName;
		// What the sliders show. It follows the Material until a widget is held.
		StrandCoat Draft = CoatPresets().front().Coat;
		engine::core::Color3 Colour = CoatPresets().front().Colour;

		StrandShape Shape = StrandShape::Ball;
		// The coats of the head, and which of them the sliders edit.
		std::array<StrandCoat, HEAD_PIECES> Head = StartingHead();
		HeadPiece Piece = HeadPiece::Hair;
		std::string Status;

		// Each piece of the head with the preset it is made for.
		static std::array<StrandCoat, HEAD_PIECES> StartingHead();
		// The colour of what the coat is shown on.
		engine::core::Color3 Shown() const {
			return Shape == StrandShape::Head ? FindCoatPreset(HeadShapes()[size_t(Piece)].Preset)->Colour
											  : Colour;
		}
		// The coat of the piece that is edited follows the draft.
		void KeepPiece() {
			if (Shape == StrandShape::Head && Material == engine::ecs::NULL_ENTITY)
				Head[size_t(Piece)] = Draft;
		}
	};

	// The cut through one strand of a coat of `colour`. Its corner makes it square or a star,
	// its side flat.
	//
	// @return Whether a handle is held.
	bool DrawStrandCut(
		engine::scene::StrandStyle &style, float side, const engine::core::Color3 &colour = {1.0f, 1.0f, 1.0f}
	);
	// One strand from the side in its colours, with the layers that cut it. Its handles set the
	// thickness at the root, the middle and the tip, and where the middle is.
	bool DrawStrandSide(
		engine::scene::StrandStyle &style,
		ImVec2 size,
		const engine::core::Color3 &colour = {1.0f, 1.0f, 1.0f}
	);

	// The squareness whose cut passes `corner` along its diagonal, where a circle passes 1.
	float SquareThrough(float corner);
}
