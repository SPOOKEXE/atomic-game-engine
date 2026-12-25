#pragma once

// What a server reads of the demo assets that ship with it.
//
// A server draws nothing, and still has to know the shape of what a body stands
// on, how a clip moves its rig and how long a sound is. For published content it
// reads the whole store once. For the packaged files under
// `assets::PACKAGED_PREFIX` it reads the ones its world names, and no others.
//
// The files are read inside the tick that first finds the name, before physics.
// So what a tick collides with depends on the world and on the shipped files, and
// never on how fast a disk is.
//
// @tier L12 · shared
// @since v0.28

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <unordered_set>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::game {

	// Reads for one world.
	class PackagedContentReader {
	  public:
		// @param root The directory that holds `demoassets/`, from `assets::PackagedRoot`.
		explicit PackagedContentReader(std::filesystem::path root);

		// Reads what the world names and does not have yet: collision geometry for
		// colliders and the meshes they are fitted to, root motion for clips, and
		// lengths for sounds. Costs a few compares while no such component changed.
		//
		// @return How many files were read.
		size_t Update(ecs::Store &store);

	  private:
		std::filesystem::path Root;
		// What the components that carry a name were at when they were last walked.
		uint64_t Scanned = 0;
		// Names with no usable file, each reported once.
		std::unordered_set<uint32_t> Unusable;
	};

	// Registers "content.packaged" in PreSimulation, before characters move. Does
	// nothing in an adopt-only store, whose host brings what it draws.
	void RegisterPackagedContentSystem(ecs::Scheduler &scheduler, const std::filesystem::path &root);
}
