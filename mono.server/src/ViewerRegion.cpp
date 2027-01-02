#include "ViewerRegion.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/portals/WormholeRider.hpp>

#include <algorithm>
#include <cmath>

using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace server {
	bool ViewerRegion::IsNear(const Store &store, Entity part) const {
		const auto &frame = store.Get<engine::scene::Transform>(part)->Frame;
		const Vector3 half = store.Get<engine::scene::Bounds>(part)->HalfExtent;
		const bool sent = Surveyed && !std::ranges::binary_search(Far, part.Id);
		const float range = sent ? KEPT_RANGE : RANGE;
		return std::ranges::any_of(Mouths, [&](const Vector3 &mouth) {
			const Vector3 local = frame.PointToObjectSpace(mouth);
			const Vector3 past{
				std::max(std::abs(local.X) - half.X, 0.0f),
				std::max(std::abs(local.Y) - half.Y, 0.0f),
				std::max(std::abs(local.Z) - half.Z, 0.0f)
			};
			return past.Magnitude() <= range;
		});
	}

	// The whole of a far instance is listed in `Found`, and nothing of one that is
	// nowhere: that goes with what holds it.
	ViewerRegion::Place ViewerRegion::Visit(const Store &store, Entity instance) {
		using namespace engine::scene;
		// A pair of mouths is one thing in two places.
		if (store.Has<Wormhole>(instance)) return Place::Near;
		const size_t first = Found.size();
		Place place = Place::Nowhere;
		if (store.Has<Transform>(instance) && store.Has<Bounds>(instance))
			place = IsNear(store, instance) ? Place::Near : Place::Far;
		std::vector<Entity> nowhere;
		store.EachChild(instance, [&](Entity child) {
			const Place below = Visit(store, child);
			if (below == Place::Nowhere)
				nowhere.push_back(child);
			else if (place != Place::Near)
				place = below;
		});
		if (place == Place::Near && store.Has<Character>(instance)) Found.resize(first);
		if (place == Place::Far) {
			Found.push_back(instance.Id);
			for (const Entity child : nowhere) {
				Found.push_back(child.Id);
				store.EachDescendant(child, [&](Entity under) { Found.push_back(under.Id); });
			}
		}
		return place;
	}

	void ViewerRegion::Survey(const Store &store) {
		ENGINE_PROFILE_CAT("Server::SurveyViewers", engine::core::ProfileCategory::Network);
		std::vector<engine::scene::WormholeRoute> routes;
		engine::scene::GatherWormholeRoutes(store, routes);
		Mouths.clear();
		for (const auto &route : routes)
			Mouths.push_back(route.MouthFrame.Position);
		if (!Mouths.empty()) ENGINE_DELTA("server.viewers.survey");
		Found.clear();
		const Entity workspace = engine::scene::WorkspaceOf(store);
		if (!Mouths.empty() && workspace != engine::ecs::NULL_ENTITY)
			store.EachChild(workspace, [&](Entity child) { (void)Visit(store, child); });
		std::ranges::sort(Found);
		Far.swap(Found);
		Surveyed = !Mouths.empty();
		engine::core::Metrics::SetGauge("server.viewers.far", static_cast<double>(Far.size()));
	}

	void ViewerRegion::Narrow(std::span<const Entity> candidates, std::span<uint8_t> accepted) const {
		auto far = Far.begin();
		for (size_t index = 0; index < candidates.size() && far != Far.end(); index++) {
			const uint64_t id = candidates[index].Id;
			if (*far < id) far = std::lower_bound(far, Far.end(), id);
			if (far != Far.end() && *far == id) accepted[index] = 0;
		}
	}
}
