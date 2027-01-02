#pragma once

// Virtual devices as controls of named actions.
//
// Every live device is one source of the world's `inputactions::InputActions`, and
// each of its fields is the control `virtual/<definition>/<instance>/<field>`. This
// is the only place that knows both: the registry never hears of actions, and
// actions never hear of devices.
//
// It runs right before the actions are sampled, so an action reads a sample on the
// tick after the one that committed it, whatever the frame rate.
//
// @tier L9 · shared
// @since v0.28

#include <cstdint>

namespace engine::ecs {
	class Scheduler;
	class Store;
}

namespace engine::script {

	// The action slot of a device's local player, or `inputactions::NO_SLOT`.
	//
	// The one place where the two countings meet: a device counts players from 1, and
	// actions count slots from 0.
	uint8_t ActionSlotOf(uint32_t localPlayer);

	// Brings the world's actions up to what its virtual devices have committed.
	//
	// A button's every press and release is passed on in order. Of a stick, a vector or
	// a pose only the newest value is, because a tick reads only one. A device that went
	// stale, was disconnected or has ended is cancelled once. Nothing on a world without
	// actions, such as a server's.
	void SyncDeviceActions(ecs::Store &store);

	// Schedules `SyncDeviceActions` before the actions of a client's world are sampled.
	void InstallDeviceActions(ecs::Scheduler &scheduler);

	// Names the resource. It is never saved.
	void RegisterDeviceActionComponents();
}
