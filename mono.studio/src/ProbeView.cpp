#include "ProbeView.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <algorithm>

namespace studio {
	using engine::core::CFrame;
	using engine::core::Color3;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::render::AdornmentLine;

	namespace {
		constexpr Color3 LIGHT{1.0f, 0.85f, 0.35f}, REFLECTION{0.45f, 0.8f, 1.0f};

		// The twelve edges of a box, hidden by what stands before them.
		void AddBox(
			Entity source,
			const CFrame &frame,
			const Vector3 &size,
			const Color3 &colour,
			std::vector<AdornmentLine> &lines
		) {
			const auto corner = [&](int index) {
				return frame.PointToWorldSpace(
					{(index & 1 ? 0.5f : -0.5f) * size.X,
					 (index & 2 ? 0.5f : -0.5f) * size.Y,
					 (index & 4 ? 0.5f : -0.5f) * size.Z}
				);
			};
			for (int from = 0; from < 8; ++from)
				for (const int side : {1, 2, 4}) {
					if (from & side) continue;
					AdornmentLine line;
					line.Source = source;
					line.From = corner(from);
					line.To = corner(from | side);
					line.Colour = colour;
					line.Thickness = 0.02f;
					line.AlwaysOnTop = false;
					lines.push_back(line);
				}
		}
	}

	void ProbeView::Build(
		const engine::ecs::Store &store,
		bool all,
		std::span<const Entity> selected,
		std::vector<AdornmentLine> &lines
	) {
		Lights.clear();
		Reflections.clear();
		const auto add = [&](Entity entity) {
			const auto *place = store.Get<engine::scene::Transform>(entity);
			if (place == nullptr) return;
			if (const auto *probes = store.Get<engine::scene::LightProbes>(entity)) {
				Lights.push_back(engine::scene::LightProbeStateOf(place->Frame, *probes));
				AddBox(entity, place->Frame, probes->Size, LIGHT, lines);
			}
			if (const auto *probe = store.Get<engine::scene::ReflectionProbe>(entity)) {
				Reflections.push_back(engine::scene::ReflectionProbeStateOf(place->Frame, *probe));
				AddBox(entity, place->Frame, probe->Size, REFLECTION, lines);
			}
		};
		if (!all) {
			for (const Entity entity : selected)
				if (store.Alive(entity)) add(entity);
			return;
		}
		std::vector<Entity> found;
		auto &world = const_cast<engine::ecs::Store &>(store);
		world.Query<const engine::scene::LightProbes>().Without<engine::scene::OutsideWorld>().Each(
			[&](Entity entity, const engine::scene::LightProbes &) { found.push_back(entity); }
		);
		world.Query<const engine::scene::ReflectionProbe>().Without<engine::scene::OutsideWorld>().Each(
			[&](Entity entity, const engine::scene::ReflectionProbe &) { found.push_back(entity); }
		);
		std::ranges::sort(found, {}, &Entity::Id);
		for (const Entity entity : found)
			add(entity);
	}
}
