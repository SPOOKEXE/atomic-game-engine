#pragma once

// What `Touched`, `TouchEnded` and the `PhysicsService` contact signals carry.
//
// @tier L9 · shared

#include <engine/ecs/StoreFwd.hpp>
#include <engine/physics/ContactReport.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/Signals.hpp>

#include <cstdint>
#include <vector>

namespace engine::script {
	// The `PhysicsService` signal each `physics::ContactReportKind` fires.
	inline constexpr const char *CONTACT_SIGNALS[physics::CONTACT_REPORT_KIND_COUNT] = {
		"ContactEnded", "ContactBegan", "ContactPersisted", "ContactImpact"
	};

	// The same names, interned.
	core::Name ContactSignalName(physics::ContactReportKind kind);

	// What the two parts themselves hear: `Touched`, `TouchEnded`, or
	// `PhysicsContact` for a kind only the service tells.
	SignalKind TouchSignal(physics::ContactReportKind kind);

	// Where a new runtime's cursor starts, so it never hears a contact from
	// before it existed.
	uint64_t NextContactReport(const ecs::Store &store);

	// The Workspace's contact news since `cursor`, oldest first. Copied, because
	// a handler may destroy a part or the physics world. Empty while no handler
	// of any contact signal is connected.
	std::vector<physics::ContactReport>
	TakeContactReports(const ecs::Store &store, const SignalTable &signals, uint64_t &cursor);

	// One report as the record a handler reads, without `Part0` and `Part1`,
	// which each VM adds. An ending has no point, normal, velocity or push.
	ScriptValue ContactReportPayload(const physics::ContactReport &report);
}
