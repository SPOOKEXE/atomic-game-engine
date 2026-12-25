#include <engine/inputactions/TouchSurface.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace engine::inputactions {

	namespace {
		struct Gestures {
			ControlId Tap = FindControl("touch/tap");
			ControlId Hold = FindControl("touch/hold");
			ControlId Left = FindControl("touch/swipe/left");
			ControlId Right = FindControl("touch/swipe/right");
			ControlId Up = FindControl("touch/swipe/up");
			ControlId Down = FindControl("touch/swipe/down");
			ControlId Point = FindControl("touch/point");
			ControlId Drag = FindControl("touch/drag");
			ControlId Pan = FindControl("touch/pan");
			ControlId Pinch = FindControl("touch/pinch");
			ControlId Rotate = FindControl("touch/rotate");
		};

		const Gestures &Named() {
			static const Gestures GESTURES;
			return GESTURES;
		}

		// The turn from one direction to another, clockwise on the screen, in half turns.
		float TurnBetween(const core::Vector2 &from, const core::Vector2 &to) {
			const float cross = from.X * to.Y - from.Y * to.X;
			return std::atan2(cross, from.Dot(to)) / std::numbers::pi_v<float>;
		}
	}

	void TouchSurface::SetControls(std::span<const TouchControlDefinition> rows) {
		const bool same = std::ranges::equal(rows, Rows, {}, {}, &TouchControlState::Definition);
		if (same) return;
		ReleaseAll();
		Rows.clear();
		for (const TouchControlDefinition &row : rows) {
			TouchControlState &state = Rows.emplace_back();
			state.Definition = row;
			if (!row.Action.empty()) state.Action = core::Name(row.Action);
		}
	}

	void TouchSurface::SetOptions(TouchOptions options) {
		if (options == Asked) return;
		Asked = std::move(options);
		for (TouchControlState &row : Rows)
			row.Place = PlaceTouchControl(row.Definition, Laid);
		Show();
		for (Finger &finger : Fingers) {
			if (!finger.Free()) continue;
			const uint8_t control = Choose(finger.Start, nullptr);
			if (control != NO_CONTROL) Give(finger, control);
		}
	}

	void TouchSurface::Update(const TouchScreen &screen, const std::function<bool(core::Name)> &live) {
		const bool moved = screen != Laid;
		Laid = screen;
		for (TouchControlState &row : Rows) {
			if (moved || row.Place.Size == 0.0f) row.Place = PlaceTouchControl(row.Definition, Laid);
			row.Live = row.Definition.Action.empty() || live(row.Action);
		}
		Show();
	}

	void TouchSurface::Show() {
		for (TouchControlState &row : Rows) {
			if (Asked.FixedSticks) row.Place.HasArea = false;
			row.Shown = Asked.Enabled && row.Live && row.Place.Size > 0.0f &&
						std::ranges::count(Asked.Hidden, row.Definition.Name) == 0;
		}
		for (Finger &finger : Fingers) {
			if (finger.Control != NO_CONTROL && !Rows[finger.Control].Shown) LetGo(finger);
		}
	}

	TouchSurface::Finger *TouchSurface::Find(uint32_t contact) {
		if (contact == 0) return nullptr;
		const auto found = std::ranges::find(Fingers, contact, &Finger::Contact);
		return found == Fingers.end() ? nullptr : &*found;
	}

	size_t TouchSurface::FreeCount() const {
		return static_cast<size_t>(std::ranges::count_if(Fingers, &Finger::Free));
	}

	bool TouchSurface::Owns(uint32_t contact) const {
		return contact != 0 && std::ranges::count(Owned, contact) != 0;
	}

	uint8_t TouchSurface::Choose(const core::Vector2 &point, const TouchInterface *front) const {
		uint8_t chosen = NO_CONTROL;
		float nearest = std::numeric_limits<float>::max();
		for (size_t index = 0; index < Rows.size(); index++) {
			const TouchControlState &row = Rows[index];
			if (!row.Shown || row.Definition.Kind != TouchControlKind::Button) continue;
			PlacedTouchControl place = row.Place;
			if (front != nullptr && front->Drawn) {
				if (const auto drawn = front->Drawn(row.Definition.Name)) {
					if (!drawn->Visible) continue;
					place.Centre = (drawn->Low + drawn->High) * 0.5f;
					place.Size = std::max(drawn->High.X - drawn->Low.X, drawn->High.Y - drawn->Low.Y);
				}
			}
			const float away = (point - place.Centre).Magnitude();
			if (!place.Hit(point, TouchControlKind::Button) || away >= nearest) continue;
			nearest = away;
			chosen = static_cast<uint8_t>(index);
		}
		if (chosen != NO_CONTROL) return chosen;
		// A stick's area may lie under buttons, so it comes after them.
		for (size_t index = 0; index < Rows.size(); index++) {
			const TouchControlState &row = Rows[index];
			if (row.Shown && row.Definition.Kind == TouchControlKind::Stick && row.Fingers == 0 &&
				row.Place.Hit(point, TouchControlKind::Stick))
				return static_cast<uint8_t>(index);
		}
		return NO_CONTROL;
	}

	void TouchSurface::Give(Finger &finger, uint8_t control) {
		Hold(finger, false);
		finger.Control = control;
		Owned[OwnedNext++ % Owned.size()] = finger.Contact;
		TouchControlState &row = Rows[control];
		row.Fingers++;
		if (row.Definition.Kind == TouchControlKind::Button) {
			if (row.Fingers == 1)
				Changes.push_back({control, {}, PhysicalEventKind::Press, ActionValue::Of(true)});
			return;
		}
		row.Origin = row.Place.HasArea ? finger.Start : row.Place.Centre;
		Push(control, finger.Position);
	}

	void TouchSurface::Push(uint8_t control, const core::Vector2 &at) {
		TouchControlState &row = Rows[control];
		core::Vector2 push = at - row.Origin;
		const float length = push.Magnitude();
		const float radius = std::max(row.Place.Radius(), 1.0f);
		// The zero is added so a thumb straight to the side reads 0 and not -0.
		push = core::Vector2{push.X, 0.0f - push.Y} * (1.0f / std::max(length, radius));
		if (push == row.Value) return;
		row.Value = push;
		Changes.push_back({control, {}, PhysicalEventKind::Value, ActionValue::Of(push)});
	}

	void TouchSurface::LetGo(Finger &finger) {
		if (finger.Control == NO_CONTROL) return;
		const uint8_t control = std::exchange(finger.Control, NO_CONTROL);
		finger.Taken = true;
		TouchControlState &row = Rows[control];
		row.Fingers--;
		if (row.Fingers != 0) return;
		if (row.Definition.Kind == TouchControlKind::Button) {
			Changes.push_back({control, {}, PhysicalEventKind::Release, ActionValue::Of(false)});
			return;
		}
		if (row.Value == core::Vector2{}) return;
		row.Value = {};
		Changes.push_back({control, {}, PhysicalEventKind::Value, ActionValue::Of(row.Value)});
	}

	void TouchSurface::Say(ControlId gesture, PhysicalEventKind kind, const ActionValue &value) {
		Changes.push_back({NO_CONTROL, gesture, kind, value});
	}

	void TouchSurface::Pulse(ControlId gesture) {
		Say(gesture, PhysicalEventKind::Press, ActionValue::Of(true));
		Say(gesture, PhysicalEventKind::Release, ActionValue::Of(false));
	}

	void TouchSurface::Hold(Finger &finger, bool held) {
		if (finger.Held == held) return;
		finger.Held = held;
		Say(Named().Hold,
			held ? PhysicalEventKind::Press : PhysicalEventKind::Release,
			ActionValue::Of(held));
	}

	void TouchSurface::Follow(Finger &finger, const core::Vector2 &at) {
		const core::Vector2 before = std::exchange(finger.Position, at);
		if (finger.Control != NO_CONTROL) {
			if (Rows[finger.Control].Definition.Kind == TouchControlKind::Stick) Push(finger.Control, at);
			return;
		}
		if (!finger.Free()) return;
		if ((at - finger.Start).Magnitude() > TOUCH_TRAVEL) finger.Travelled = true;
		const core::Vector2 step = at - before;
		const size_t free = FreeCount();
		if (free == 1) {
			Say(Named().Point, PhysicalEventKind::Value, ActionValue::Of(at));
			if (finger.Travelled) Say(Named().Drag, PhysicalEventKind::Motion, ActionValue::Of(step));
			return;
		}
		Say(Named().Pan,
			PhysicalEventKind::Motion,
			ActionValue::Of(step * (1.0f / static_cast<float>(free))));
		// The first two make the pinch, and the others only move the hand.
		std::array<const Finger *, 2> pair{};
		size_t found = 0;
		for (const Finger &other : Fingers) {
			if (other.Free() && found < pair.size()) pair[found++] = &other;
		}
		if (pair[0] != &finger && pair[1] != &finger) return;
		const core::Vector2 other = (pair[0] == &finger ? pair[1] : pair[0])->Position;
		const core::Vector2 was = before - other;
		const core::Vector2 now = at - other;
		const float gap = was.Magnitude();
		const float wide = now.Magnitude();
		if (gap < MINIMUM_PINCH_GAP || wide < MINIMUM_PINCH_GAP) return;
		if (gap != wide)
			Say(Named().Pinch, PhysicalEventKind::Motion, ActionValue::Of(std::log2(wide / gap)));
		if (const float turn = TurnBetween(was, now); turn != 0.0f)
			Say(Named().Rotate, PhysicalEventKind::Motion, ActionValue::Of(turn));
	}

	void TouchSurface::Lift(Finger &finger, bool cancelled, uint64_t tick) {
		Hold(finger, false);
		if (finger.Control != NO_CONTROL) {
			LetGo(finger);
		} else if (finger.Free() && finger.Alone && !cancelled) {
			Tapping = finger.Contact;
			const core::Vector2 path = finger.Position - finger.Start;
			if (path.Magnitude() >= SWIPE_TRAVEL && tick - finger.Tick <= SWIPE_TICKS) {
				const Gestures &named = Named();
				if (std::abs(path.X) >= std::abs(path.Y))
					Pulse(path.X > 0.0f ? named.Right : named.Left);
				else
					Pulse(path.Y > 0.0f ? named.Down : named.Up);
			}
		}
		finger = {};
	}

	void TouchSurface::Take(const scene::TouchEvent &event, const TouchInterface &front, uint64_t tick) {
		using enum scene::TouchEventKind;
		Finger *finger = Find(event.Contact);
		if (!std::isfinite(event.Position.X) || !std::isfinite(event.Position.Y)) return;
		switch (event.Kind) {
		case Started: {
			if (finger != nullptr) Lift(*finger, true, tick);
			const auto place = std::ranges::find(Fingers, 0u, &Finger::Contact);
			if (event.Contact == 0 || place == Fingers.end()) return;
			*place = {};
			place->Contact = event.Contact;
			place->Start = event.Position;
			place->Position = event.Position;
			place->Tick = tick;
			if (front.Takes && front.Takes(event.Position)) {
				place->Taken = true;
				return;
			}
			if (const uint8_t control = Choose(event.Position, &front); control != NO_CONTROL)
				return Give(*place, control);
			if (FreeCount() == 1)
				return Say(Named().Point, PhysicalEventKind::Value, ActionValue::Of(event.Position));
			for (Finger &other : Fingers) {
				if (!other.Free()) continue;
				other.Alone = false;
				Hold(other, false);
			}
			return;
		}
		case Moved:
			if (finger != nullptr) Follow(*finger, event.Position);
			return;
		case Ended:
			if (finger == nullptr) return;
			if (finger->Position != event.Position) Follow(*finger, event.Position);
			return Lift(*finger, event.Fingers == 0, tick);
		case Tap:
			if (event.Contact != 0 && event.Contact == std::exchange(Tapping, 0u)) Pulse(Named().Tap);
			return;
		case LongPress:
			if (finger == nullptr || !finger->Free() || !finger->Alone) return;
			return Hold(*finger, event.Phase != scene::TouchGesturePhase::End);
		default:
			// The gestures of all fingers together, which `UserInputService` tells of.
			return;
		}
	}

	void TouchSurface::ReleaseAll() {
		for (Finger &finger : Fingers) {
			if (finger.Contact == 0) continue;
			Hold(finger, false);
			LetGo(finger);
			finger.Taken = true;
		}
		Tapping = 0;
	}

	void TouchSurface::ForgetFingers() {
		ReleaseAll();
		Fingers.fill({});
	}

	std::span<const TouchChange> TouchSurface::TakeChanges() {
		std::swap(Given, Changes);
		Changes.clear();
		return Given;
	}
}
