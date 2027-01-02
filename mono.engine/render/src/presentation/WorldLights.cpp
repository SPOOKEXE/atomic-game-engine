#include "WorldLights.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/environment/LightEmitter.hpp>
#include <engine/scene/environment/LocalLight.hpp>
#include <engine/scene/environment/ReceiverIndex.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <tuple>

namespace engine::render {
	namespace {
		// Lamps from which it is worth keeping them. Fewer are resolved for every picture.
		constexpr size_t KEPT_LAMPS_LEAST = 256;
		// A few lookups for each lamp, and the count from which it is worth waking a worker.
		constexpr size_t LAMP_GRAIN = 128, LAMP_FLOOR = 512;

		// --- the lamps of a world ---------------------------------------------

		// What a light is in this picture.
		//
		// @param level How far on an effect holds it, over its own `Enabled`.
		// @param place Where it stands instead of at its parent, or null.
		// @param scale How many times as far it reaches, as `EffectRuns::Flash::Scale` has it.
		// @return Whether it lights anything.
		bool ResolveSceneLight(
			const ecs::Store &store,
			ecs::Entity entity,
			const scene::Light &authored,
			float level,
			const core::Vector3 *place,
			float scale,
			SceneLight &light,
			LightOrigin &from
		) {
			scene::Light bulb = authored;
			if (level > 0.0f && (place != nullptr || !bulb.Enabled)) {
				bulb.Enabled = true;
				bulb.Brightness *= level * scale * scale;
				bulb.Range *= scale;
			}
			scene::ResolvedLocalLight source;
			if (scene::ResolveLocalLight(store, entity, bulb, source, scene::LightPlace::AsDrawn) !=
				scene::LocalLightRejection::None)
				return false;
			light.Position = place != nullptr ? *place : source.Position;
			light.Range = source.Range;
			light.Colour = source.Colour;
			light.Direction = source.Direction;
			light.ConeCosine = source.ConeCosine;
			light.Shadows = bulb.Shadows;
			from = {entity, place != nullptr ? ecs::NULL_ENTITY : store.ParentOf(entity)};
			return true;
		}

		// By the fields `ResolveSceneLight` sets, as the bytes between them say nothing.
		bool Same(const SceneLight &left, const SceneLight &right) {
			return left.Position == right.Position && left.Range == right.Range &&
				   left.Colour.R == right.Colour.R && left.Colour.G == right.Colour.G &&
				   left.Colour.B == right.Colour.B && left.Direction == right.Direction &&
				   left.ConeCosine == right.ConeCosine && left.Shadows == right.Shadows;
		}

		static_assert(sizeof(core::CFrame) == 7 * sizeof(float), "its bytes are compared");

		// Whether something moves or lights a lamp without a write that names what it reads.
		bool Follows(const ecs::Store &store, const WorldLamps::Lamp &lamp, float level, ecs::Entity root) {
			// An attachment on an attachment reads more than the two that are listed.
			if (level > 0.0f || (lamp.Part != lamp.Parent && store.ParentOf(lamp.Parent) != lamp.Part))
				return true;
			if (lamp.Part == ecs::NULL_ENTITY) return false;
			if (lamp.Part == root || store.Has<scene::CharacterLimb>(lamp.Part)) return true;
			if (store.AdoptOnly()) return false;
			const auto *const now = store.Get<scene::Transform>(lamp.Part);
			const auto *const before = store.Get<scene::PreviousTransform>(lamp.Part);
			return now != nullptr && before != nullptr &&
				   std::memcmp(&now->Frame, &before->Frame, sizeof(core::CFrame)) != 0;
		}

		// One look at the lamps of a world.
		struct LampLook {
			const ecs::Store &Store;
			// arch-waiver ecs-copy: the store's own, lent for one call.
			WorldLamps &Kept;
			// arch-waiver ecs-copy: the store's own, lent for one call.
			const effects::EffectRuns *Effects;
			ecs::Entity Root;

