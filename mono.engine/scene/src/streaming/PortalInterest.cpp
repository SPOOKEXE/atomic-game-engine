#include <engine/ecs/Store.hpp>
#include <engine/scene/portals/PortalTransform.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <utility>

namespace engine::scene {

	namespace {
		using world::CellNeed;
		using world::CellPriority;
		using world::InterestKind;
		using world::InterestSource;

		// One way through a pair.
		struct Passage {
			core::CFrame Near;
			core::CFrame Far;
			ecs::Entity Exit;
			float Reach = 0.0f;
		};

		// One mouth somebody can see, waiting to be followed.
		struct Sight {
			bool Open = false;
			// Whether it is in the view and not just in range.
			bool Seen = false;
			float Range = 0.0f;
			float Leave = 0.0f;
			float Near = 0.0f;
			float Cover = 0.0f;
			uint32_t Depth = 0;
			core::Vector3 Forward;
		};

		constexpr size_t MAXIMUM_PASSAGES = MAX_SCENE_WORMHOLES * 2;

		std::vector<Passage> PassagesOf(const ecs::Store &store) {
			std::array<WormholeState, MAX_SCENE_WORMHOLES> pairs;
			const size_t count = ResolveWormholes(store, pairs);
			std::vector<Passage> out;
			for (const WormholeState &pair : std::span(pairs).first(count)) {
				if (pair.RemoteSide != WORMHOLE_LOCAL_PAIR) continue;
				out.push_back({pair.FrameA, pair.FrameB, ecs::Entity{pair.EntityB}, pair.LensRadius});
				out.push_back({pair.FrameB, pair.FrameA, ecs::Entity{pair.EntityA}, pair.LensRadius});
			}
			return out;
		}

		// Whether a sphere is at least partly inside a view cone.
		bool SphereInCone(
			const core::Vector3 &offset, float reach, const core::Vector3 &forward, float coneCosine
		) {
			const float distance = offset.Magnitude();
			if (coneCosine <= -1.0f || distance <= reach) return true;
			const float angle = std::acos(std::clamp(offset.Dot(forward) / distance, -1.0f, 1.0f));
			return angle <= std::acos(std::clamp(coneCosine, -1.0f, 1.0f)) + std::asin(reach / distance);
		}

		// Looks from one place at every mouth, and keeps the widest look at each.
		void Look(
			std::span<const Passage> passages,
			std::array<Sight, MAXIMUM_PASSAGES> &sights,
			const std::array<bool, MAXIMUM_PASSAGES> &followed,
			const core::Vector3 &eye,
			const core::Vector3 &forward,
			float coneCosine,
			const Sight &from,
			PortalClosure &closure
		) {
			for (size_t index = 0; index < passages.size(); index++) {
				const Passage &passage = passages[index];
				const core::Vector3 offset = passage.Near.Position - eye;
				const float distance = offset.Magnitude();
				const float walk = std::max(0.0f, distance - passage.Reach);
				if (walk >= from.Range) continue;
				const float share = distance <= passage.Reach ? 1.0f : passage.Reach / distance;
				Sight sight;
				sight.Cover = from.Cover * share * share;
				if (sight.Cover < PORTAL_INTEREST_COVER) {
					closure.Hidden++;
					continue;
				}
				if (followed[index]) {
					closure.Cycles++;
					continue;
				}
				sight.Open = true;
				sight.Seen = from.Seen && SphereInCone(offset, passage.Reach, forward, coneCosine);
				sight.Range = from.Range - walk;
				sight.Leave = std::max(sight.Range, from.Leave - walk);
				sight.Near = std::max(0.0f, from.Near - walk);
				sight.Depth = from.Depth + 1;
				// An eye inside the lens looks through the throat the way it faces.
				const core::Vector3 towards =
					distance <= passage.Reach ? forward : offset * (1.0f / distance);
				const PortalTransform through{.Frame = passage.Far * passage.Near.Inverse(), .Origin = {}};
				sight.Forward = through.Rotate(towards);
				Sight &held = sights[index];
				if (!held.Open || std::pair(sight.Seen, sight.Range) > std::pair(held.Seen, held.Range))
					held = sight;
			}
		}
	}

