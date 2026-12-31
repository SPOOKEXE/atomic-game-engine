#pragma once

// Every body of water in a world at one moment, ready to be asked about places.
//
// `CompileWater` reads the authored rows, the weather and the clock once.
// `WaterField::At` then answers how high the surface is over a place, how deep
// it is and how the water moves there, by the same waves and the same channel
// the renderer draws. A field is derived: build it, ask it, drop it. Nothing
// saves one.
//
// @tier L9 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/water/RiverChannels.hpp>
#include <engine/water/Shores.hpp>
#include <engine/water/Waves.hpp>

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::water {
	struct RoundWater;
	struct WaterRegion;

	// What the water is like over or under one place.
	struct WaterSample {
		ecs::Entity Body;
		// World Y of the surface, waves included. Of the water of a round body it is metres over
		// its zero height, as `scene::PlanetSet::AltitudeAt` has them.
		float Height = 0.0f;
		// The same without its waves, and the share of the waves'
		// height that is left this near a shore.
		//@{
		float RestHeight = 0.0f;
		float WaveShare = 1.0f;
		//@}
		// Metres from the surface at rest to the bed.
		float Depth = 0.0f;
		// The way up there, which `Height` and `Depth` are measured along.
		core::Vector3 Up{0.0f, 1.0f, 0.0f};
		core::Vector3 Normal{0.0f, 1.0f, 0.0f};
		// Of the water at the place asked about: waves, current and channel flow.
		core::Vector3 Velocity;
		float Density = 1000.0f;
		// White water, 0 to 1, and squeezed crests, 0 to 1.
		//@{
		float Rapids = 0.0f;
		float Crowding = 0.0f;
		//@}
	};

	// One body, prepared.
	struct CompiledWater {
		ecs::Entity Body;
		// arch-waiver ecs-copy: the settings this body was compiled from, taken
		// again each time the water is compiled.
		scene::WaterBody Settings;
		core::Vector3 Position;
		// The body's level X and Z axes; only its turn about Y counts.
		//@{
		core::Vector3 AxisX{1.0f, 0.0f, 0.0f};
		core::Vector3 AxisZ{0.0f, 0.0f, 1.0f};
		//@}
		// World Y of the surface at rest, displaced water included. A river
		// has it per section instead.
		float SurfaceY = 0.0f;
		WaveSet Waves;
		// Null for everything but a river, and the same object for as long as its
		// points and its level are.
		std::shared_ptr<const RiverChannels> Rivers;
		// What the places in `Rivers` are measured from.
		core::Vector3 RiversZero;
		// Whether it is part of a `Terrain` body. Its rivers are one of these with the shape
		// `River` and each pond is one with the shape `Ellipse`, all with the same `Body`.
		// None has a level of its own. Its painted water is the last one, with the shape `Terrain`.
		bool OfGround = false;
		// Whether it is a `Box`: a `Rectangle` that stands in air instead of ground, so that it
		// ends at its sides and its bed. `Position` is the middle of its top at rest.
		bool Enclosed = false;
		// Null for everything but a simulated body.
		std::shared_ptr<const WaterRegion> Cells;
		// The water that was painted, and where the world's zero is from the origin. Null for
		// everything but the painted part of a `Terrain` body.
		//@{
		std::shared_ptr<const scene::TerrainSnapshot> Painted;
		std::array<double, 3> PaintedZero{};
		//@}
		// The shore of an ocean, with a null `Map` for one without `ShoreWaves`.
		ShoreView Shore;
		// Everything the water can touch, waves included. Endless in X and Z
		// for an ocean.
		core::AABB Bounds;

		// The water over `place`, or nothing outside the shore and where a shore is dry now. `place.Y`
		// matters only to how fast the water moves there.
		[[nodiscard]] std::optional<WaterSample> At(const core::Vector3 &place) const;

		// Whether any of the water can reach into `box`. Loose, and never wrong when
		// it says no.
		[[nodiscard]] bool Reaches(const core::AABB &box) const;

		// World Y of the surface at rest over a level place, `Level` and displaced
		// water included, or nothing outside the shore and for a simulated or a painted body.
		[[nodiscard]] std::optional<float> RestHeightAt(float x, float z) const;

		// World Y of the bed of a body of the shape `Ocean`, `Rectangle` or `Ellipse`.
		[[nodiscard]] float BedY() const {
			return Position.Y - Settings.Size.Y;
		}

		// Metres from a level place to the nearest side of a rectangle or an ellipse, negative
		// outside it.
		[[nodiscard]] float EdgeAt(float x, float z) const;

		// Square metres of surface at rest; zero for an ocean, which has no end, for
		// a simulated body, whose cells keep their own, and for painted water.
		[[nodiscard]] float SurfaceArea() const;

		// Cubic metres of water at the current level; zero for an ocean and for painted water.
		[[nodiscard]] float Volume() const;
	};

	// Every body of water in a world, ready to be asked about places at one moment.
	struct WaterField {
		// The ponds of one ground: a run of `Bodies` in the order of the network's own.
		struct GroundPonds {
			size_t First = 0, Count = 0;
			std::shared_ptr<const scene::RiverNetwork> Network;
			// Where the world's zero is from the origin.
			core::Vector3 Zero;
		};

		// In entity order.
		std::vector<CompiledWater> Bodies;
		// In the order of `Bodies`.
		std::vector<GroundPonds> Ponds;
		// The seas and lakes of round bodies, or null in a flat world. Then no `Ocean` and no
		// `Terrain` is among `Bodies`.
		std::shared_ptr<const RoundWater> Round;
		// The clock the waves were taken at, in seconds.
		double Seconds = 0.0;

		// The authored body `body`, which for the ground is its rivers and not a pond. Null when
		// it is not here.
		[[nodiscard]] const CompiledWater *Of(ecs::Entity body) const;

		// Whether any of the water can reach into `box`, as `CompiledWater::Reaches` says.
		[[nodiscard]] bool Reaches(const core::AABB &box) const;

		// The water at `place`: of the bodies that reach it, the one whose
		// surface stands highest. Nothing when `place` is under every bed or no
		// body covers it. A place above the surface is answered, since the
		// surface below it is what a falling thing asks about. The water of a round body is asked
		// after all others.
		[[nodiscard]] std::optional<WaterSample> At(const core::Vector3 &place) const;

		// The same with `Height` and `RestHeight` in metres over `place` instead of over zero, along
		// `Up`, so flat water and that of a round body answer alike.
		[[nodiscard]] std::optional<WaterSample> Over(const core::Vector3 &place) const;
	};

	// The seconds waves are taken at: the authority's simulated time, on the
	// authority and on its replicas alike. All waves, ripples and splashes are functions
	// of it and of what the authority sends, so two machines show the same water at the
	// same number.
	//
	// Word of the authority comes a little early or late each time. Once the water step
	// has run, a replica's clock is drawn toward it instead of set, so it never stops or
	// runs back for that. Off by more than `world::CLOCK_JUMP_SECONDS`, it is set.
	[[nodiscard]] double WaterSeconds(const ecs::Store &store);

	// Prepares every enabled body in `Workspace` at `seconds`. Reads the wind of
	// the world's weather for each `WindSea`.
	//
	// @param store Mutable because a weather query prepares its layers, and because
	//              the channels of each river are kept in it until its points change.
	// @param wait  `Never` where a frame must not stop for the first channels of the ground's
	//              rivers. They are there some frames later, as later ones always are.
	[[nodiscard]] WaterField
	CompileWater(ecs::Store &store, double seconds, scene::TerrainWait wait = scene::TerrainWait::Start);

	// Whose weather a world's water lies under, or `NULL_ENTITY` in a world without any. It
	// walks through all `Lighting` holds: ask once for however many places.
	[[nodiscard]] ecs::Entity WeatherProviderOf(const ecs::Store &store);

	// Metres per second the weather of `provider` blows over `place`, or nothing without one.
	[[nodiscard]] std::optional<core::Vector3>
	WindOver(ecs::Store &store, ecs::Entity provider, const core::Vector3 &place);

	// The share of the authored wave height at a place `edge` metres from the
	// shore. The shader has the same curve.
	[[nodiscard]] float ShoreFadeAt(float edge, float fadeMetres);

	// The share of their height the waves of painted water have where its surface faces up by
	// `up`, the Y of its normal. Its sides have none. The shader has the same curve.
	[[nodiscard]] float PaintedWaveShare(float up);
}
