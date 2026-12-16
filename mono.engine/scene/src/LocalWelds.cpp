#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/LocalWelds.hpp>
#include <engine/scene/characters/Characters.hpp>

#include <cstring>
#include <vector>

namespace engine::scene {
	namespace {
		using core::CFrame;
		using ecs::Entity;

		bool Joins(const ecs::Store &store, Entity part0, Entity part1) {
			return part0 != part1 && store.Has<Transform>(part0) && store.Has<Transform>(part1);
		}

		// Whether something other than a weld decides where a part is.
		bool Placed(const ecs::Store &store, Entity part) {
			return !ecs::Store::IsPredicted(part) || !store.Has<Simulated>(part) ||
				   store.Has<CharacterLimb>(part) || store.Has<CharacterRoot>(part);
		}

		// One direction of a weld: where `To` sits in `From`'s frame.
		struct Link {
			Entity To;
			CFrame Frame;
		};
	}

	size_t HoldLocalWelds(ecs::Store &store) {
		auto *held = store.ResourceMutable<LocalWeldOffsets>();
		if (held != nullptr) {
			std::erase_if(held->Rows, [&](const auto &entry) {
				const auto *weld =
					store.Alive(entry.first) ? store.Get<WeldConstraint>(entry.first) : nullptr;
				return weld == nullptr || !weld->Enabled || weld->Part0 != entry.second.Part0 ||
					   weld->Part1 != entry.second.Part1;
			});
		}
		store.Query<const WeldConstraint>().Each([&](Entity row, const WeldConstraint &weld) {
			if (!ecs::Store::IsPredicted(row) || !weld.Enabled || !Joins(store, weld.Part0, weld.Part1))
				return;
			if (held == nullptr) {
				store.SetResource(LocalWeldOffsets{});
				held = store.ResourceMutable<LocalWeldOffsets>();
			}
			if (held->Rows.contains(row)) return;
			held->Rows[row] = {
				weld.Part0,
				weld.Part1,
				store.Get<Transform>(weld.Part0)->Frame.Inverse() * store.Get<Transform>(weld.Part1)->Frame,
			};
		});
		return held == nullptr ? 0 : held->Rows.size();
	}

	size_t FollowLocalWelds(ecs::Store &store) {
		// A weld made while the frame was being drawn, by a RenderStepped handler.
		(void)HoldLocalWelds(store);

		std::unordered_map<Entity, std::vector<Link>> links;
		std::vector<Entity> placed;
		const auto join = [&](Entity part0, Entity part1, const CFrame &frame) {
			links[part0].push_back({part1, frame});
			links[part1].push_back({part0, frame.Inverse()});
		};
		if (const auto *held = store.Resource<LocalWeldOffsets>()) {
			for (const auto &[row, weld] : held->Rows)
				if (Joins(store, weld.Part0, weld.Part1)) join(weld.Part0, weld.Part1, weld.Frame);
		}
		store.Query<const JointInstance>().Each([&](Entity row, const JointInstance &weld) {
			if (ecs::Store::IsPredicted(row) && weld.Enabled && Joins(store, weld.Part0, weld.Part1))
				join(weld.Part0, weld.Part1, weld.C0 * weld.C1.Inverse());
		});
		for (const auto &entry : links)
			if (Placed(store, entry.first)) placed.push_back(entry.first);

		size_t moved = 0;
		// Outward from the placed parts. A part is reached once, so a loop of
		// welds ends.
		for (size_t index = 0; index < placed.size(); index++) {
			const auto around = links.extract(placed[index]);
			if (around.empty()) continue;
			const CFrame from = store.Get<Transform>(placed[index])->Frame;
			for (const Link &link : around.mapped()) {
				if (!links.contains(link.To) || Placed(store, link.To)) continue;
				const CFrame frame = from * link.Frame;
				if (std::memcmp(&store.Get<Transform>(link.To)->Frame, &frame, sizeof(frame)) != 0) {
					store.GetMutable<Transform>(link.To)->Frame = frame;
					moved++;
				}
				placed.push_back(link.To);
			}
		}
		return moved;
	}

	void RegisterLocalWeldSystems(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("follow-local-welds", ecs::Phase::PreRender)) return;
		scheduler.Add("hold-local-welds", ecs::Phase::Animation, [](ecs::Store &store) {
			(void)HoldLocalWelds(store);
		});
		scheduler.Add(
			"follow-local-welds",
			ecs::Phase::PreRender,
			[](ecs::Store &store) { (void)FollowLocalWelds(store); },
			ecs::SystemOrder{{}, {}, {"resolve-attachments"}, {"pose-characters"}}
		);
	}
}
