#include "WakeTrails.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace engine::render {
	namespace {
		// Metres a second from which on a body makes foam, and those above that at which it makes
		// all it can.
		constexpr float WAKE_FOAMS_FROM = 0.4f, WAKE_FOAMS_FULLY = 2.8f;
		// Seconds until a body makes all of its foam, and until it makes none any more.
		constexpr float WAKE_COMES = 0.25f, WAKE_GOES = 0.4f;
		// Seconds the foam behind a body lasts at most, for one without a size and for each metre of
		// its radius.
		constexpr float WAKE_LASTS = 0.6f, WAKE_LASTS_BY_SIZE = 1.0f;
		// The largest body there is a longer wake for, in metres of radius.
		constexpr float WAKE_LARGEST = 8.0f;
		// Metres in a step, besides what its speed takes it, past which a body was put elsewhere.
		constexpr float WAKE_LEAPS = 3.0f;
		// How much stronger another body must be to take the place of one that has a wake.
		constexpr float WAKE_KEEPS = 1.6f;
		// The longest step of the clock that is one, in seconds.
		constexpr double WAKE_LONGEST_STEP = 0.5;

		float MetresApart(const world::WorldPoint &a, const world::WorldPoint &b) {
			return static_cast<float>(std::hypot(a.X - b.X, a.Y - b.Y, a.Z - b.Z));
		}
	}

	float WakeLength(float radius) {
		const float size = std::clamp(radius, 0.0f, WAKE_LARGEST);
		return 1.5f + 3.0f * size + 1.5f * size * size;
	}

	float WakeSide(float radius, float behind) {
		// The slope and the width of the arms are those of `WakeCover` in `water-lighting.glsl`.
		return radius * 0.7f + behind * 0.3535534f + 0.12f + 0.05f * behind;
	}

	float WakeTrails::Mark::FoamAt(double now) const {
		return Foam * std::clamp(1.0f - static_cast<float>(now - Seconds) / Lasts, 0.0f, 1.0f);
	}

	void
	WakeTrails::Step(std::span<const WakeBody> bodies, const world::WorldOrigin &origin, double seconds) {
		const double went = seconds - Now;
		if (went < 0.0 || went > WAKE_LONGEST_STEP) Trails.clear();
		Now = seconds;
		const float step = static_cast<float>(std::clamp(went, 0.0, WAKE_LONGEST_STEP));
		if (went == 0.0 && !Trails.empty()) return;

		// The strongest have the places there are. One that has a wake keeps it against one that is
		// little stronger, or the two would take turns.
		struct Asking {
			const WakeBody *Body = nullptr;
			Trail *Has = nullptr;
			float Strength = 0.0f;
		};
		std::vector<Asking> asking;
		for (const WakeBody &body : bodies) {
			const auto has = std::ranges::find(Trails, body.Id, &Trail::Id);
			Asking asks{&body, has != Trails.end() ? &*has : nullptr, body.Speed * body.Radius};
			if (asks.Has != nullptr)
				asks.Strength *= WAKE_KEEPS;
			else if (body.Speed <= WAKE_FOAMS_FROM)
				continue;
			asking.push_back(asks);
		}
		std::ranges::sort(asking, [](const Asking &a, const Asking &b) {
			return a.Strength != b.Strength ? a.Strength > b.Strength : a.Body->Id < b.Body->Id;
		});

		std::vector<Trail> begun;
		std::vector<bool> led(Trails.size(), false);
		for (size_t rank = 0; rank < asking.size(); rank++) {
			const WakeBody &body = *asking[rank].Body;
			Trail *trail = asking[rank].Has;
			const world::WorldPoint place = world::WorldPointOf(origin, body.Place);
			if (trail != nullptr &&
				MetresApart(trail->Place, place) > WAKE_LEAPS + 2.0f * body.Speed * step) {
				// What it left stays behind.
				trail->Id = 0;
				trail = nullptr;
			}
			if (trail == nullptr) {
				if (body.Speed > WAKE_FOAMS_FROM && rank < MOST_WAKE_TRAILS)
					begun.push_back(
						{.Id = body.Id, .Place = place, .Radius = body.Radius, .Speed = body.Speed}
					);
				continue;
			}
			led[static_cast<size_t>(trail - Trails.data())] = true;
			trail->Place = place;
			trail->Radius = body.Radius;
			trail->Speed = body.Speed;
			const float makes =
				rank < MOST_WAKE_TRAILS
					? std::clamp((body.Speed - WAKE_FOAMS_FROM) / WAKE_FOAMS_FULLY, 0.0f, 1.0f)
					: 0.0f;
			trail->Foam += std::clamp(makes - trail->Foam, -step / WAKE_GOES, step / WAKE_COMES);
		}
		for (size_t index = 0; index < Trails.size(); index++) {
			Trail &trail = Trails[index];
			if (!led[index]) trail.Foam = std::max(trail.Foam - step / WAKE_GOES, 0.0f);
			// The last mark goes when the foam before it is gone too, for it is the end of the line.
			while (trail.Count > 0 && trail.Marks[trail.Count - 1].FoamAt(seconds) <= 0.0f &&
				   (trail.Count > 1 ? trail.Marks[trail.Count - 2].FoamAt(seconds) : trail.Foam) <= 0.0f)
				trail.Count--;
			if (!led[index] || trail.Count == trail.Marks.size()) continue;
			const float lasts = std::min(
				WAKE_LASTS + WAKE_LASTS_BY_SIZE * std::min(trail.Radius, WAKE_LARGEST),
				WakeLength(trail.Radius) / std::max(trail.Speed, WAKE_FOAMS_FROM)
			);
			// So many that all of the wake has marks, and the oldest is gone before a new one needs
			// its place.
			const float apart = lasts / static_cast<float>(trail.Marks.size() - 2);
			if (trail.Count > 0 && seconds - trail.Marks[0].Seconds < apart) continue;
			if (trail.Count == 0 && trail.Foam <= 0.0f) continue;
			std::shift_right(trail.Marks.begin(), trail.Marks.end(), 1);
			trail.Marks[0] = {trail.Place, seconds, lasts, trail.Foam};
			trail.Count++;
		}
		std::erase_if(Trails, [](const Trail &trail) { return trail.Foam <= 0.0f && trail.Count == 0; });
		for (Trail &trail : begun)
			if (Trails.size() < MOST_WAKE_TRAILS) Trails.push_back(trail);
	}

	size_t WakeTrails::Pack(const world::WorldOrigin &origin, WaterWakes &wakes) const {
		size_t count = 0;
		for (const Trail &trail : Trails) {
			WaterWake wake;
			const core::Vector3 head = world::LocalPositionOf(origin, trail.Place);
			wake.Place = {head.X, head.Y, head.Z, trail.Radius};
			wake.Marks[0] = {head.X, head.Y, head.Z, trail.Foam};
			float reach = trail.Radius * 1.35f + 0.25f, along = 0.0f;
			world::WorldPoint before = trail.Place;
			for (size_t index = 0; index < trail.Count; index++) {
				const Mark &mark = trail.Marks[index];
				const core::Vector3 at = world::LocalPositionOf(origin, mark.Place);
				wake.Marks[index + 1] = {at.X, at.Y, at.Z, mark.FoamAt(Now)};
				along += MetresApart(before, mark.Place);
				before = mark.Place;
				reach = std::max(reach, (at - head).Magnitude() + WakeSide(trail.Radius, along));
			}
			wake.Motion = {trail.Foam, static_cast<float>(trail.Count + 1), reach, 0.0f};
			wakes[count++] = wake;
		}
		return count;
	}
}
