#pragma once

// The surface mask brush: what the Surface Masks panel remembers, one stroke
// of the brush, and the picture of the paint over the world.
//
// Nothing here needs a window. `Editor` turns the pointer into rays and draws
// the panel; the painting, the undo record and the overlay are these functions.
//
// @tier L13 · client

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/world/Universe.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	class CommandLog;

	// The most cells the overlay draws in one viewport, half of what an
	// `adornments` pass takes.
	inline constexpr size_t MAXIMUM_OVERLAY_CELLS = size_t{1} << 15;

	// What the brush does, as the panel sets it.
	struct MaskBrushSettings {
		// The mask it paints, and what is erased from.
		engine::core::Name Mask;
		float Radius = 4.0f;
		float Strength = 1.0f;
		float Hardness = 0.5f;
		// Metres between presses as a share of the radius.
		float Spacing = 0.25f;
		bool Erase = false;
		// Stays on the part a stroke began on. The terrain counts as one part.
		bool OnlyThisSurface = false;
		// Paints the sides that face away from the brush too.
		bool AllSides = false;
	};

	// The brush of the engine that `settings` ask for.
	//
	// @param inverted Whether the modifier that swaps painting and erasing is held.
	engine::scene::MaskBrush BrushOf(const MaskBrushSettings &settings, bool inverted);

	// One press of the button to its release.
	struct MaskStroke {
		bool Active = false;
		engine::world::WorldId World;
		uint64_t StoreIdentity = 0;
		size_t Viewport = 0;
		engine::scene::MaskBrush Brush;
		// Metres between presses.
		float Step = 1.0f;
		// What the stroke stays on, or null for everything in reach.
		engine::ecs::Entity Only;
		// Where it was pressed last, in the world and on the panel.
		std::optional<engine::scene::SurfaceHit> Last;
		std::array<float, 2> Pointer{};
		engine::scene::MaskHistory History;
		// Instances that hold as much paint as they may and were left alone.
		bool Refused = false;
	};

	// The surface under a ray that a stroke, or a brush about to begin one, is on.
	std::optional<engine::scene::SurfaceHit>
	AimMaskBrush(const engine::ecs::Store &store, const engine::core::Ray &ray, engine::ecs::Entity only);

	// Starts a stroke where a ray meets a surface.
	//
	// @return False when it meets none, and nothing is painted.
	bool BeginMaskStroke(
		engine::ecs::Store &store,
		MaskStroke &stroke,
		const MaskBrushSettings &settings,
		bool inverted,
		const engine::core::Ray &ray
	);

	// Carries a stroke on to where the pointer is now.
	//
	// Presses stand `Step` apart on the surface itself: the way between is asked
	// again as rays, so a fast stroke over a hill does not cut through it.
	//
	// @param along The ray under the pointer from where it was, 0, to where it
	//              is, 1.
	void ExtendMaskStroke(
		engine::ecs::Store &store, MaskStroke &stroke, const std::function<engine::core::Ray(float)> &along
	);

	// What the undo list calls a stroke.
	std::string NameOfStroke(const MaskStroke &stroke);

	// Ends a stroke and records what it changed. Called inside a recording, so
	// that however many parts it crossed are one undo step.
	//
	// @return Whether anything changed.
	bool FinishMaskStroke(engine::ecs::Store &store, MaskStroke &stroke, CommandLog *log);

	// Ends a stroke and puts back what it changed.
	void CancelMaskStroke(engine::ecs::Store &store, MaskStroke &stroke);

	// Runs an edit that paints, fills or clears, and records what it changed.
	// Called inside a recording.
	//
	// @param instances Every instance the edit may touch.
	// @return Whether anything changed.
	bool EditMasks(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		CommandLog *log,
		std::span<const engine::ecs::Entity> instances,
		const std::string &description,
		const std::function<void(engine::ecs::Store &)> &edit
	);

	// A ring where the brush would press, lying on the surface: the edge of the
	// brush, and inside it the edge of full strength.
	void DrawMaskBrush(
		const engine::ecs::Store &store,
		const engine::scene::SurfaceHit &at,
		const engine::scene::MaskBrush &brush,
		const engine::core::Color3 &colour,
		std::vector<engine::render::AdornmentLine> &lines
	);

	// The coloured cells over what is painted. Kept while neither the paint, the
	// painted parts nor the camera's block of space changed.
	struct MaskOverlay {
		// Replaced whole when they change and never written after, so whoever holds
		// them knows them by their address. Never null.
		std::shared_ptr<const std::vector<engine::render::AdornmentFace>> Faces =
			std::make_shared<const std::vector<engine::render::AdornmentFace>>();
		// Whether there was more paint than `MAXIMUM_OVERLAY_CELLS`, and how far
		// from the camera the cells drawn reach.
		bool Partial = false;
		float Reach = 0.0f;

		// @param mask The mask to show, or an invalid name for every one.
		void
		Build(engine::ecs::Store &store, const engine::core::Vector3 &eye, const engine::core::Name &mask);

	  private:
		// What `Cells` was last compared with the world at, and what `Faces` were made for.
		//@{
		std::vector<uint64_t> Looked;
		std::vector<uint64_t> Built;
		//@}
		engine::scene::MaskCellCache Cells;
	};

	// What the Surface Masks panel remembers between frames. The masks are always
	// read from the world.
	struct SurfaceMaskPanel {
		MaskBrushSettings Brush;
		// Whether the paint is shown, and whether all of it or the brush's mask.
		bool ShowPaint = true;
		bool ShowAll = false;
		MaskStroke Stroke;
		std::string NewMask;
		engine::core::Color3 NewColour{0.9f, 0.1f, 0.1f};
		std::string Status;

		// Where the brush points this frame, by viewport.
		struct Aim {
			size_t Viewport = 0;
			engine::scene::SurfaceHit At;
			bool Inverted = false;
		};
		std::optional<Aim> Pointed;

		// A colour being dragged. The world keeps the old one until it ends, so
		// one drag is one undo step.
		engine::core::Name Recoloured;
		engine::core::Color3 Colour;

		// One per viewport, indexed like `Editor::Overlays`.
		std::vector<MaskOverlay> Overlays;
	};
}
