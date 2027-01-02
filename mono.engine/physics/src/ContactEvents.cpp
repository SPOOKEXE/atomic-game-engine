#include "ContactEvents.hpp"

#include "ContactResponseInternal.hpp"
#include "ImpulseCacheCursor.hpp"
#include "PairFilterInternal.hpp"
#include "RigidSolverState.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/ContactReport.hpp>
#include <engine/physics/Contacts.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/ContactReporting.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <utility>
#include <vector>

namespace engine::physics {

	namespace {
		// Manifolds per worker: two component reads each, and a short merge.
		constexpr size_t EVENT_GRAIN = 2048;

		// What became of a pair that touched last step and has no manifold now.
		enum class Parting : uint8_t {
			// Nothing tested it, and nothing says it stopped.
			Together,
			// It was tested and does not touch.
			Apart,
			// It may not meet any more, so a sleeper in it has lost its support.
			Broken,
		};

		// **A body that falls asleep leaves the dynamic index**, and two
		// anchored colliders are never a pair - so the tick a resting box
		// sleeps, the contact holding it up disappears from the broad phase.
		// Reporting that as `Ended` would tell a listener the box left the
		// floor, which is the one thing it definitely did not do. The same goes
		// for a body this step woke, which joins the index on the next one, and
		// for one the work budget parked.
		//
		// `recheck` also asks whether the two may still meet: after the static
		// set was rebuilt either may have left the world or changed its filter,
		// and an exclusion may name them now.
		Parting PartingOf(
			const ecs::Store &store, const PhysicsScope &scope, const CandidatePair &pair, bool recheck
		) {
			const PhysicsWorld &world = *scope.World;
			if (!store.Alive(pair.A) || !store.Alive(pair.B)) return Parting::Broken;
			const bool movesA = store.Has<scene::Motion>(pair.A);
			const bool movesB = store.Has<scene::Motion>(pair.B);
			const auto untested = [&](ecs::Entity entity, bool moves) {
				return !moves || PhysicsBodyParked(scope.Budget, entity) ||
					   PipelineInternals::StaticSlots(world).Contains(entity.Id);
			};
			if (!untested(pair.A, movesA) || !untested(pair.B, movesB)) return Parting::Apart;
			if (!movesA && !movesB && !world.Sleeping(pair.A) && !world.Sleeping(pair.B))
				return Parting::Apart;
			if (!recheck) return Parting::Together;
			const auto *a = store.Get<scene::Collider>(pair.A);
			const auto *b = store.Get<scene::Collider>(pair.B);
			const bool meets = a != nullptr && b != nullptr && InScope(store, pair.A, scope) &&
							   InScope(store, pair.B, scope) &&
							   PairMeets(
								   world,
								   ColliderRecord{pair.A, a->Layer, a->Mask},
								   ColliderRecord{pair.B, b->Layer, b->Mask}
							   );
			return meets ? Parting::Together : Parting::Broken;
		}

