#pragma once

// Studio's bakes of planets, away from the editor's frame: a globe of a body as it is, a small
// bake to look at, or the whole one with its file. It knows no editor and no world, so whoever
// owns it puts the result where it belongs.
//
// @tier L12 · client

#include "PlanetGlobe.hpp"

#include <engine/core/Clock.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace studio {
	// The side of a bake that is only looked at.
	inline constexpr uint32_t PLANET_PREVIEW_SIDE = 256;
	// The largest that a client takes.
	inline constexpr uint32_t PLANET_LARGEST_SIDE = 4096;

	// A whole bake, and its file beside the place it is to have. The file goes again with this,
	// unless `Keep` was called.
	struct BakedPlanet {
		BakedPlanet() = default;
		~BakedPlanet();
		BakedPlanet(const BakedPlanet &) = delete;
		BakedPlanet &operator=(const BakedPlanet &) = delete;

		std::shared_ptr<const engine::scene::PlanetMap> Map;
		// What it was made from.
		// arch-waiver ecs-copy: of a bake that the world does not have.
		engine::scene::TerrainPlanet Numbers;
		// Without its layers.
		engine::scene::PlanetBakeReport Report;
		// The name a `TerrainPlanet` calls it by, and the folder that name is read from.
		std::string Content;
		std::filesystem::path Folder;
		std::filesystem::path Partial;
		size_t Bytes = 0;
		double Seconds = 0.0;

		// Gives the file its name.
		//
		// @return False with why, when the disk would not.
		bool Keep(std::string &error);
	};

	// "planets/aurelia-1a2b3c4d.planet": the same land has the same name, and another bake of the
	// same planet leaves the file that undo goes back to.
	std::string PlanetContentName(std::string_view planet, uint64_t signature);

	// One piece of work at a time. The owner starts it, calls `Poll` each frame, and every member
	// is for the owner's thread.
	class PlanetWork {
	  public:
		PlanetWork() = default;
		// Stops what runs and waits for it to let go.
		~PlanetWork();
		PlanetWork(const PlanetWork &) = delete;
		PlanetWork &operator=(const PlanetWork &) = delete;

		// As in `PlanetBakeOptions`. Set while nothing runs.
		uint32_t Samples = 0;

		// Each answers false while something runs.
		//@{
		// A globe of a body as it is, with its map or without one.
		bool Look(std::shared_ptr<const engine::scene::PlanetGround> ground);
		// A globe of what a bake would give.
		bool Preview(const engine::scene::TerrainPlanet &numbers, uint32_t side = PLANET_PREVIEW_SIDE);
		// The same first, and then the bake itself, with a file under `folder`.
		//
		// @param name    What the planet is called.
		// @param preview Zero to go straight to the bake.
		bool Bake(
			const engine::scene::TerrainPlanet &numbers,
			uint32_t side,
			std::string name,
			std::filesystem::path folder,
			uint32_t preview = PLANET_PREVIEW_SIDE
		);
		//@}

		// Asks it to stop. `Poll` still tells the end, and nothing is left of it.
		void Cancel();
		// Stops it and waits for it to let go.
		void End();

		bool Running() const {
			return Task != nullptr;
		}
		// True once, on the call that finds it ended.
		bool Poll();

		// Of the work that runs.
		//@{
		float Fraction() const {
			return Done.load(std::memory_order_relaxed);
		}
		// "preview, plates", "rain", "writing".
		std::string Stage() const;
		double Seconds() const;
		//@}

		// The newest globe that nobody took yet, or null. One may come before the work ends.
		std::shared_ptr<const PlanetGlobe> TakeGlobe();
		// The bake that ended, or null.
		std::unique_ptr<BakedPlanet> TakeBaked() {
			return std::move(Baked);
		}
		// Why the last one gave nothing, or empty.
		const std::string &Failure() const {
			return Failed;
		}
		bool Stopped() const {
			return Stop.load(std::memory_order_relaxed);
		}

	  private:
		struct Running_ {
			engine::parallel::Arrival<> Ended{"planet bake"};
			engine::parallel::TaskScope Work{
				"studio.planet-bake",
				engine::parallel::TaskLane::Background,
				engine::core::ProfileCategory::Terrain
			};
		};

		template <class F> bool Launch(F &&work);
		// Bakes and shows the globe of it, between two shares of the whole.
		std::shared_ptr<const engine::scene::PlanetMap> Make(
			const engine::scene::TerrainPlanet &numbers,
			uint32_t side,
			float from,
			float to,
			engine::scene::PlanetBakeReport &report
		);
		void Show(std::shared_ptr<const PlanetGlobe> globe);
		void Write(std::string_view name, std::filesystem::path folder);

		std::atomic<bool> Stop{false};
		std::atomic<float> Done{0.0f};
		// The step, and whether it is of the preview. The last ones are the globe and the file.
		std::atomic<uint8_t> At{0};
		std::atomic<bool> Small{false};
		double Began = 0.0;
		std::string Failed;
		std::unique_ptr<BakedPlanet> Baked;
		std::mutex Lock;
		std::shared_ptr<const PlanetGlobe> Globe;
		// Last, so that the work ends before what it writes to goes.
		std::unique_ptr<Running_> Task;
	};
}
