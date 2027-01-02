#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/BodyRate.hpp>

#include <algorithm>

namespace engine::scene {
	namespace {
		using core::Vector3;

		// `value` no longer than `most`.
		Vector3 AtMost(const Vector3 &value, float most) {
			const float length = value.Magnitude();
			return length > most ? value * (most / length) : value;
		}
	}

	float BodyRateOf(const ecs::Store &store, ecs::Entity body) {
		const BodyRate *row = store.Get<BodyRate>(body);
		return row == nullptr ? 1.0f : row->Rate;
	}

	bool AnyBodyRate(const ecs::Store &store) {
		// A walk over constant columns changes nothing, and only the store's signature says
		// otherwise.
		return const_cast<ecs::Store &>(store).Query<const BodyRate>().Count() != 0;
	}

	void TurnRate(Motion &motion, BodyRate &row, float rate, bool keepsPush) {
		const float before = row.Rate;
		// The volume it leaves decides as much as the one it comes into.
		const bool keeps = row.KeepsPush && keepsPush;
		row.KeepsPush = keepsPush;
		if (rate == before) return;
		row.Rate = rate;
		if (rate == 0.0f) {
			row.HeldLinear = motion.Linear / before;
			row.HeldAngular = motion.Angular / before;
			motion = {};
			return;
		}
		Motion next;
		if (before == 0.0f) {
			next = {row.HeldLinear * rate, row.HeldAngular * rate};
			row.HeldLinear = row.HeldAngular = {};
		} else {
			next = {motion.Linear * (rate / before), motion.Angular * (rate / before)};
		}
		if (rate > before) {
			const auto most = [keeps](const Vector3 &seen) {
				return keeps ? std::max(MAXIMUM_KEPT_SPEED, seen.Magnitude()) : seen.Magnitude();
			};
			next.Linear = AtMost(next.Linear, most(motion.Linear));
			next.Angular = AtMost(next.Angular, most(motion.Angular));
		}
		motion = next;
	}

	void SetBodyRate(ecs::Store &store, ecs::Entity body, float rate, bool keepsPush) {
		const Motion *moving = store.Get<Motion>(body);
		const BodyRate *row = store.Get<BodyRate>(body);
		if (moving == nullptr) {
			if (row != nullptr) store.Remove<BodyRate>(body);
			return;
		}
		if (row == nullptr && rate == 1.0f) return;
		BodyRate next = row == nullptr ? BodyRate{} : *row;
		const float before = next.Rate;
		const bool kept = next.KeepsPush;
		if (row != nullptr && before == rate && kept == keepsPush) return;
		Motion motion = *moving;
		TurnRate(motion, next, rate, keepsPush);
		if (before != rate) store.Set(body, motion);
		if (rate == 1.0f)
			store.Remove<BodyRate>(body);
		else
			store.Set(body, next);
	}

	Motion OwnMotionOf(const ecs::Store &store, ecs::Entity body) {
		const Motion *motion = store.Get<Motion>(body);
		const BodyRate *row = store.Get<BodyRate>(body);
		const Motion seen = motion == nullptr ? Motion{} : *motion;
		if (row == nullptr) return seen;
		if (row->Held()) return {row->HeldLinear, row->HeldAngular};
		return {seen.Linear / row->Rate, seen.Angular / row->Rate};
	}

	bool PushHeld(ecs::Store &store, ecs::Entity body, const Vector3 &linear, const Vector3 &angular) {
		const BodyRate *row = store.Get<BodyRate>(body);
		if (row == nullptr || !row->Held()) return false;
		BodyRate next = *row;
		// One that was faster when time stopped may stay as fast.
		const float most = std::max(MAXIMUM_KEPT_SPEED, next.HeldLinear.Magnitude());
		const float spun = std::max(MAXIMUM_KEPT_SPEED, next.HeldAngular.Magnitude());
		next.HeldLinear = AtMost(next.HeldLinear + linear, most);
		next.HeldAngular = AtMost(next.HeldAngular + angular, spun);
		store.Set(body, next);
		return true;
	}

	void RegisterBodyRateComponent() {
		ecs::Components::Register<BodyRate>("scene.BodyRate");
		constexpr ecs::ComponentDoc DOCS[] = {
			{"scene.BodyRate",
			 "On an awake body whose time does not run as the world's: how fast it runs this tick, and "
			 "while it stands still the speed it goes on with. Made by physics from the `TimeVolume`s and "
			 "`LocalTime`s."},
		};
		ecs::Components::Document(DOCS);
	}
}
