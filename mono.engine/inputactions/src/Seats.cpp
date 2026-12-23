// Which player a pad goes to: the one it had, the one the game gave it to, or the one
// its own press of the map's join action asks for.

#include <engine/inputactions/InputActions.hpp>
#include <engine/inputactions/Seats.hpp>

#include <algorithm>
#include <utility>

namespace engine::inputactions {

	namespace {
		bool IsPad(const DeviceRecord &device) {
			return device.Connected &&
				   (device.Kind == DeviceKind::Gamepad || device.Kind == DeviceKind::Joystick);
		}
	}

	bool Matches(const PadSeat &seat, const DeviceRecord &device) {
		if (seat.Fingerprint != 0 && device.Fingerprint != 0) return seat.Fingerprint == device.Fingerprint;
		return !seat.Model.empty() && seat.Model == ModelOf(device);
	}

	void ClampSeats(std::vector<PadSeat> &seats) {
		std::vector<PadSeat> kept;
		for (PadSeat &seat : seats) {
			if (seat.Slot >= MAXIMUM_SLOTS || (!seat.Model.empty() && !IsModel(seat.Model)) ||
				(seat.Fingerprint == 0 && seat.Model.empty()))
				continue;
			// One pad has one player.
			const bool twice = std::ranges::any_of(kept, [&seat](const PadSeat &other) {
				return seat == other || (seat.Fingerprint != 0 && seat.Fingerprint == other.Fingerprint);
			});
			if (!twice) kept.push_back(std::move(seat));
		}
		if (kept.size() > MAXIMUM_PAD_SEATS)
			kept.erase(kept.begin(), kept.end() - static_cast<std::ptrdiff_t>(MAXIMUM_PAD_SEATS));
		seats = std::move(kept);
	}

	void InputActions::SetSeats(std::vector<PadSeat> seats) {
		ClampSeats(seats);
		if (seats == Remembered) return;
		Remember(std::move(seats));
		SeatPads();
	}

	bool InputActions::IsTaken(const PadSeat &seat, uint8_t except) const {
		return std::ranges::any_of(Registry.All(), [&](const DeviceRecord &device) {
			return IsPad(device) && device.Slot == seat.Slot && device.Handle.Index != except &&
				   Matches(seat, device);
		});
	}

	uint8_t InputActions::SeatOf(const DeviceRecord &device, bool here) const {
		for (const PadSeat &seat : Remembered) {
			if ((Slot(seat.Slot) != nullptr) == here && Matches(seat, device) &&
				!IsTaken(seat, device.Handle.Index))
				return seat.Slot;
		}
		return NO_SLOT;
	}

	void InputActions::RememberSeat(const DeviceRecord &device, uint8_t before, uint8_t slot) {
		PadSeat seat{device.Fingerprint, ModelOf(device), slot};
		if (!IsPad(device) || (seat.Fingerprint == 0 && seat.Model.empty())) return;
		std::vector<PadSeat> seats = Remembered;
		std::erase_if(seats, [&](const PadSeat &old) {
			// Of a player who has another pad now, only the pads they really have.
			if (old.Slot == slot) return !IsTaken(old, device.Handle.Index) || Matches(old, device);
			if (!Matches(old, device)) return false;
			// Without a fingerprint the row may be about another pad of the model, which
			// stays where it is.
			return (old.Fingerprint != 0 && old.Fingerprint == device.Fingerprint) ||
				   (old.Slot == before && !IsTaken(old, device.Handle.Index));
		});
		if (slot != NO_SLOT) seats.push_back(std::move(seat));
		Remember(std::move(seats));
	}

	void InputActions::Remember(std::vector<PadSeat> seats) {
		ClampSeats(seats);
		if (seats == Remembered) return;
		Remembered = std::move(seats);
		SeatsRevision++;
	}

	void InputActions::ForgetSeatsOf(uint8_t slot) {
		std::vector<PadSeat> seats = Remembered;
		std::erase_if(seats, [slot](const PadSeat &seat) { return seat.Slot == slot; });
		Remember(std::move(seats));
	}

	void InputActions::Recall(uint8_t index, uint8_t slot) {
		(void)MoveDevice(Registry.At(index).Handle, slot);
		Settled.set(index);
		Recalled.set(index);
	}

