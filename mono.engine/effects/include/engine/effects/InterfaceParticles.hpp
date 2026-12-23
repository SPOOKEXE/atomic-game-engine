#pragma once

// The particles of a world's interface: what its `ParticleEmitter2D`s throw.
//
// **Stepped where the interface is compiled and not in the world's tick.** An
// emitter's place comes from `gui::DrawList`, which only a machine that draws has,
// so a server has no particles here and a hidden element has none either. The list
// is only read, and stepping writes nothing it is made from: a moving particle
// never makes the interface lay out, compile or upload again.
//
// The pool, its blocks and the arithmetic are `ParticleSystem`'s, on the host. It is
// small, and its rows become quads in the interface's own pass, which is what gives
// them its order, clips, masks and canvases in the world.
//
// @tier L8

#include <engine/core/Name.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/gui/DrawList.hpp>

#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::effects {
	// The most 2D particles one emitter, and one world, has alive at once.
	//@{
	inline constexpr uint32_t MAX_INTERFACE_EMITTER_PARTICLES = 4096;
	inline constexpr uint32_t MAX_INTERFACE_PARTICLES = 32768;
	//@}

	// How long an emitter that is not drawn keeps its particles, in stepped seconds. A world
	// can have several lists in one frame and each draws only some of its emitters.
	inline constexpr double INTERFACE_EMITTER_GRACE = 0.25;

	// What this machine has going for one `ParticleEmitter2D`.
	//
	// @since v0.28
	struct InterfaceEmitterSlot {
		// Asked for with `EmitParticles` and not born yet.
		uint32_t Requested = 0;

		// The block it last had. Only true while that block's `Owner` agrees.
		uint32_t Block = NO_SLOT;

		// How long `Requested` has waited for the emitter to be drawn, in seconds.
		float Waited = 0.0f;

		bool ClearRequested = false;
	};

	// The pool of one world's 2D particles.
	//
	// @since v0.28
	struct InterfaceParticles {
		// Where a list draws one emitter's particles.
		struct Place {
			ecs::Entity Emitter;
			core::Rect Bounds;	   // The parent element, in canvas pixels.
			core::Vector2 Canvas;  // The size of that canvas.
			float Rotation = 0.0f; // The parent's, in degrees.
			float Corner = 0.0f;   // The radius of the parent's corners.
		};

		// What a block was last given, by its index.
		struct Row {
			Place At;
			float Scale = 0.0f;
			core::Vector2 Centre; // Of the emitter's box.
			core::Vector2 Moved;  // How far that went since the last step.
			float Travelled = 0.0f;
			// The list that moves it, by its address, and `Time` when it last did, negative
			// before. Others only draw it, until this one has stopped for a moment.
			//@{
			const gui::DrawList *List = nullptr;
			double Shown = -1.0;
			//@}
			double Seen = -1.0; // `Time` when any list last drew it.
			bool Stale = true;	// Whether its emitter was written since.
		};

		// Positions and velocities are in canvas pixels. Sizes are in units of
		// `PIXELS_PER_SIZE`, because a packed size stops at `MAX_PARTICLE_SIZE`.
		ParticleSystem Pool;
		std::vector<Row> Rows;

		// The places in the list with this signature.
		//@{
		std::vector<Place> Places;
		uint64_t PlacesOf = 0;
		//@}

		double Stepped = 0.0; // The `seconds` of the last step.
		// How much time all steps so far made pass. One after a stall is short, so a slow
		// frame does not look like a time in which nothing was drawn.
		double Time = 0.0;
		uint64_t EmitterVersion = 0;
		uint64_t InterfaceVersion = 0;
		uint64_t TextureRevision = 0;

		static constexpr float PIXELS_PER_SIZE = 64.0f;
	};

	// One particle as it is drawn.
	//
	// @since v0.28
	struct InterfaceParticle {
		core::Vector2 Position; // In canvas pixels.
		core::Vector2 Size;
		float Turn = 0.0f; // Clockwise, in radians.
		uint32_t Colour = 0xFFFFFFFF;
		uint32_t Cell = 0; // Of the flipbook.
	};

	// The particles of one emitter, one after the other in `InterfaceParticleFrame`.
	//
	// @since v0.28
	struct InterfaceParticleRun {
		ecs::Entity Emitter;
		uint32_t First = 0;
		uint32_t Count = 0;
		core::Name Texture;
		uint32_t Side = 1; // Cells across and down the texture.
		ParticleBlend Blend = ParticleBlend::Normal;
		bool Soft = false; // A round fading dot, where there is no texture.
	};

	// What one list draws, copied so that it outlives the world's tick.
	//
	// @since v0.28
	struct InterfaceParticleFrame {
		std::vector<InterfaceParticle> Particles;
		std::vector<InterfaceParticleRun> Runs;
	};

	// Moves the particles of the emitters a list draws, and gives birth to more.
	//
	// Several lists of one world may be stepped in a frame. Time passes once. An emitter
	// that two of them draw, as two views of one billboard do, follows its place in the
	// first and shows at the same place of its element in the other. One that none has
	// drawn for `INTERFACE_EMITTER_GRACE` loses its particles.
	//
	// @param list      Kept at one address from frame to frame, which is how it is known.
	// @param signature The list's, as `gui::Compiled` has it: while it is the same, so
	//                  are the emitters' places. Zero is never the same.
	// @param seconds   `core::Clock::Seconds()`, for all of a world's lists.
	ParticleStatistics
	StepInterfaceParticles(ecs::Store &store, const gui::DrawList &list, uint64_t signature, double seconds);

	// Copies the particles of the emitters a list draws, oldest first, so that those
	// which overlap keep their order for as long as they live.
	void CollectInterfaceParticles(
		const ecs::Store &store, const gui::DrawList &list, uint64_t signature, InterfaceParticleFrame &out
	);

	// Steps a list and collects it into `frame`, for a host that has one list.
	//
	// @return Whether the list has to be drawn again: it has particles, or had some in
	//         `frame` and now has none.
	bool AdvanceInterfaceParticles(
		ecs::Store &store,
		const gui::DrawList &list,
		uint64_t signature,
		double seconds,
		InterfaceParticleFrame &frame
	);
}