		// Wakes the sleepers among `bodies`, each once and in id order.
		void WakeAll(ecs::Store &store, const PhysicsWorld &world, std::vector<ecs::Entity> &bodies) {
			if (bodies.empty()) return;
			// Nearly all of them are awake in a scene that moves, and need no order.
			const SleepGroups &sleep = PipelineInternals::Solver(world).Sleep;
			size_t kept = 0;
			for (const ecs::Entity body : bodies) {
				const ecs::Entity owner = PipelineInternals::RestingOwner(world, body);
				if (sleep.Sleeper(owner) != nullptr) bodies[kept++] = owner;
			}
			bodies.resize(kept);
			std::sort(bodies.begin(), bodies.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
			bodies.erase(std::unique(bodies.begin(), bodies.end()), bodies.end());
			for (const ecs::Entity body : bodies)
				if (store.Alive(body) && world.Sleeping(body)) SetSleeping(store, body, false);
		}

		// What the two parts of a pair asked to hear, joined.
		struct Wants {
			bool Began = true;
			bool Ended = true;
			bool Persisted = false;
			// The lower of the two thresholds, or zero for none.
			float Impulse = 0.0f;
		};

		Wants WantsOf(const ecs::Store &store, const CandidatePair &pair) {
			Wants wants;
			for (const ecs::Entity part : {pair.A, pair.B}) {
				if (!store.Alive(part)) continue;
				const auto *asked = store.Get<scene::ContactReporting>(part);
				if (asked == nullptr) continue;
				wants.Began = wants.Began && asked->Began;
				wants.Ended = wants.Ended && asked->Ended;
				wants.Persisted = wants.Persisted || asked->Persisted;
				if (asked->ImpulseThreshold > 0.0f)
					wants.Impulse = wants.Impulse > 0.0f ? std::min(wants.Impulse, asked->ImpulseThreshold)
														 : asked->ImpulseThreshold;
			}
			return wants;
		}

		// Adds what the pair's impacts inside the step were. The first one's
		// place and speed stand for the touch, as the pair has bounced since.
		void AddSwept(ContactReport &report, const SweptContact &swept) {
			report.A = swept.A;
			report.B = swept.B;
			report.Point = swept.Point;
			report.Normal = swept.Normal;
			report.RelativeVelocity = swept.RelativeVelocity;
			report.MaterialA = swept.MaterialA;
			report.MaterialB = swept.MaterialB;
			report.NormalImpulse += swept.NormalImpulse;
			report.TangentImpulse += swept.TangentImpulse;
		}

		// Measures a pair from its run of manifolds and its impulses.
		ContactReport
		Measure(PhysicsWorld &world, size_t begin, size_t end, std::span<const ContactImpulse> impulses) {
			const std::span<const ContactManifold> manifolds = world.Manifolds();
			ContactReport report;
			if (begin == end) return report;
			report.A = manifolds[begin].A;
			report.B = manifolds[begin].B;
			report.Overlap = manifolds[begin].Trigger;
			float deepest = -1.0f;
			for (size_t at = begin; at < end; at++) {
				for (size_t index = 0; index < manifolds[at].PointCount; index++) {
					const ContactPoint &point = manifolds[at].Points[index];
					if (point.Penetration <= deepest) continue;
					deepest = point.Penetration;
					report.Point = point.Position;
					report.Feature = point.Feature;
					report.Normal = manifolds[at].Normal;
				}
			}
			const ContactSurfaceState &surfaces = PipelineInternals::SurfaceState(world);
			if (surfaces.ManifoldSides.size() == manifolds.size()) {
				const ContactSurfaceState::Sides sides = surfaces.ManifoldSides[begin];
				report.MaterialA = surfaces.Surfaces[sides.First].Material;
				report.MaterialB = surfaces.Surfaces[sides.Second].Material;
				const auto velocity = [&](uint32_t side) {
					const PlacedCollider &placed = PlacedOf(world, surfaces.Loaded[side]);
					return placed.LinearVelocity +
						   placed.AngularVelocity.Cross(report.Point - placed.Shape.Frame.Position);
				};
				report.RelativeVelocity = velocity(sides.Second) - velocity(sides.First);
			}
			if (report.Overlap) return report;
			// The tangents of a run share the first manifold's basis only when the
			// pair has one, so their sizes are added rather than their directions.
			for (const ContactImpulse &impulse : impulses) {
				report.NormalImpulse += impulse.Normal;
				report.TangentImpulse += std::sqrt(
					impulse.Tangent[0] * impulse.Tangent[0] + impulse.Tangent[1] * impulse.Tangent[1]
				);
			}
			return report;
		}
	}

