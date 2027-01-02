#pragma once

// The Planet panel: the numbers a `TerrainPlanet` is baked from, the bake, and its globe. The
// numbers are the panel's own until a bake is done, which puts them and the map on the planet as
// one step. A bake goes on with the panel closed, and waits for Stop with a world that runs.
//
// @tier L12 · client

#include "PlanetGlobe.hpp"
#include "PlanetWork.hpp"
#include "ShellPicture.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/world/World.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace studio {
	class CommandLog;

	// Whether two planets are baked from the same numbers. Where one stands, how it pulls and what
	// its map is called do not count.
	bool SameBake(const engine::scene::TerrainPlanet &one, const engine::scene::TerrainPlanet &other);

	// Puts a bake on a planet: its map and the numbers of the panel, as edits of an open recording.
	//
	// @return Whether anything changed.
	bool PutBake(
		engine::ecs::Store &store,
		engine::world::WorldId world,
		engine::ecs::Entity planet,
		const engine::scene::TerrainPlanet &numbers,
		std::string_view content,
		CommandLog &commands
	);

	// The maps that lie in the store's `baked/` and that no origin delivers yet, read for the worlds
	// that name them. A map that nobody names stays for a while, since undo asks for it again.
	struct LocalPlanetMaps {
		// How many bytes of cells may stay that no world names.
		static constexpr size_t SPARE_BYTES = size_t(512) << 20;

		struct Reading {
			engine::core::Name Content;
			engine::parallel::Arrival<std::shared_ptr<const engine::scene::PlanetMap>> Map;
		};
		std::vector<Reading> Readings;
		// Names that were looked for, so that one that is not there is asked for once.
		std::unordered_set<engine::core::Name> Asked;
		// Those that came from the disk or a bake, the longest unnamed first.
		std::vector<std::pair<engine::core::Name, size_t>> Held;
		// What each world names, by index, and the revision it was read at.
		//@{
		std::unordered_map<uint32_t, std::vector<engine::core::Name>> Named;
		std::unordered_map<uint32_t, uint64_t> ReadAt;
		//@}
		std::unique_ptr<engine::parallel::TaskScope> Work;

		// Where a name lies under `baked`, or empty for one that would lead out of it or is no map.
		static std::filesystem::path PathOf(const std::filesystem::path &baked, std::string_view name);
		// Notes a map as held, the last to go.
		void Keep(engine::core::Name content, size_t bytes);
		// Takes out the names to let go of.
		std::vector<engine::core::Name> TakeSpare();
	};

	struct PlanetPanel : ShellPicture {
		PlanetPanel();

		// The planet shown, or null.
		engine::ecs::Entity Planet;
		engine::world::WorldId World;
		std::string Name;
		// Its numbers as they were read last, and those the panel would bake.
		//@{
		// arch-waiver ecs-copy: what was read last, to see that a script or an undo changed it.
		engine::scene::TerrainPlanet Held;
		// arch-waiver ecs-copy: numbers not baked yet, which the world is not to have.
		engine::scene::TerrainPlanet Draft;
		//@}
		uint32_t Side = 2048;

		GlobeLayer Layer = GlobeLayer::Height;
		std::shared_ptr<const PlanetGlobe> Globe;
		// What the globe is of, in words.
		std::string Shown;
		// The numbers it was baked from, when it is one of a bake.
		// arch-waiver ecs-copy: of a bake that the world does not have.
		std::optional<engine::scene::TerrainPlanet> Tried;
		// The ground a look was last asked for, so that each is looked at once.
		uint64_t Looked = 0;

		// Previews and bakes, and looks at planets as they are.
		//@{
		PlanetWork Work;
		PlanetWork Looks;
		//@}
		// Whose the work is.
		struct Order {
			engine::world::WorldId World;
			engine::ecs::Entity Planet;
			std::string Name;
			engine::scene::TerrainPlanet Numbers;
			bool Whole = false;
		};
		Order For;
		// A bake that is done and still has to be put on its planet.
		std::unique_ptr<BakedPlanet> Waiting;
		std::string Status;
		// Of the last bake that ended well.
		struct Result {
			std::string Content;
			size_t Bytes = 0;
			double Seconds = 0.0;
			engine::scene::PlanetBakeReport Report;
		};
		std::optional<Result> Last;

		LocalPlanetMaps Maps;
		// Where bakes go and are read from. Empty is `baked/` of the local store.
		std::filesystem::path Folder;
		std::filesystem::path Baked() const;

		// The globe as pixels, and what they were drawn of.
		//@{
		std::vector<std::byte> Pixels;
		uint32_t PixelSide = 0;
		uint64_t PixelKey = 0;
		bool PixelsFine = false;
		//@}

		GlobeView View() const {
			return {Orbit, Tip, Near};
		}
		// Draws the pixels again when what they show changed: roughly while it turns, and finely
		// once it rests.
		//
		// @return Whether there are new ones.
		bool Paint(uint32_t side);

		// Starts one for the planet that is shown. False while another runs.
		bool AskPreview();
		bool AskBake();
		// Drops the work for a world that goes away, or for all of them.
		void Forget(std::optional<engine::world::WorldId> world);
		// Stops everything and waits.
		void End();
	};
}