			struct Asked {
				uint32_t Row;
				const scene::Light *Bulb;
			};
			std::vector<Asked> &Rows;

			// Whether other lamps are in `Kept` than before, and whether they hang elsewhere.
			bool Restring = false;
			bool Rehung = false;

			void Touch(uint32_t row) {
				WorldLamps::Lamp &lamp = Kept.Lamps[row];
				if (lamp.Touched) return;
				lamp.Touched = true;
				Rows.push_back({row, Store.Get<scene::Light>(lamp.Entity)});
			}

			void TouchReaders(ecs::Entity written) {
				for (auto at = std::ranges::lower_bound(Kept.Reads, std::pair{written.Id, uint32_t{0}});
					 at != Kept.Reads.end() && at->first == written.Id;
					 ++at)
					Touch(at->second);
			}

			// Asks for every lamp the store has, and finds out which came or went.
			void TouchAll(ecs::Store &store) {
				uint32_t row = 0;
				store.Each<const scene::Light>([&](ecs::Entity entity, const scene::Light &bulb) {
					if (row == Kept.Lamps.size()) Kept.Lamps.emplace_back();
					if (WorldLamps::Lamp &lamp = Kept.Lamps[row]; lamp.Entity != entity) {
						lamp = {};
						lamp.Entity = entity;
						Restring = Rehung = true;
					}
					Rows.push_back({row++, &bulb});
				});
				if (row != Kept.Lamps.size()) {
					Kept.Lamps.resize(row);
					Restring = Rehung = true;
				}
			}

			// Resolves what was asked for, and brings `Lights` up to date.
			void Resolve() {
				constexpr uint8_t CHANGED = 1, RELIT = 2, REHUNG = 4;
				static thread_local std::vector<uint8_t> results;
				results.assign(Rows.size(), 0);
				parallel::Jobs::For(
					Rows.size(),
					LAMP_GRAIN,
					[this, out = results.data()](size_t begin, size_t end) {
						for (size_t at = begin; at < end; at++) {
							const auto [row, bulb] = Rows[at];
							WorldLamps::Lamp &lamp = Kept.Lamps[row];
							lamp.Touched = false;
							core::CFrame local;
							const ecs::Entity parent = Store.ParentOf(lamp.Entity);
							const ecs::Entity part = Store.Has<scene::Attachment>(parent)
														 ? scene::AttachmentPart(Store, parent, local)
														 : parent;
							if (parent != lamp.Parent || part != lamp.Part) out[at] |= REHUNG;
							lamp.Parent = parent;
							lamp.Part = part;
							const float level = effects::EffectLevel(Effects, lamp.Entity);
							SceneLight light;
							LightOrigin from;
							const bool lit = ResolveSceneLight(
								Store, lamp.Entity, *bulb, level, nullptr, 1.0f, light, from
							);
							lamp.Follows = Follows(Store, lamp, level, Root);
							if (lit != lamp.Lit) out[at] |= RELIT;
							if (!lit ||
								(lamp.Lit && Same(light, lamp.Light) && from.House == lamp.From.House)) {
								lamp.Lit = lit;
								continue;
							}
							out[at] |= CHANGED;
							lamp.Lit = true;
							lamp.Light = light;
							lamp.From = from;
						}
					},
					LAMP_FLOOR
				);
				Kept.Looked = Rows.size();
				uint8_t all = 0;
				for (const uint8_t result : results)
					all |= result;
				if (core::DeltaProfile::IsEnabled() && !Rows.empty())
					ENGINE_DELTA_ROWS(
						"render.lights.resolve",
						Rows.size(),
						Rows.size() - size_t(std::ranges::count(results, 0))
					);
				Restring = Restring || (all & RELIT) != 0;
				if (Rehung || (all & REHUNG) != 0) ListReads();

				std::erase_if(Kept.Loose, [&](uint32_t row) {
					return row >= Kept.Lamps.size() || !Kept.Lamps[row].Follows;
				});
				std::ranges::sort(Kept.Loose);
				const size_t before = Kept.Loose.size();
				for (const Asked &asked : Rows)
					if (Kept.Lamps[asked.Row].Follows &&
						!std::binary_search(
							Kept.Loose.begin(), Kept.Loose.begin() + ptrdiff_t(before), asked.Row
						))
						Kept.Loose.push_back(asked.Row);

				Kept.Lights.resize(Kept.Lit);
				Kept.Origins.resize(Kept.Lit);
				if (!Restring && (all & CHANGED) == 0 && Kept.Revision != 0) return;
				static std::atomic<uint64_t> revisions{0};
				Kept.Revision = ++revisions;
				if (Restring) {
					Kept.Lights.clear();
					Kept.Origins.clear();
					for (WorldLamps::Lamp &lamp : Kept.Lamps) {
						lamp.At = lamp.Lit ? static_cast<uint32_t>(Kept.Lights.size()) : WorldLamps::UNLIT;
						if (!lamp.Lit) continue;
						Kept.Lights.push_back(lamp.Light);
						Kept.Origins.push_back(lamp.From);
					}
					Kept.Lit = Kept.Lights.size();
					return;
				}
				for (size_t at = 0; at < Rows.size(); at++) {
					if ((results[at] & CHANGED) == 0) continue;
					const WorldLamps::Lamp &lamp = Kept.Lamps[Rows[at].Row];
					Kept.Lights[lamp.At] = lamp.Light;
					Kept.Origins[lamp.At] = lamp.From;
				}
			}

