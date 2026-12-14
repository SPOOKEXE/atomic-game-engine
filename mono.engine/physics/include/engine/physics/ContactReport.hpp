#pragma once

// What game code hears about two parts touching.
//
// `ContactEvent` says that a pair began, kept or stopped touching, and nothing
// else. A report adds where, how hard and between which materials, and it is
// filtered by each part's `scene::ContactReporting`. Reports are the source of
// the script signals, `Touched` and `TouchEnded` among them.
//
// Reports stay readable until the first physics step of the next world tick.
// Each has a sequence number, so a reader keeps a cursor and never sees one
// twice. See `PhysicsWorld::Reports`.
//
// @tier L8 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::physics {

	enum class ContactReportKind : uint8_t {
		// The two stopped touching, or one of them is gone.
		Ended,
		// The two started touching.
		Began,
		// They touched last step and still do. Only for a part that asked.
		Persisted,
		// The push between them reached a part's threshold. Once per crossing.
		Impact,
	};

	inline constexpr size_t CONTACT_REPORT_KIND_COUNT = 4;

	// How many reports one world tick may hold, not counting the endings owed
	// to beginnings already delivered. Past it a report is dropped and counted.
	inline constexpr size_t MAXIMUM_CONTACT_REPORTS = 16384;

	// One step's news about one pair of parts.
	//
	// An `Ended` report has the pair, the materials and `Overlap`, and zero for
	// the rest: there is no contact left to measure.
	struct ContactReport {
		// The part with the smaller entity id, and the other. Either may be
		// gone in an `Ended` report.
		ecs::Entity A;
		ecs::Entity B;
		ContactReportKind Kind = ContactReportKind::Began;

		// One of the two is a trigger, so they overlap and push nothing.
		bool Overlap = false;

		// The deepest contact point, in world space on `B`'s surface, and which
		// features met there.
		core::Vector3 Point;
		uint32_t Feature = 0;

		// From `A` to `B`, at that point.
		core::Vector3 Normal;

		// `B`'s velocity at the point less `A`'s, as they arrived.
		core::Vector3 RelativeVelocity;

		// Summed over the pair's points, in newton seconds.
		//@{
		float NormalImpulse = 0.0f;
		float TangentImpulse = 0.0f;
		//@}

		core::Name MaterialA;
		core::Name MaterialB;
	};

	// What the report stream keeps about a touching pair between steps.
	struct ContactTouch {
		static constexpr uint8_t OVERLAP = 1;
		// The queue was full when it began, so no ending is owed.
		static constexpr uint8_t UNREPORTED = 2;
		// A part had endings switched off when it was last asked.
		static constexpr uint8_t QUIET_END = 4;
		// The push was at or over a threshold.
		static constexpr uint8_t STRUCK = 8;
		// Neither part moves and one of them sleeps, so no step tests the pair.
		// True for as long as `ContactReportState::RestingHolds`.
		static constexpr uint8_t RESTING = 16;

		core::Name MaterialA;
		core::Name MaterialB;
		uint8_t Flags = 0;

		void Set(uint8_t flag, bool on) {
			Flags = static_cast<uint8_t>(on ? Flags | flag : Flags & ~flag);
		}
	};

	// The report stream of one physics world.
	struct ContactReportState {
		// This tick's reports, oldest first, and the first one's sequence number.
		std::vector<ContactReport> Reports;
		uint64_t First = 0;

		// The world tick they belong to, and how many of them count against
		// `MAXIMUM_CONTACT_REPORTS`.
		uint64_t Tick = 0;
		size_t Counted = 0;

		// How many reports this world has dropped so far.
		uint64_t Dropped = 0;

		// Parallel to the touching pairs of the last step and of this one.
		std::vector<ContactTouch> Last;
		std::vector<ContactTouch> Now;

		// Whether nothing has happened that could end a `ContactTouch::RESTING`
		// pair. Whatever changes the static set, switches a part's touch off or
		// wakes a sleeper clears it, and the next publish asks every pair again.
		bool RestingHolds = false;

		// Lets go of an earlier tick's reports.
		void BeginStep(uint64_t tick) {
			if (tick == Tick) return;
			Tick = tick;
			Counted = 0;
			First += Reports.size();
			Reports.clear();
		}

		// Keeps a report, or counts it as dropped when the tick is full.
		bool Admit(const ContactReport &report) {
			if (report.Kind != ContactReportKind::Ended) {
				if (Counted == MAXIMUM_CONTACT_REPORTS) {
					Dropped++;
					return false;
				}
				Counted++;
			}
			Reports.push_back(report);
			return true;
		}
	};
}
