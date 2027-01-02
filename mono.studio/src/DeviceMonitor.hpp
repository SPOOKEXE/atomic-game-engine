#pragma once

// What the Virtual Devices panel shows, read from one world.
//
// Reading copies text for every device, so only an open panel asks for it.

#include <engine/ecs/Entity.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/world/World.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace studio {
	// One field of the picked device.
	struct DeviceFieldRow {
		std::string Name;
		std::string Type;
		std::string Value;
		std::string Default;
		// Lowest and highest component seen, or empty before the first sample.
		std::string Seen;
		// What the schema allows, or empty for no limit.
		std::string Allowed;
		// Units and space, for people.
		std::string About;
		// Whether what was seen touches the end of what is allowed.
		bool AtLimit = false;
	};

	// One live device.
	struct DeviceRow {
		engine::ecs::Entity Handle = engine::ecs::NULL_ENTITY;
		// `<definition>/<name>`.
		std::string Name;
		uint32_t Player = 1;
		engine::scene::VirtualDeviceStatus Status = engine::scene::VirtualDeviceStatus::Created;
		std::string Reason;
		// Ticks since the last commit. Meaningless without a sample.
		uint64_t Age = 0;
		bool HasSample = false;
		// Raw samples that wait for the next tick.
		size_t Waiting = 0;
		size_t WaitingBytes = 0;
		engine::scene::VirtualDeviceDiagnostics Counters;
		// The bridge source that may feed it, or empty for scripts only.
		std::string Source;
		std::string Profile;
	};

	// Everything the panel draws of one world.
	struct DeviceMonitor {
		engine::world::WorldId World;
		// The device whose fields are listed.
		engine::ecs::Entity Picked = engine::ecs::NULL_ENTITY;
		std::vector<DeviceRow> Devices;
		std::vector<DeviceFieldRow> Fields;
		size_t Definitions = 0;
	};

	// Reads a world's devices, and the fields of the picked one. Picks the first when the picked one
	// has gone.
	void ReadDeviceMonitor(const engine::ecs::Store &store, DeviceMonitor &monitor);

	// A value as one short line.
	std::string DeviceValueText(const engine::scene::VirtualDeviceValue &value);
}