	void AppendPortalInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		size_t first,
		std::vector<InterestSource> &sources,
		PortalClosure *report
	) {
		const size_t last = sources.size();
		if (first >= last) return;
		const std::vector<Passage> passages = PassagesOf(store);
		if (passages.empty()) return;

		PortalClosure closure;
		for (size_t at = first; at < last; at++) {
			const InterestSource root = sources[at];
			const bool body = root.Kind == InterestKind::Character;
			if (!body && root.Kind != InterestKind::Camera && root.Kind != InterestKind::StudioPreview)
				continue;

			if (body) {
				const float approach =
					std::max(root.NearRange, root.Velocity.Magnitude() * root.HorizonSeconds);
				for (const Passage &passage : passages) {
					const float walk = (passage.Near.Position - root.Position).Magnitude() - passage.Reach;
					if (!(walk <= approach)) continue;
					InterestSource arrival;
					arrival.Name = store.InstanceNameOf(passage.Exit);
					arrival.Kind = InterestKind::Portal;
					arrival.Needs = CellNeed::Replication | CellNeed::Collision | CellNeed::Presentation;
					arrival.Class = CellPriority::Gameplay;
					arrival.Position = passage.Far.Position;
					arrival.EnterRange = std::max(settings.NearRange, passage.Reach + PORTAL_ARRIVAL_MARGIN);
					arrival.LeaveRange = arrival.EnterRange * 1.25f;
					arrival.ExpiryTick = root.ExpiryTick;
					sources.push_back(arrival);
					closure.Arrivals++;
				}
			}

			// The mouth with the most range left is followed first, so the first
			// time a mouth is followed is the furthest anybody sees behind it.
			std::array<Sight, MAXIMUM_PASSAGES> sights;
			std::array<bool, MAXIMUM_PASSAGES> followed{};
			const Sight eye{
				.Open = true,
				.Seen = true,
				.Range = root.EnterRange,
				.Leave = std::max(root.EnterRange, root.LeaveRange),
				.Near = root.NearRange,
				.Cover = 1.0f,
				.Depth = 0,
				.Forward = root.Forward,
			};
			Look(passages, sights, followed, root.Position, root.Forward, root.ConeCosine, eye, closure);
			for (size_t views = 0;; views++) {
				size_t best = passages.size();
				for (size_t index = 0; index < passages.size(); index++) {
					if (!sights[index].Open) continue;
					if (best == passages.size() || std::pair(sights[index].Seen, sights[index].Range) >
													   std::pair(sights[best].Seen, sights[best].Range))
						best = index;
				}
				if (best == passages.size()) break;
				if (views == PORTAL_INTEREST_VIEWS) {
					for (const Sight &left : sights)
						closure.Clipped += left.Open ? 1 : 0;
					break;
				}
				const Passage &passage = passages[best];
				const Sight sight = sights[best];
				sights[best].Open = false;
				followed[best] = true;
				// Back through the mouth it came out of is where it has been.
				followed[best ^ 1] = true;
				sights[best ^ 1].Open = false;

				InterestSource view;
				view.Name = store.InstanceNameOf(passage.Exit);
				view.Kind = InterestKind::Portal;
				view.Needs = body ? CellNeed::Replication | CellNeed::Presentation : CellNeed::Presentation;
				view.Class = sight.Seen && root.Class != CellPriority::Speculative
								 ? CellPriority::PortalView
								 : CellPriority::Speculative;
				view.Position = passage.Far.Position;
				view.NearRange = sight.Near;
				view.EnterRange = sight.Range;
				view.LeaveRange = sight.Leave;
				if (root.ConeCosine > -1.0f) {
					// The lens bends light widely, so all of the half space in
					// front of the mouth is in view.
					view.Forward = sight.Forward;
					view.ConeCosine = 0.0f;
				}
				view.ExpiryTick = root.ExpiryTick;
				sources.push_back(view);
				closure.Views++;
				closure.Deepest = std::max(closure.Deepest, sight.Depth);
				if (sight.Depth < PORTAL_INTEREST_DEPTH)
					Look(
						passages,
						sights,
						followed,
						view.Position,
						sight.Forward,
						view.ConeCosine,
						sight,
						closure
					);
			}
		}
		if (report == nullptr) return;
		report->Views += closure.Views;
		report->Arrivals += closure.Arrivals;
		report->Deepest = std::max(report->Deepest, closure.Deepest);
		report->Cycles += closure.Cycles;
		report->Hidden += closure.Hidden;
		report->Clipped += closure.Clipped;
	}

	void AppendWindowInterest(
		const ecs::Store &store,
		const StreamingSettings &settings,
		std::vector<InterestSource> &out,
		PortalClosure *closure
	) {
		std::vector<WormholeRoute> routes;
		GatherWormholeRoutes(store, routes);
		const size_t first = out.size();
		for (const WormholeRoute &route : routes) {
			InterestSource window;
			window.Name = store.InstanceNameOf(route.Mouth);
			window.Kind = InterestKind::Camera;
			window.Needs = CellNeed::Replication | CellNeed::Presentation;
			window.Class = CellPriority::PortalView;
			window.Position = route.MouthFrame.Position;
			window.NearRange = settings.NearRange;
			window.EnterRange = settings.StreamingRange;
			window.LeaveRange = settings.LeaveRange;
			out.push_back(window);
		}
		const size_t last = out.size();
		AppendPortalInterest(store, settings, first, out, closure);
		for (size_t index = first; index < last; index++)
			out[index].Kind = InterestKind::Portal;
	}

	bool IsRegionLoaded(const ecs::Store &store, const core::Vector3 &at, float reach, ecs::Entity player) {
		const StreamingSettings settings = StreamingSettingsOf(store);
		if (!settings.Enabled) return true;
		const StreamingRegions regions = StreamingRegionsOf(store);
		if (const auto owner = regions.Space.OwnerOf(at))
			if (const StreamingRegions::Row *region = regions.Of(*owner);
				region != nullptr && !IsRegionOpen(store, *region, player))
				return false;
		const core::Vector3 margin{reach, reach, reach};
		const auto span = regions.Space.Grid().SpanOf({at - margin, at + margin});
		// Somewhere no cell can be has nothing to wait for.
		if (!span) return true;
		bool loaded = true;
		const auto *activities = store.Resource<CellActivities>();
		store.EachChild(WorldStreamingServiceOf(store), [&](ecs::Entity row) {
			if (!loaded) return;
			const auto *cell = store.Get<StreamingCellDeclaration>(row);
			const auto *state = store.Get<CellResidency>(row);
			const CellActivity *activity =
				activities == nullptr || cell == nullptr ? nullptr : activities->Find(cell->Coordinate);
			const bool stored = activity != nullptr && activity->Ring == CellRing::Stored;
			if (cell == nullptr || (state == nullptr && !stored)) return;
			if (cell->Policy == world::CellPolicy::PresentationOnly) return;
			const bool reaches = cell->Reach.Contains(cell->Coordinate);
			const world::CellSpan touched =
				reaches ? cell->Reach : world::CellSpan{cell->Coordinate, cell->Coordinate};
			const bool here = touched.Minimum.X <= span->Maximum.X && touched.Maximum.X >= span->Minimum.X &&
							  touched.Minimum.Y <= span->Maximum.Y && touched.Maximum.Y >= span->Minimum.Y &&
							  touched.Minimum.Z <= span->Maximum.Z && touched.Maximum.Z >= span->Minimum.Z;
			if (!here) return;
			loaded = !stored && (state == nullptr || state->Life.State == world::CellState::Active ||
								 state->Life.State == world::CellState::Cooling);
		});
		return loaded;
	}
}
