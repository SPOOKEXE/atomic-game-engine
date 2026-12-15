#pragma once

// Measuring parts against their `scene::BreakLimits`. Private to this module.

#include <engine/ecs/Entity.hpp>
#include <engine/physics/BreakReport.hpp>

#include <cstdint>
#include <vector>

namespace engine::physics {

	struct PhysicsScope;

	// The reports of one world, and what it keeps between steps to make them.
	// Derived, like the contacts it is measured from: a snapshot restores it
	// empty and the next step starts over.
	struct BreakReportState {
		std::vector<BreakReport> Reports;
		uint64_t Tick = 0;
		uint64_t Dropped = 0;
		// Of `Dropped`, how many the host has been told of, and the first part
		// past the cap since then.
		uint64_t Recorded = 0;
		ecs::Entity DroppedPart;

		// The force on one part with a stress limit.
		struct Load {
			ecs::Entity Part;
			float Force = 0.0f;
			float Seconds = 0.0f;
			// Already reported, and still past the limit.
			bool Told = false;
			// Some of what touches it sleeps, and pushes as it last did.
			bool Resting = false;
		};
		// A part and what was pushing it past its impulse limit last step.
		struct Strike {
			ecs::Entity Part;
			ecs::Entity Other;

			bool operator<(const Strike &other) const {
				return Part.Id != other.Part.Id ? Part.Id < other.Part.Id : Other.Id < other.Other.Id;
			}
		};

		// Sorted, last step's and this one's.
		//@{
		std::vector<Load> Loads;
		std::vector<Load> LoadsNext;
		std::vector<Strike> Struck;
		std::vector<Strike> StruckNext;
		//@}
	};

	// Measures the step that just published. Workspace's scope only.
	void ReportBreaks(ecs::Store &store, const PhysicsScope &scope);

	void RegisterBreakReportState();
}
