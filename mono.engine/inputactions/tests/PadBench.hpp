#pragma once

// A host with an adapter's pads, for tests: events written by hand, sticks by their row.

#include <engine/inputactions/InputActions.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::inputactions {
	// A host with an adapter's pads, whose events are written by hand.
	struct PadBench {
		InputActions Actions;
		scene::InputState Input;
		scene::ControllerState Rows;
		DeviceRegistry Adapter;
		std::vector<PhysicalEvent> Events;
		uint64_t Sequence = 0;
		double Elapsed = 0.0;

		DeviceHandle Plug(uint8_t pad, uint16_t motors, uint16_t vendor = 0, uint16_t product = 0) {
			DeviceRecord record;
			record.Kind = DeviceKind::Gamepad;
			record.Capabilities = motors;
			record.DisplayName = "Pad " + std::to_string(pad);
			record.Vendor = vendor;
			record.Product = product;
			const DeviceHandle handle =
				Adapter.ConnectAt(static_cast<uint8_t>(FIRST_PAD_DEVICE + pad), std::move(record));
			Rows.Slots[pad].Connected = Rows.Slots[pad].Mapped = true;
			Feed();
			return handle;
		}
		// Moves a stick or a trigger of a pad as its row has it, where down is positive.
		void Push(DeviceHandle pad, size_t axis, float level) {
			Rows.Slots[pad.Index - FIRST_PAD_DEVICE].Axes[axis] = level;
			Feed();
			Tick();
		}
		void Unplug(DeviceHandle handle) {
			(void)Adapter.Disconnect(handle);
			Rows.Slots[handle.Index - FIRST_PAD_DEVICE] = {};
			Feed();
		}
		void Press(DeviceHandle device, std::string_view control) {
			for (const auto kind : {PhysicalEventKind::Press, PhysicalEventKind::Release})
				Events.push_back(
					{0,
					 ++Sequence,
					 device,
					 FindControl(control),
					 kind,
					 EventOrigin::Hardware,
					 ActionValue::Of(kind == PhysicalEventKind::Press)}
				);
			Feed();
			Tick();
		}
		void Feed() {
			HostInput host;
			host.Input = &Input;
			host.Controllers = &Rows;
			host.Sources[0].Devices = &Adapter;
			host.Sources[0].Events = Events;
			host.PresentSeconds = Elapsed;
			Actions.Feed(host);
			Events.clear();
		}
		void Tick(int count = 1) {
			for (int tick = 0; tick < count; tick++) {
				Elapsed += 1.0 / 60.0;
				Actions.AdvanceTick(Elapsed);
			}
		}
		RumbleLevels MotorsOf(size_t pad) const {
			return Actions.Rumble().Pads[pad];
		}
	};
}