			void ListReads() {
				Kept.Reads.clear();
				Kept.Reads.reserve(Kept.Lamps.size() * 3);
				for (uint32_t row = 0; row < Kept.Lamps.size(); row++) {
					const WorldLamps::Lamp &lamp = Kept.Lamps[row];
					Kept.Reads.emplace_back(lamp.Entity.Id, row);
					if (lamp.Parent != ecs::NULL_ENTITY) Kept.Reads.emplace_back(lamp.Parent.Id, row);
					if (lamp.Part != ecs::NULL_ENTITY && lamp.Part != lamp.Parent)
						Kept.Reads.emplace_back(lamp.Part.Id, row);
				}
				std::ranges::sort(Kept.Reads);
			}
		};

		// The lamps of a world as this picture has them.
		//
		// @return Valid until the next call on this thread.
		WorldLamps &LampsOf(ecs::Store &store) {
			ENGINE_PROFILE_CAT("lights.find", core::ProfileCategory::Render);
			static thread_local std::vector<LampLook::Asked> asked;
			asked.clear();
			const auto *const effects = store.Resource<effects::EffectRuns>();
			const auto *const pose = store.Resource<scene::RenderPose>();
			const ecs::Entity root = pose == nullptr ? ecs::NULL_ENTITY : pose->Root;

			if (store.CountMatching<const scene::Light>() < KEPT_LAMPS_LEAST) {
				static thread_local WorldLamps passing;
				LampLook look{store, passing, effects, root, asked};
				look.TouchAll(store);
				look.Resolve();
				return passing;
			}

			store.Observe<scene::Light>();
			store.Observe<scene::Attachment>();
			store.Observe<scene::Transform>();
			store.Observe<scene::PreviousTransform>();
			if (!store.HasResource<WorldLamps>()) store.SetResource(WorldLamps{});
			WorldLamps &kept = *store.ResourceMutable<WorldLamps>();
			const WorldLamps::Look now{
				.Identity = store.Identity(),
				.Layout = store.LayoutRevision(),
				.Lights = store.ComponentChangeVersion<scene::Light>(),
				.Attachments = store.ComponentChangeVersion<scene::Attachment>(),
				.Transforms = store.ComponentChangeVersion<scene::Transform>(),
				.Previous = store.ComponentChangeVersion<scene::PreviousTransform>(),
				.PosedRoot = root,
				.AdoptOnly = store.AdoptOnly(),
				.Valid = true,
			};
			LampLook look{store, kept, effects, root, asked};
			const WorldLamps::Look seen = std::exchange(kept.Seen, now);
			bool complete = seen.Valid && seen.Identity == now.Identity && seen.Layout == now.Layout &&
							seen.PosedRoot == now.PosedRoot && seen.AdoptOnly == now.AdoptOnly;
			// Taken with any write, so that what was looked at does not pile up in the journal.
			if (!complete || seen != now) {
				static const core::Name READER("render.WorldLamps");
				static const std::array WRITTEN{
					ecs::Components::Of<scene::Light>(),
					ecs::Components::Of<scene::Attachment>(),
					ecs::Components::Of<scene::Transform>(),
					ecs::Components::Of<scene::PreviousTransform>(),
				};
				static thread_local std::vector<ecs::Entity> cleared;
				complete = ecs::TakeMembership(store, READER, {}, cleared, WRITTEN) && complete;
				const std::array<std::span<const ecs::Entity>, 5> written{
					cleared,
					seen.Lights == now.Lights ? std::span<const ecs::Entity>{}
											  : store.ChangedEntitiesOf<scene::Light>(),
					seen.Attachments == now.Attachments ? std::span<const ecs::Entity>{}
														: store.ChangedEntitiesOf<scene::Attachment>(),
					seen.Transforms == now.Transforms ? std::span<const ecs::Entity>{}
													  : store.ChangedEntitiesOf<scene::Transform>(),
					seen.Previous == now.Previous ? std::span<const ecs::Entity>{}
												  : store.ChangedEntitiesOf<scene::PreviousTransform>(),
				};
				size_t named = 0;
				for (const auto list : written)
					named += list.size();
				// Looking up so many names is dearer than looking at every lamp. An edited world
				// never ticks, so its lists of written rows only grow.
				complete = complete && named <= kept.Lamps.size() / 2;
				if (complete)
					for (const auto list : written)
						for (const ecs::Entity entity : list)
							look.TouchReaders(entity);
			}
			if (complete) {
				for (const uint32_t row : kept.Loose)
					look.Touch(row);
				if (effects != nullptr)
					for (const auto &[lit, level] : effects->Levels)
						look.TouchReaders(ecs::Entity{lit});
			} else
				look.TouchAll(store);
			look.Resolve();
			return kept;
		}