	void InputActions::TakeSeatsOf(uint8_t slot) {
		for (uint8_t index = FIRST_PAD_DEVICE; index < FIRST_FREE_DEVICE; index++) {
			const DeviceRecord &pad = Registry.At(index);
			if (!IsPad(pad) || (Settled.test(index) && pad.Slot != NO_SLOT)) continue;
			const bool theirs = std::ranges::any_of(Remembered, [&](const PadSeat &seat) {
				return seat.Slot == slot && Matches(seat, pad) && !IsTaken(seat, index);
			});
			if (theirs) Recall(index, slot);
		}
	}

	bool InputActions::AssignDevice(DeviceHandle device, uint8_t slot) {
		const DeviceRecord *record = Registry.Find(device);
		const uint8_t before = record != nullptr ? record->Slot : NO_SLOT;
		if (!MoveDevice(device, slot)) return false;
		Settled.set(device.Index);
		Recalled.reset(device.Index);
		// A pad this player was only remembered by, and that nobody has touched, is somebody
		// else's who has yet to join.
		for (uint8_t index = FIRST_PAD_DEVICE; slot != NO_SLOT && index < FIRST_FREE_DEVICE; index++) {
			if (!Recalled.test(index) || Registry.At(index).Slot != slot) continue;
			Recalled.reset(index);
			(void)MoveDevice(Registry.At(index).Handle, NO_SLOT);
		}
		RememberSeat(*record, before, slot);
		return true;
	}

	void InputActions::SeatPads(bool ruleEnded) {
		uint8_t first = NO_SLOT;
		int best = -1;
		bool served = false;
		for (uint8_t index = FIRST_PAD_DEVICE; index < FIRST_FREE_DEVICE; index++) {
			const DeviceRecord &pad = Registry.At(index);
			if (!IsPad(pad)) continue;
			if (!Settled.test(index)) {
				if (const uint8_t slot = SeatOf(pad, true); slot != NO_SLOT) Recall(index, slot);
			}
			if (Settled.test(index)) {
				served = served || pad.Slot == 0;
				continue;
			}
			// The first player keeps the pad they use, and is not given one that somebody
			// who is still to come had.
			const bool theirs = pad.Slot == 0;
			const int claim = theirs && LastUsed[0] == pad.Handle ? 3
							  : SeatOf(pad, false) != NO_SLOT	  ? 0
							  : theirs							  ? 2
																  : 1;
			if (claim > best) {
				best = claim;
				first = index;
			}
		}
		if (!Merged.Join && !ruleEnded) return;
		if (served || (Merged.Join && Merged.Join->FirstPadWaits)) first = NO_SLOT;
		const bool alone = std::ranges::count_if(Slots, &SlotState::Active) == 1;
		for (uint8_t index = FIRST_PAD_DEVICE; index < FIRST_FREE_DEVICE; index++) {
			const DeviceRecord &pad = Registry.At(index);
			if (!IsPad(pad) || Settled.test(index)) continue;
			const bool plays = Merged.Join ? index == first : alone;
			(void)MoveDevice(pad.Handle, plays ? uint8_t{0} : NO_SLOT);
		}
	}

	bool InputActions::AsksToJoin(ControlId control) const {
		const ActionDefinition *action = Merged.Join ? Merged.FindAction(Merged.Join->Action) : nullptr;
		return action != nullptr &&
			   std::ranges::any_of(action->Bindings, [control](const BindingDefinition &binding) {
				   return IsJoinBinding(binding) && FindControl(binding.Controls[0]) == control;
			   });
	}

	void InputActions::LetJoin() {
		for (const DeviceHandle &device : std::exchange(Joining, {})) {
			const DeviceRecord *pad = Registry.Find(device);
			// The game may have answered `DeviceActivated` itself.
			if (pad == nullptr || pad->Slot != NO_SLOT || !Merged.Join) continue;
			// Who they were last time, or the first place that nobody here had, or any.
			const uint8_t players = Merged.Join->Players;
			const auto held = [this, &pad](uint8_t slot) {
				return std::ranges::any_of(Registry.All(), [&](const DeviceRecord &other) {
					return IsPad(other) && other.Slot == NO_SLOT && &other != pad &&
						   SeatOf(other, false) == slot;
				});
			};
			uint8_t slot = SeatOf(*pad, false);
			for (const bool any : {false, true}) {
				for (uint8_t index = 0; slot >= players && index < players; index++)
					if (Slot(index) == nullptr && (any || !held(index))) slot = index;
			}
			if (slot >= players) continue;
			(void)Activate(slot);
			(void)AssignDevice(device, slot);
		}
	}
}
