#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/InputAutomation.hpp>

#include <algorithm>

namespace engine::scene {

	namespace {
		using AutomatedInput = std::variant<InputAutomationEvent, TouchAutomationEvent>;

		// Whether two inputs are on one control.
		bool OneControl(const AutomatedInput &left, const AutomatedInput &right) {
			if (left.index() != right.index()) return false;
			if (const auto *finger = std::get_if<TouchAutomationEvent>(&left))
				return finger->Finger == std::get<TouchAutomationEvent>(right).Finger;
			const auto &one = std::get<InputAutomationEvent>(left);
			const auto &two = std::get<InputAutomationEvent>(right);
			return one.Kind == two.Kind && one.Code == two.Code && one.Button == two.Button &&
				   one.Key == two.Key;
		}

		// Whether an input leaves a control held, and whether it lets one go.
		enum class Effect : uint8_t { None, Holds, Releases };

		Effect EffectOf(const AutomatedInput &input) {
			if (const auto *finger = std::get_if<TouchAutomationEvent>(&input))
				return finger->Phase == TouchAutomationPhase::Up ? Effect::Releases : Effect::Holds;
			const auto &event = std::get<InputAutomationEvent>(input);
			switch (event.Kind) {
			case InputAutomationKind::MouseButton:
			case InputAutomationKind::Key:
			case InputAutomationKind::GamepadButton:
				return event.State == InputAutomationState::Up ? Effect::Releases : Effect::Holds;
			case InputAutomationKind::GamepadAxis:
				return event.X == 0.0f && event.Y == 0.0f ? Effect::Releases : Effect::Holds;
			default:
				return Effect::None;
			}
		}

		// The input that lets go of what `input` holds.
		AutomatedInput ReleaseOf(AutomatedInput input) {
			if (auto *finger = std::get_if<TouchAutomationEvent>(&input)) {
				finger->Phase = TouchAutomationPhase::Up;
				return input;
			}
			auto &event = std::get<InputAutomationEvent>(input);
			event.State = InputAutomationState::Up;
			if (event.Kind == InputAutomationKind::GamepadAxis) event.X = event.Y = 0.0f;
			return input;
		}
	}

	std::string_view Describe(AutomationRefusal refusal) {
		switch (refusal) {
		case AutomationRefusal::None:
			return "None";
		case AutomationRefusal::NoHost:
			return "NoHost";
		case AutomationRefusal::StoppedByUser:
			return "StoppedByUser";
		case AutomationRefusal::NotFocused:
			return "NotFocused";
		case AutomationRefusal::QueueFull:
			return "QueueFull";
		case AutomationRefusal::RateLimited:
			return "RateLimited";
		case AutomationRefusal::OutsideViewport:
			return "OutsideViewport";
		case AutomationRefusal::NotVisible:
			return "NotVisible";
		}
		return "None";
	}

	void AutomationState::Host(core::Vector2 viewport, AutomationRefusal blocked) {
		Size = viewport;
		Refused = blocked;
		if (blocked != AutomationRefusal::None && Active()) Cancel(Describe(blocked));
	}

	std::vector<AutomationEntry> AutomationState::TakeDue(uint64_t tick) {
		std::vector<AutomationEntry> due;
		if (Entries.empty()) return due;
		// Requests are queued out of order when a hold ends after a later click, and
		// two due at one tick keep the order they were asked in.
		std::stable_sort(
			Entries.begin(), Entries.end(), [](const AutomationEntry &left, const AutomationEntry &right) {
				return left.DueTick < right.DueTick;
			}
		);
		auto last = std::find_if(Entries.begin(), Entries.end(), [tick](const AutomationEntry &entry) {
			return entry.DueTick > tick;
		});
		// A host slower than the world finds a press and its release due together. The
		// release waits for the next frame, or nobody would see the press.
		const AutomationEntry *first = Entries.data();
		last = std::find_if(Entries.begin(), last, [&](const AutomationEntry &entry) {
			return EffectOf(entry.What) == Effect::Releases &&
				   std::any_of(first, &entry, [&](const AutomationEntry &earlier) {
					   return EffectOf(earlier.What) == Effect::Holds && OneControl(earlier.What, entry.What);
				   });
		});
		due.assign(std::make_move_iterator(Entries.begin()), std::make_move_iterator(last));
		Entries.erase(Entries.begin(), last);
		for (const AutomationEntry &entry : due)
			Note(entry);
		if (!due.empty()) FedTick = tick;
		FedCount += due.size();
		return due;
	}