		// Keeps the part a light sits inside from shadowing it, and takes the light to be as
		// big as that part.
		void HouseLight(const ecs::Store &store, ecs::Entity parent, SceneLight &light) {
			if (store.Has<scene::Attachment>(parent)) parent = store.ParentOf(parent);
			const auto *bounds = store.Get<scene::Bounds>(parent);
			core::CFrame placed;
			if (bounds == nullptr || !scene::DrawnCarrier(store, parent, placed)) return;
			const core::Vector3 &half = bounds->HalfExtent;
			const core::Vector3 local = placed.PointToObjectSpace(light.Position);
			if (std::abs(local.X) > half.X || std::abs(local.Y) > half.Y || std::abs(local.Z) > half.Z)
				return;
			light.ShadowNear = std::min(half.Magnitude() + 0.05f, std::max(light.Range * 0.5f, 0.05f));
			light.Housing = placed.Position;
			light.HousingReach = std::max(0.01f, 0.5f * std::min({half.X, half.Y, half.Z}));
			// The ball that looks as big as the box does on average, seen from all sides. A part
			// over a metre across is a wall or a room with a lamp in it.
			const float faces = half.X * half.Y + half.Y * half.Z + half.Z * half.X;
			light.Radius =
				std::clamp(std::sqrt(faces * (2.0f / std::numbers::pi_v<float>)), light.Radius, 0.5f);
		}

		// --- which of them light a picture ------------------------------------

		// The two distances a light is ordered by, in one number. They are never less than zero,
		// so their bits are in that order.
		uint64_t DistancesOf(float receiver, float centre) {
			return uint64_t(std::bit_cast<uint32_t>(receiver + 0.0f)) << 32 |
				   std::bit_cast<uint32_t>(centre + 0.0f);
		}

