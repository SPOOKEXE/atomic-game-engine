#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/OwnedState.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine::physics {

	namespace {
		using core::Vector3;
		using ecs::Entity;

		// The longest silence a claim's velocity change is allowed for, in seconds.
		constexpr float LONGEST_SILENCE = 0.5f;

		// How far from unit length a sent rotation may be.
		constexpr float ROTATION_SLACK = 0.01f;

		bool Finite(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		template <class Row> bool Same(const Row &a, const Row &b) {
			return std::memcmp(&a, &b, sizeof(Row)) == 0;
		}

		// Vehicles driven by a player other than the one who owns the chassis.
		std::vector<Entity> MisheldChassis(ecs::Store &store) {
			std::vector<Entity> found;
			store.Each<const scene::VehicleController, const scene::VehicleIntent>(
				[&](Entity, const scene::VehicleController &vehicle, const scene::VehicleIntent &intent) {
					const Entity owner = scene::NetworkOwnerOf(store, vehicle.Chassis);
					if (owner != ecs::NULL_ENTITY && intent.Kind == scene::DriverKind::Player &&
						intent.Holder != owner)
						found.push_back(vehicle.Chassis);
				}
			);
			return found;
		}
	}

	size_t OwnedStateGuard::Begin(ecs::Store &store) {
		const std::vector<Entity> misheld = MisheldChassis(store);
		for (const Entity chassis : misheld)
			(void)scene::SetNetworkOwner(store, chassis, ecs::NULL_ENTITY);

		Assemblies.clear();
		Before.clear();
		for (scene::OwnedAssembly &owned : scene::OwnedAssemblies(store)) {
			const size_t first = Before.size();
			for (const Entity part : owned.Parts) {
				Held held{part, {}, {}, false};
				if (const auto *placed = store.Get<scene::Transform>(part)) held.Placed = *placed;
				if (const auto *moving = store.Get<scene::Motion>(part)) {
					held.Moving = *moving;
					held.Moves = true;
				}
				Before.push_back(held);
			}
			Assemblies.push_back({std::move(owned), first});
		}

		// An assembly that changed hands starts over.
		std::erase_if(Records, [&](const Record &record) {
			return std::none_of(Assemblies.begin(), Assemblies.end(), [&](const Assembly &assembly) {
				return assembly.Owned.Parts.front() == record.Lead && assembly.Owned.Player == record.Player;
			});
		});
		return misheld.size();
	}

	float OwnedStateGuard::Judge(
		const ecs::Store &store, const Assembly &assembly, float seconds, float slack
	) const {
		constexpr float REFUSED = -1.0f;
		float moved = 0.0f;
		const auto &parts = assembly.Owned.Parts;
		for (size_t at = 0; at < parts.size(); at++) {
			const Held &held = Before[assembly.First + at];
			const auto *placed = store.Get<scene::Transform>(parts[at]);
			if (placed == nullptr || !Finite(placed->Frame.Position)) return REFUSED;
			const glm::quat turn = placed->Frame.Rotation();
			const float length = turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w;
			if (!(std::abs(length - 1.0f) <= ROTATION_SLACK)) return REFUSED;
			moved = std::max(moved, (placed->Frame.Position - held.Placed.Frame.Position).Magnitude());
			if (moved > slack) return REFUSED;
			const auto *moving = store.Get<scene::Motion>(parts[at]);
			if (moving == nullptr) continue;
			if (!Finite(moving->Linear) || !Finite(moving->Angular) ||
				moving->Linear.Magnitude() > Limits.Speed || moving->Angular.Magnitude() > Limits.Spin ||
				(moving->Linear - held.Moving.Linear).Magnitude() > Limits.Acceleration * seconds)
				return REFUSED;
		}
		const auto before = [&](Entity part) {
			const auto at = std::lower_bound(parts.begin(), parts.end(), part, [](Entity one, Entity wanted) {
				return one.Id < wanted.Id;
			});
			return Before[assembly.First + static_cast<size_t>(at - parts.begin())].Placed.Frame.Position;
		};
		for (const auto &[a, b] : assembly.Owned.Links) {
			const float now = (store.Get<scene::Transform>(a)->Frame.Position -
							   store.Get<scene::Transform>(b)->Frame.Position)
								  .Magnitude();
			if (std::abs(now - (before(a) - before(b)).Magnitude()) > Limits.Stretch) return REFUSED;
		}
		return moved;
	}

	OwnedStateResult OwnedStateGuard::Check(ecs::Store &store) {
		OwnedStateResult result;
		const uint64_t tick = store.Time().Tick;
		for (const Assembly &assembly : Assemblies) {
			const auto &parts = assembly.Owned.Parts;
			bool claimed = false;
			for (size_t at = 0; at < parts.size() && !claimed; at++) {
				const Held &held = Before[assembly.First + at];
				const auto *placed = store.Get<scene::Transform>(parts[at]);
				const auto *moving = store.Get<scene::Motion>(parts[at]);
				claimed = placed == nullptr || !Same(*placed, held.Placed) ||
						  (moving != nullptr) != held.Moves ||
						  (moving != nullptr && !Same(*moving, held.Moving));
			}
			if (!claimed) continue;

			auto record = std::find_if(Records.begin(), Records.end(), [&](const Record &one) {
				return one.Lead == parts.front();
			});
			if (record == Records.end())
				record = Records.insert(
					Records.end(),
					{parts.front(),
					 assembly.Owned.Player,
					 tick == 0 ? 0 : tick - 1,
					 tick,
					 0,
					 Limits.Divergence}
				);
			const uint64_t silent = std::max<uint64_t>(tick - std::min(record->ClaimedTick, tick), 1);
			const float seconds = std::min(static_cast<float>(silent) * store.Time().Delta, LONGEST_SILENCE);
			record->ClaimedTick = tick;
			record->Slack = std::min(
				record->Slack + static_cast<float>(silent) * store.Time().Delta * Limits.DivergenceRate,
				Limits.Divergence
			);

			if (const float moved = Judge(store, assembly, seconds, record->Slack); moved >= 0.0f) {
				record->Slack -= moved;
				result.Accepted++;
				for (const Entity part : parts)
					if (Sleeping(store, part)) (void)SetSleeping(store, part, false);
				continue;
			}
			for (size_t at = 0; at < parts.size(); at++) {
				const Held &held = Before[assembly.First + at];
				store.Set(parts[at], held.Placed);
				if (held.Moves)
					store.Set(parts[at], held.Moving);
				else if (store.Has<scene::Motion>(parts[at]))
					store.Remove<scene::Motion>(parts[at]);
			}
			result.Corrected++;

			const uint64_t forgiven =
				(tick - std::min(record->StruckTick, tick)) / std::max<uint64_t>(Limits.ForgiveTicks, 1);
			record->Strikes -= static_cast<uint32_t>(std::min<uint64_t>(forgiven, record->Strikes));
			record->StruckTick = tick;
			if (++record->Strikes < Limits.Strikes) continue;
			(void)scene::SetNetworkOwner(store, parts.front(), ecs::NULL_ENTITY);
			Records.erase(record);
			result.Revoked++;
		}
		Assemblies.clear();
		Before.clear();
		return result;
	}
}
