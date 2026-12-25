#pragma once

// What `InputActionService`'s signals carry: action transitions, device
// changes, rebinding and new bindings.
//
// Each VM's heartbeat takes the news once and fires it, so both hear the same
// values in the same order.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/inputactions/State.hpp>
#include <engine/script/Codec.hpp>

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::script {
	class SignalTable;

	// How far one runtime has heard its world's input actions.
	struct InputActionCursor {
		// Entries of the two rings already read.
		//@{
		uint64_t Transitions = 0;
		uint64_t Notices = 0;
		//@}
		// Revisions already announced.
		//@{
		uint32_t Map = 0;
		std::array<uint32_t, inputactions::MAXIMUM_SLOTS> Profiles{};
		std::array<uint32_t, inputactions::MAXIMUM_SLOTS> Models{};
		std::array<uint32_t, inputactions::MAXIMUM_SLOTS> Rebinds{};
		//@}
		// The language and the words, as `InputNames::Revision` has them. Zero until
		// somebody listens.
		uint64_t Names = 0;
	};

	// One signal to fire, and what it passes.
	struct InputActionNews {
		core::Name Signal;
		std::vector<ScriptValue> Arguments;
	};

	// Everything after now. What a runtime starts with.
	InputActionCursor FirstInputActionNews(const ecs::Store &store);

	// What happened since `cursor`, in order. Copied, because a handler may change
	// the map. Empty while nothing of the service is connected.
	std::vector<InputActionNews>
	TakeInputActionNews(ecs::Store &store, const SignalTable &signals, InputActionCursor &cursor);

	// The connection filter of `GetActionSignal(action, state)`.
	core::Name InputActionSignal(std::string_view action, inputactions::TransitionKind kind);

	// A typed value as a script reads it: a boolean, a number, a `Vector2`, a
	// `Vector3` or a `CFrame`, or nil for a pose nobody knows.
	ScriptValue InputActionValue(const inputactions::ActionValue &value);

	// Where a player's rebinding stands, as `GetRebind` and `RebindChanged` say it.
	ScriptValue RebindRecord(const inputactions::RebindSession &session);

	// One device, as `GetDevices` and the device signals say it.
	ScriptValue InputDeviceRecord(const inputactions::DeviceRecord &device);

	// A local player's number in scripts, which counts from one, or nil.
	ScriptValue LocalPlayerNumber(uint8_t slot);
}