	void ReleaseRestingTouches(ecs::Store &store, const PhysicsScope &scope) {
		if (!scope.Primary) return;
		PhysicsWorld &world = *scope.World;
		RestingTouches &rest = PipelineInternals::Solver(world).Rest;
		const std::vector<ecs::Entity> &disturbed = PipelineInternals::Disturbed(world);
		std::vector<CandidatePair> &last = PipelineInternals::TouchingLast(world);
		std::vector<ContactTouch> &touches = PipelineInternals::ReportState(world).Last;
		static const core::Name reader("physics.touches");
		const std::array subjects{
			ecs::Components::Of<scene::Transform>(),
			ecs::Components::Of<scene::Collider>(),
			ecs::Components::Of<scene::Motion>(),
			ecs::Components::Of<scene::OutsideWorld>(),
			ecs::Components::Of<scene::PhysicsRootMember>(),
		};
		static thread_local std::vector<ecs::Entity> changed;
		changed.clear();
		const bool all = !ecs::TakeMembership(store, reader, subjects, changed) || rest.ReleasedAll;
		const std::vector<ecs::Entity> &roused = PipelineInternals::Solver(world).Roused;
		static thread_local std::vector<uint32_t> slots;
		slots.clear();
		if (rest.Pairs.Size() != 0) {
			if (all) {
				for (uint32_t slot = 0; slot < rest.Pairs.Slots(); slot++)
					if (rest.Pairs.A(slot) != ecs::NULL_ENTITY) slots.push_back(slot);
			} else {
				for (const auto *parts :
					 {&std::as_const(changed), &disturbed, &std::as_const(rest.Released), &roused})
					for (const ecs::Entity part : *parts)
						rest.Pairs.Each(part, [](uint32_t slot) { slots.push_back(slot); });
			}
		}
		rest.Released.clear();
		rest.ReleasedAll = false;
		if (slots.empty()) return;
		const auto pairOf = [&rest](uint32_t slot) {
			return CandidatePair{rest.Pairs.A(slot), rest.Pairs.B(slot)};
		};
		std::sort(slots.begin(), slots.end(), [&](uint32_t a, uint32_t b) { return pairOf(a) < pairOf(b); });
		slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
		// Merged from the back, in place.
		size_t held = last.size(), added = slots.size();
		last.resize(held + added);
		touches.resize(held + added);
		while (added > 0) {
			const size_t to = held + added - 1;
			const CandidatePair pair = pairOf(slots[added - 1]);
			if (held > 0 && pair < last[held - 1]) {
				held--;
				last[to] = last[held];
				touches[to] = touches[held];
			} else {
				added--;
				last[to] = pair;
				touches[to] = rest.Touches[slots[added]];
			}
		}
		if (all) {
			rest.Pairs.Clear();
			rest.Touches.clear();
		} else {
			for (const uint32_t slot : slots)
				rest.Pairs.Erase(slot);
		}
	}