	void AutomationState::Note(const AutomationEntry &entry) {
		const Effect effect = EffectOf(entry.What);
		if (effect == Effect::None) return;
		const auto held = std::find_if(Holds.begin(), Holds.end(), [&](const AutomationHold &hold) {
			return OneControl(hold.Release, entry.What);
		});
		if (effect == Effect::Releases) {
			if (held != Holds.end()) Holds.erase(held);
			return;
		}
		// The last to press a control is the one who holds it.
		if (held != Holds.end())
			*held = {ReleaseOf(entry.What), entry.Owner};
		else
			Holds.push_back({ReleaseOf(entry.What), entry.Owner});
	}

	AutomationRefusal AutomationState::Admit(uint64_t tick, size_t entries) {
		const auto refuse = [this](AutomationRefusal refusal) {
			RefusedCount++;
			return refusal;
		};
		if (Refused != AutomationRefusal::None) return refuse(Refused);
		if (CallTick != tick) {
			CallTick = tick;
			CallCount = 0;
		}
		if (CallCount >= MAXIMUM_AUTOMATION_CALLS) return refuse(AutomationRefusal::RateLimited);
		if (Entries.size() + entries > MAXIMUM_AUTOMATION_QUEUE) return refuse(AutomationRefusal::QueueFull);
		CallCount++;
		return AutomationRefusal::None;
	}

	void AutomationState::Queue(
		std::string_view lane, std::vector<Step> steps, uint64_t rest, uint64_t tick, AutomationOwner owner
	) {
		if (steps.empty()) return;
		// Lanes that are free and owners whose requests have all begun say nothing.
		std::erase_if(Lanes, [tick](const Lane &known) { return known.Free <= tick; });
		std::erase_if(Starts, [tick](const Started &known) { return known.Tick <= tick; });

		uint64_t start = tick;
		const auto busy =
			std::find_if(Lanes.begin(), Lanes.end(), [&](const Lane &known) { return known.Name == lane; });
		if (busy != Lanes.end()) start = std::max(start, busy->Free);
		const auto begun = std::find_if(Starts.begin(), Starts.end(), [&](const Started &known) {
			return known.Owner == owner;
		});
		if (begun != Starts.end()) start = std::max(start, begun->Tick);

		uint64_t last = start;
		for (Step &step : steps) {
			last = start + step.Offset;
			Entries.push_back({std::move(step.What), owner, last});
		}
		const uint64_t free = last + rest;
		if (busy != Lanes.end())
			busy->Free = free;
		else if (free > tick)
			Lanes.push_back({std::string(lane), free});
		if (begun != Starts.end())
			begun->Tick = start;
		else if (start > tick)
			Starts.push_back({owner, start});
	}

	template <class Matches>
	void AutomationState::ReleaseWhere(uint64_t tick, bool ended, const Matches &matches) {
		std::erase_if(Entries, [&](const AutomationEntry &entry) { return matches(entry.Owner); });
		const bool alone = std::all_of(Holds.begin(), Holds.end(), [&](const AutomationHold &hold) {
			return matches(hold.Owner);
		});
		if (ended && alone && !Holds.empty()) {
			Holds.clear();
			EndedCount++;
		}
		// The hold stays until its release is fed, which is the next frame.
		for (const AutomationHold &hold : Holds) {
			if (matches(hold.Owner)) Entries.push_back({hold.Release, hold.Owner, tick});
		}
		std::erase_if(Starts, [&](const Started &known) { return matches(known.Owner); });
	}

	void AutomationState::Release(AutomationOwner owner, uint64_t tick) {
		ReleaseWhere(tick, false, [&](const AutomationOwner &other) { return other == owner; });
	}

	void AutomationState::ReleaseScript(AutomationOwner owner, uint64_t tick) {
		ReleaseWhere(tick, true, [&](const AutomationOwner &other) { return other == owner; });
	}

	void AutomationState::ReleaseRuntime(uint64_t runtime, uint64_t tick) {
		ReleaseWhere(tick, true, [&](const AutomationOwner &other) { return other.Runtime == runtime; });
	}

	void AutomationState::ReleaseMissing(const ecs::Store &store, uint64_t tick) {
		if (!Active()) return;
		ReleaseWhere(tick, true, [&](const AutomationOwner &other) {
			return other.Script != ecs::NULL_ENTITY && !store.Alive(other.Script);
		});
	}

	void AutomationState::Cancel(std::string_view reason) {
		Entries.clear();
		Holds.clear();
		Lanes.clear();
		Starts.clear();
		CancelCount++;
		LastReason = reason;
	}

	size_t AutomationState::Waiting(AutomationOwner owner) const {
		return static_cast<size_t>(std::count_if(
			Entries.begin(), Entries.end(), [&](const AutomationEntry &entry) { return entry.Owner == owner; }
		));
	}

	AutomationState &EnsureAutomation(ecs::Store &store) {
		if (auto *state = store.ResourceMutable<AutomationState>()) return *state;
		store.SetResource(AutomationState{});
		return *store.ResourceMutable<AutomationState>();
	}
}