		// Where a light comes among the others.
		struct PlacedLight {
			// How far its range is from the nearest receiver, and that far from a receiver's middle.
			uint64_t Distances = std::numeric_limits<uint64_t>::max();
			float Eye = 0.0f;
			// Equal ones keep the order they were found in.
			uint32_t At = std::numeric_limits<uint32_t>::max();

			bool operator<(const PlacedLight &other) const {
				return std::tie(Distances, Eye, At) < std::tie(other.Distances, other.Eye, other.At);
			}
		};
		// The first few so far, the last of them in front.
		using FirstLights = std::array<PlacedLight, MAX_SCENE_LIGHTS>;

		bool Enter(FirstLights &first, const PlacedLight &placed) {
			if (!(placed < first.front())) return false;
			std::pop_heap(first.begin(), first.end());
			first.back() = placed;
			std::push_heap(first.begin(), first.end());
			return true;
		}

		// The GPU only sees a light where its range reaches a receiver. Ordering by its centre
		// drops a far light even when its sphere reaches visible geometry, so this measures
		// from the sphere's nearest receiver point. The eye is the receiver when there is none.
		//
		// @param lights More than fit in a picture.
		// @param standing How many of them are as they were when `revision` was last given.
		// @param chosen The places of lights that are likely among the first. Any answer the same,
		//     and good ones make it a short search. Set to those of the first, in their order.
		void ChooseLights(
			std::span<const SceneLight> lights,
			size_t standing,
			uint64_t revision,
			const core::Vector3 &eye,
			std::span<const core::AABB> receivers,
			LightReceivers *kept,
			std::vector<uint32_t> &chosen
		) {
			ENGINE_PROFILE_CAT("lights.reach", core::ProfileCategory::Render);
			ENGINE_DELTA("render.lights.choose");
			const auto count = static_cast<uint32_t>(lights.size());
			const auto fromEye = [&](size_t at) { return (lights[at].Position - eye).Magnitude(); };
			FirstLights first;
			const auto finish = [&] {
				std::sort_heap(first.begin(), first.end());
				chosen.resize(first.size());
				std::ranges::transform(first, chosen.begin(), &PlacedLight::At);
			};
			const auto byEye = [&] {
				first = {};
				for (uint32_t at = 0; at < count; at++) {
					const float distance = fromEye(at);
					const float reached = std::max(distance - lights[at].Range, 0.0f);
					(void)Enter(first, {DistancesOf(reached, distance), distance, at});
				}
				finish();
			};
			static thread_local scene::ReceiverIndex own;
			static thread_local std::vector<core::AABB> boxed;
			static thread_local size_t asked = 0;
			const scene::ReceiverIndex *index = kept != nullptr ? kept->Index() : nullptr;
			std::optional<LightReceivers::SeenFilter> sees;
			// What no camera can bring a light nearer than.
			std::span<const LightReceivers::Near> least;
			if (index != nullptr) {
				sees.emplace(*kept);
				least = kept->NearestOf(lights, standing, revision);
			} else {
				if (receivers.empty()) {
					byEye();
					return;
				}
				// An eye that stands still sees the same boxes, and the tree over them is most of
				// the work. Compared by their bytes, so the answers are those of a fresh tree.
				const bool same = boxed.size() == receivers.size() && asked == lights.size() &&
								  std::memcmp(boxed.data(), receivers.data(), receivers.size_bytes()) == 0;
				if (!same) {
					own.Build(receivers, lights.size());
					boxed.assign(receivers.begin(), receivers.end());
					asked = lights.size();
				}
				index = &own;
			}
			const scene::ReceiverFilter *const filter = sees ? &*sees : nullptr;

			// Only the first few of thousands are wanted, so a light is searched for no farther
			// than it takes to say that it is none of them. How far that is, is the two distances
			// of the last one known to be in.
			std::atomic<uint64_t> last{std::numeric_limits<uint64_t>::max()};
			const auto measure = [&, index, filter](PlacedLight light) {
				// A little farther than it has to be, for the rounding of a square and its root.
				constexpr float ROOM = 1.001f;
				const uint64_t key = last.load(std::memory_order_relaxed);
				const core::Vector3 &place = lights[light.At].Position;
				const float range = lights[light.At].Range;
				// Less than any distance, so nothing is searched for it.
				constexpr float NOTHING = -1.0f;
				scene::ReceiverDistance limit, found;
				bool settled = false;
				if (key != std::numeric_limits<uint64_t>::max()) {
					const float reach = (std::bit_cast<float>(uint32_t(key >> 32)) + range) * ROOM;
					limit.NearestSquared = reach * reach;
					if ((key >> 32) == 0) {
						// The last one reaches what is seen. So one before it has a middle nearer
						// than that one's, which is mostly a step away, where its range is a house.
						const float centre = std::bit_cast<float>(uint32_t(key)) * ROOM;
						limit.CentreSquared = centre * centre;
						found = index->Nearest(place, filter, {NOTHING, limit.CentreSquared});
						settled = found.CentreSquared > limit.CentreSquared ||
								  found.NearestSquared <= range * range;
					} else {
						// Out of reach of all that is seen, so one that comes nearer is before it
						// wherever the middles are.
						found = index->Nearest(place, filter, {limit.NearestSquared, NOTHING});
						settled = found.NearestSquared > limit.NearestSquared;
					}
				}
				if (!settled) found = index->Nearest(place, filter, limit);
				light.Distances = DistancesOf(
					std::max(std::sqrt(found.NearestSquared) - range, 0.0f), std::sqrt(found.CentreSquared)
				);
				return light;
			};

			// Those of the picture before, or any one light.
			std::ranges::sort(chosen);
			if (chosen.empty() || chosen.back() >= count) chosen.assign(1, 0);
			for (const uint32_t at : chosen) {
				const PlacedLight light = measure({0, fromEye(at), at});
				// Nothing at all is seen, so the lights are ordered by the eye.
				if (at == chosen.front() && std::isinf(std::bit_cast<float>(uint32_t(light.Distances)))) {
					byEye();
					return;
				}
				(void)Enter(first, light);
				last.store(first.front().Distances, std::memory_order_relaxed);
			}

			// All that may still come before the last of those. Lamps mostly stand in the middle of
			// a part, so few are left where the kept distances speak, and else the eye orders them.
			static thread_local std::vector<PlacedLight> others;
			others.clear();
			const PlacedLight bound = first.front();
			for (uint32_t at = 0; at < count; at++) {
				const uint64_t distances = least.empty() ? 0 : least[at].Distances;
				if (distances > bound.Distances) continue;
				const PlacedLight light{distances, fromEye(at), at};
				if (light < bound && !std::ranges::binary_search(chosen, at)) others.push_back(light);
			}
			std::span<PlacedLight> open = others;
			constexpr size_t NEXT = 64;
			if (bound.Distances != 0 && open.size() > NEXT) {
				// The eye has turned away from some of them. What takes their place is near it.
				std::ranges::nth_element(open, open.begin() + ptrdiff_t(NEXT), {}, &PlacedLight::Eye);
				for (const PlacedLight &light : open.first(NEXT)) {
					(void)Enter(first, measure(light));
					last.store(first.front().Distances, std::memory_order_relaxed);
				}
				open = open.subspan(NEXT);
				open = {open.begin(), std::ranges::partition(open, [&](const PlacedLight &light) {
										  return light < first.front();
									  }).begin()};
			}
			const size_t grain = std::max<size_t>(32, 4096 / std::max<size_t>(index->Effort(), 1));
			parallel::Jobs::For(
				open.size(),
				grain,
				[&, open](size_t begin, size_t end) {
					// Those of this share, whose last one is no nearer than that of all.
					FirstLights share = first;
					for (size_t at = begin; at < end; at++) {
						open[at] = measure(open[at]);
						if (!Enter(share, open[at])) continue;
						const uint64_t nearer = share.front().Distances;
						uint64_t known = last.load(std::memory_order_relaxed);
						while (nearer < known &&
							   !last.compare_exchange_weak(known, nearer, std::memory_order_relaxed))
							;
					}
				},
				grain * 4
			);
			for (const PlacedLight &light : open)
				(void)Enter(first, light);
			finish();
		}
	}