	void PublishContactEvents(ecs::Store &store, const PhysicsScope &scope) {
		ENGINE_PROFILE_CAT("physics.publish-events", core::ProfileCategory::Physics);
		PhysicsWorld &world = *scope.World;
		std::vector<ContactEvent> &events = PipelineInternals::Events(world);
		std::vector<CandidatePair> &last = PipelineInternals::TouchingLast(world);
		std::vector<CandidatePair> &now = PipelineInternals::TouchingNow(world);
		ContactReportState &stream = PipelineInternals::ReportState(world);
		stream.Last.resize(last.size());
		stream.BeginStep(store.Time().Tick);

		// `CanTouch` off on either side: the contact is still solved, and
		// nothing is reported for it.
		const auto touchDisabled = [&store](ecs::Entity entity) {
			const auto *collider = store.Get<scene::Collider>(entity);
			return collider != nullptr && collider->TouchDisabled;
		};
		std::vector<ecs::Entity> &disturbed = PipelineInternals::Disturbed(world);
		RestingTouches &rest = PipelineInternals::Solver(world).Rest;
		const bool masked = store.Query<const scene::ContactReporting>().Count() != 0;
		const std::span<const ContactManifold> manifolds = world.Manifolds();
		const std::span<const SweptContact> swept = world.SweptContacts();

		// The merge of this step's manifolds against last step's touching pairs,
		// both in pair order, in chunks of manifolds. A chunk starts its cursor
		// into `last` where the serial merge would stand at its first pair and
		// retires up to the next chunk's first pair, so concatenating the chunks
		// in order gives the serial answer. Chunk edges never split a run of
		// equal pairs.
		struct Pending {
			ContactReport Report;
			// The pair's place in `Chunk::Touches`, unless it ended.
			uint32_t Touch = 0;
		};
		struct Chunk {
			size_t Begin = 0;
			size_t End = 0;
			std::vector<ContactEvent> Events;
			std::vector<CandidatePair> Now;
			std::vector<ContactTouch> Touches;
			std::vector<Pending> Reports;
			// The pairs that came to rest, and what is kept about each.
			std::vector<CandidatePair> Still;
			std::vector<ContactTouch> StillTouches;
			// Bodies whose sleep this step's changes ended.
			std::vector<ecs::Entity> Waking;
			// Where its events and pairs go in the joined lists.
			size_t FirstEvent = 0;
			size_t FirstPair = 0;
		};
		static thread_local std::vector<Chunk> ownerChunks;
		std::vector<Chunk> &chunks = ownerChunks;
		const auto pairAt = [&](size_t at) { return CandidatePair{manifolds[at].A, manifolds[at].B}; };
		const size_t wanted = std::max<size_t>(1, manifolds.size() / EVENT_GRAIN);
		const size_t stride = (manifolds.size() + wanted - 1) / wanted;
		size_t chunkCount = 0;
		for (size_t begin = 0; chunkCount == 0 || begin < manifolds.size(); chunkCount++) {
			size_t end = std::min(manifolds.size(), begin + stride);
			while (end > begin && end < manifolds.size() && pairAt(end) == pairAt(end - 1))
				end++;
			if (chunks.size() <= chunkCount) chunks.emplace_back();
			chunks[chunkCount].Begin = begin;
			chunks[chunkCount].End = end;
			begin = end;
		}

		// A disturbed pair that may still meet keeps its touch and wakes, so
		// the next step's contact says whether it ended.
		const bool recheck = PipelineInternals::RecheckTouching(world);
		const auto wasDisturbed = [&disturbed](ecs::Entity entity) {
			return std::binary_search(
				disturbed.begin(), disturbed.end(), entity, [](ecs::Entity a, ecs::Entity b) {
					return a.Id < b.Id;
				}
			);
		};

		const auto merge = [&](Chunk &chunk, bool final) {
			chunk.Events.clear();
			chunk.Now.clear();
			chunk.Touches.clear();
			chunk.Reports.clear();
			chunk.Still.clear();
			chunk.StillTouches.clear();
			chunk.Waking.clear();
			ImpulseCacheCursor impulses{world.Impulses()};

			const auto end = [&](const CandidatePair &pair, const ContactTouch &touch) {
				if ((touch.Flags & (ContactTouch::UNREPORTED | ContactTouch::QUIET_END)) != 0) return;
				ContactReport report;
				report.A = pair.A;
				report.B = pair.B;
				report.Kind = ContactReportKind::Ended;
				report.Overlap = (touch.Flags & ContactTouch::OVERLAP) != 0;
				report.MaterialA = touch.MaterialA;
				report.MaterialB = touch.MaterialB;
				chunk.Reports.push_back(Pending{report});
			};

			size_t previous =
				chunk.Begin == 0 || chunk.Begin >= manifolds.size()
					? 0
					: static_cast<size_t>(
						  std::lower_bound(last.begin(), last.end(), pairAt(chunk.Begin)) - last.begin()
					  );
			const auto retire = [&](const CandidatePair *limit) {
				for (; previous < last.size() && (limit == nullptr || last[previous] < *limit); previous++) {
					const CandidatePair gone = last[previous];
					const bool touched = !disturbed.empty() && (wasDisturbed(gone.A) || wasDisturbed(gone.B));
					const bool still = !store.Has<scene::Motion>(gone.A) && !store.Has<scene::Motion>(gone.B);
					const Parting parting = PartingOf(store, scope, gone, recheck || touched || still);
					if (touched || parting == Parting::Broken) {
						chunk.Waking.push_back(gone.A);
						chunk.Waking.push_back(gone.B);
					}
					if (parting == Parting::Together && !touchDisabled(gone.A) && !touchDisabled(gone.B)) {
						const bool stands = still && scope.Primary;
						(stands ? chunk.Still : chunk.Now).push_back(gone);
						(stands ? chunk.StillTouches : chunk.Touches).push_back(stream.Last[previous]);
						if (still) continue;
						chunk.Events.push_back(ContactEvent{gone.A, gone.B, ContactPhase::Persisted});
						continue;
					}
					chunk.Events.push_back(ContactEvent{gone.A, gone.B, ContactPhase::Ended});
					end(gone, stream.Last[previous]);
				}
			};

			// One touching pair: its run of manifolds, empty for a pair that met
			// and parted inside the step, and what it did there.
			const auto touches = [&](const CandidatePair &pair,
									 size_t first,
									 size_t at,
									 const SweptContact *hit) {
				retire(&pair);
				const bool known = previous < last.size() && last[previous] == pair;
				ContactTouch touch = known ? stream.Last[previous] : ContactTouch{};
				if (known) previous++;
				if (!disturbed.empty() && (wasDisturbed(pair.A) || wasDisturbed(pair.B))) {
					chunk.Waking.push_back(pair.A);
					chunk.Waking.push_back(pair.B);
				}

				if (touchDisabled(pair.A) || touchDisabled(pair.B)) {
					// A pair that was touching when its touch was switched off
					// ends, so no listener is left waiting on it.
					if (known) {
						chunk.Events.push_back(ContactEvent{pair.A, pair.B, ContactPhase::Ended});
						end(pair, touch);
					}
					return;
				}
				chunk.Events.push_back(
					ContactEvent{pair.A, pair.B, known ? ContactPhase::Persisted : ContactPhase::Began}
				);

				// A solid pair that became an overlap, or the other way round,
				// ends as one and begins as the other.
				const bool overlap = first < at && manifolds[first].Trigger;
				const bool changed = known && overlap != ((touch.Flags & ContactTouch::OVERLAP) != 0);
				if (changed) end(pair, touch);
				const bool begins = !known || changed;
				if (begins) touch = ContactTouch{{}, {}, overlap ? ContactTouch::OVERLAP : uint8_t{0}};
				const Wants wants = masked ? WantsOf(store, pair) : Wants{};
				touch.Set(ContactTouch::QUIET_END, !wants.Ended);

				if (begins || wants.Persisted || wants.Impulse > 0.0f) {
					ContactReport report = Measure(world, first, at, impulses.Pair(pair.A, pair.B));
					if (hit != nullptr) AddSwept(report, *hit);
					touch.MaterialA = report.MaterialA;
					touch.MaterialB = report.MaterialB;
					const auto add = [&](ContactReportKind kind) {
						report.Kind = kind;
						chunk.Reports.push_back(Pending{report, static_cast<uint32_t>(chunk.Touches.size())});
					};
					if (begins && wants.Began) add(ContactReportKind::Began);
					if (!begins && wants.Persisted) add(ContactReportKind::Persisted);
					const bool struck = wants.Impulse > 0.0f && report.NormalImpulse >= wants.Impulse;
					if (struck && (touch.Flags & ContactTouch::STRUCK) == 0) add(ContactReportKind::Impact);
					touch.Set(ContactTouch::STRUCK, struck);
				}
				chunk.Now.push_back(pair);
				chunk.Touches.push_back(touch);
			};

			const SweptContact *hit = swept.data(), *const hitEnd = hit + swept.size();
			const auto hitPair = [&] { return CandidatePair{hit->A, hit->B}; };
			if (chunk.Begin != 0)
				hit = std::lower_bound(
					hit, hitEnd, pairAt(chunk.Begin), [](const SweptContact &a, const CandidatePair &b) {
						return CandidatePair{a.A, a.B} < b;
					}
				);
			const auto sweptOnly = [&](const CandidatePair *limit) {
				for (; hit != hitEnd && (limit == nullptr || hitPair() < *limit); hit++)
					touches(hitPair(), chunk.End, chunk.End, hit);
			};
			for (size_t at = chunk.Begin; at < chunk.End;) {
				// A pair that touches on several sides is still one touch.
				const CandidatePair pair = pairAt(at);
				const size_t first = at;
				while (at < chunk.End && pairAt(at) == pair)
					at++;
				sweptOnly(&pair);
				const bool struck = hit != hitEnd && hitPair() == pair;
				touches(pair, first, at, struck ? hit++ : nullptr);
			}
			if (final) {
				sweptOnly(nullptr);
				retire(nullptr);
			} else {
				const CandidatePair limit = pairAt(chunk.End);
				sweptOnly(&limit);
				retire(&limit);
			}
		};
		const auto eachChunk = [chunkCount](const auto &body) {
			parallel::Jobs::For(
				chunkCount,
				1,
				[&body](size_t begin, size_t end) {
					for (size_t index = begin; index < end; index++)
						body(index);
				},
				2
			);
		};
		eachChunk([&](size_t index) { merge(chunks[index], index + 1 == chunkCount); });

		// `events` is appended to, not rebuilt: NarrowPhase clears it, and a
		// Publish that runs without one keeps adding.
		std::vector<ecs::Entity> &waking = disturbed;
		size_t eventCount = events.size();
		size_t pairCount = 0;
		for (size_t index = 0; index < chunkCount; index++) {
			Chunk &chunk = chunks[index];
			chunk.FirstEvent = eventCount;
			chunk.FirstPair = pairCount;
			eventCount += chunk.Events.size();
			pairCount += chunk.Now.size();
			for (const Pending &pending : chunk.Reports)
				if (!stream.Admit(pending.Report) && pending.Report.Kind == ContactReportKind::Began)
					chunk.Touches[pending.Touch].Set(ContactTouch::UNREPORTED, true);
			for (size_t at = 0; at < chunk.Still.size(); at++)
				rest.Add(chunk.Still[at].A, chunk.Still[at].B, chunk.StillTouches[at]);
		}
		events.resize(eventCount);
		now.resize(pairCount);
		stream.Now.resize(pairCount);
		eachChunk([&](size_t index) {
			const Chunk &chunk = chunks[index];
			const auto event = static_cast<std::ptrdiff_t>(chunk.FirstEvent);
			const auto pair = static_cast<std::ptrdiff_t>(chunk.FirstPair);
			std::copy(chunk.Events.begin(), chunk.Events.end(), events.begin() + event);
			std::copy(chunk.Now.begin(), chunk.Now.end(), now.begin() + pair);
			std::copy(chunk.Touches.begin(), chunk.Touches.end(), stream.Now.begin() + pair);
		});
		for (size_t index = 0; index < chunkCount; index++)
			waking.insert(waking.end(), chunks[index].Waking.begin(), chunks[index].Waking.end());
		std::swap(last, now);
		std::swap(stream.Last, stream.Now);
		if (!events.empty())
			ENGINE_DELTA_ROWS(
				"physics.contacts.events",
				events.size(),
				std::ranges::count_if(events, [](const ContactEvent &event) {
					return event.Phase != ContactPhase::Persisted;
				})
			);

		WakeAll(store, world, waking);
		waking.clear();
		PipelineInternals::RecheckTouching(world) = false;
	}
}