	std::span<const LightReceivers::Near>
	LightReceivers::NearestOf(std::span<const SceneLight> lights, size_t standing, uint64_t revision) {
		const size_t known = revision == NearRevision ? std::min(standing, NearLights.size()) : 0;
		NearRevision = revision;
		NearLights.resize(lights.size());
		static thread_local std::vector<uint32_t> stale;
		stale.clear();
		for (size_t at = known; at < lights.size(); at++)
			if (const Near &near = NearLights[at];
				!near.Known || !(near.Position == lights[at].Position) || near.Range != lights[at].Range)
				stale.push_back(static_cast<uint32_t>(at));
		parallel::Jobs::For(
			stale.size(),
			64,
			[this, lights, asked = stale.data()](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					const SceneLight &light = lights[asked[at]];
					// Of every receiver there is, so no part of them can be nearer.
					const scene::ReceiverDistance found = Tree.Nearest(light.Position);
					NearLights[asked[at]] = {
						DistancesOf(
							std::max(std::sqrt(found.NearestSquared) - light.Range, 0.0f),
							std::sqrt(found.CentreSquared)
						),
						light.Position,
						light.Range,
						true
					};
				}
			},
			256
		);
		return NearLights;
	}

	bool WantsLightReceivers(ecs::Store &store) {
		const auto *effects = store.Resource<effects::EffectRuns>();
		const size_t flashes = effects != nullptr ? effects->Flashes.size() : 0;
		const size_t lamps = store.CountMatching<const scene::Light>();
		if (flashes + lamps + store.CountMatching<const scene::LightEmitter>() <= MAX_SCENE_LIGHTS)
			return false;
		// A world can hold hundreds of lamps with a few of them lit. Never less than
		// `CollectLights` finds: that also drops the ones with no place.
		size_t lit = flashes;
		if (lamps >= KEPT_LAMPS_LEAST)
			lit += LampsOf(store).Lit;
		else
			store.Query<const scene::Light>().Without<scene::OutsideWorld>().Each(
				[&](ecs::Entity entity, const scene::Light &bulb) {
					if (bulb.Brightness > 0.0f && bulb.Range > 0.0f &&
						(bulb.Enabled || effects::EffectLevel(effects, entity) > 0.0f))
						lit++;
				}
			);
		store.Query<const scene::LightEmitter>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity, const scene::LightEmitter &emitter) { lit += emitter.Enabled ? 1 : 0; }
		);
		return lit > MAX_SCENE_LIGHTS;
	}

	std::span<const core::AABB> LightReceivers::Collect(
		ecs::Store &store,
		std::span<const scene::DrawInstance> instances,
		const graph::Frustum &frustum,
		uint64_t revision,
		const graph::SmallestSeen &smallest,
		const WrittenRows *written
	) {
		Boxes.clear();
		Answers = false;
		if (instances.empty() || !WantsLightReceivers(store)) return {};
		Seen = frustum;
		Smallest = smallest;
		const bool stands = revision != 0 && revision == Promise && instances.data() == Rows.data() &&
							instances.size() == Rows.size();
		if (stands && Stood == STANDS) {
			Answers = true;
			return {};
		}
		core::AABB all;
		graph::RowsWritten told;
		if (written != nullptr && written->Names(revision))
			told = {written->From, written->Listed(), written->RowsBefore(instances.size())};
		Bounds.CullAndBound(instances, frustum, Visible, all, revision, smallest, told);
		const std::span<const core::AABB> kept = Bounds.Boxes();
		Rows = instances;
		Promise = revision;
		Stood = stands ? Stood + 1 : 0;
		if (Stood == STANDS) {
			ENGINE_PROFILE_CAT("light receivers.tree", core::ProfileCategory::Render);
			ENGINE_DELTA("render.lights.receivers.tree");
			Bounds.GatherSkinned(Skinned);
			Tree.Build(kept, std::numeric_limits<size_t>::max(), Skinned);
			NearLights.clear();
		}
		Boxes.reserve(Visible.size());
		for (const uint32_t index : Visible)
			Boxes.push_back(kept[index]);
		return Boxes;
	}

	size_t CollectLights(
		ecs::Store &store,
		const core::Vector3 &eye,
		std::span<const core::AABB> receivers,
		std::vector<SceneLight> &lights,
		std::vector<SceneLight> *rest,
		LightReceivers *kept
	) {
		if (rest != nullptr) rest->clear();
		WorldLamps &lamps = LampsOf(store);
		std::vector<SceneLight> &all = lamps.Lights;
		std::vector<LightOrigin> &origins = lamps.Origins;
		if (const auto *effects = store.Resource<effects::EffectRuns>())
			for (const effects::EffectRuns::Flash &flash : effects->Flashes) {
				const scene::Light *const bulb = store.Get<scene::Light>(flash.Light);
				SceneLight light;
				LightOrigin from;
				if (bulb == nullptr || !ResolveSceneLight(
										   store,
										   flash.Light,
										   *bulb,
										   effects::FlashLevel(flash),
										   &flash.Position,
										   flash.Scale,
										   light,
										   from
									   ))
					continue;
				all.push_back(light);
				origins.push_back(from);
			}

		// A light field is also a real point light at its centre, so it lights
		// fog, clouds, particles and surfaces and casts shadows.
		store.Each<const scene::LightEmitter>([&](ecs::Entity entity, const scene::LightEmitter &emitter) {
			scene::ShaderLensState field;
			if (!scene::ResolveLightEmitter(store, entity, emitter, field)) return;
			SceneLight light;
			light.Position = field.Frame.Position;
			light.Range = field.Radius;
			light.Colour = core::Color3{
				field.Colour.R * field.Strength,
				field.Colour.G * field.Strength,
				field.Colour.B * field.Strength
			};
			light.Shadows = true;
			all.push_back(light);
			origins.push_back({ecs::NULL_ENTITY, store.ParentOf(entity)});
		});

		// The ones chosen last, of whichever picture that was.
		static thread_local std::vector<uint32_t> chosen;
		static thread_local std::vector<LightOrigin> from;
		if (all.size() > MAX_SCENE_LIGHTS) {
			ChooseLights(all, lamps.Lit, lamps.Revision, eye, receivers, kept, chosen);
			lights.clear();
			from.clear();
			for (const uint32_t at : chosen) {
				lights.push_back(all[at]);
				from.push_back(origins[at]);
			}
			if (rest != nullptr) {
				std::vector<bool> taken(all.size());
				for (const uint32_t at : chosen)
					taken[at] = true;
				for (size_t at = 0; at < all.size(); at++)
					if (!taken[at]) rest->push_back(all[at]);
			}
		} else {
			lights.assign(all.begin(), all.end());
			from.assign(origins.begin(), origins.end());
		}

		static const core::Name DATA_FACTORY_ID("DataFactoryId");
		for (size_t index = 0; index < lights.size(); index++) {
			const auto [named, house] = from[index];
			ecs::AttributeValue identifier;
			if (named != ecs::NULL_ENTITY && ecs::GetAttribute(store, named, DATA_FACTORY_ID, identifier) &&
				identifier.Type == ecs::PropertyType::String)
				lights[index].DataFactoryId = core::Name(identifier.String);
			if (house != ecs::NULL_ENTITY) HouseLight(store, house, lights[index]);
		}

		return lights.size();
	}
}
