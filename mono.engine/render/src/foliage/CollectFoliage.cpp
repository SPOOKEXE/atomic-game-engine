#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/foliage/Trample.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/mat3x3.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// Metres past a body's side at which plants stand up again.
		constexpr float FOLIAGE_BENDER_ROOM = 0.7f, FOLIAGE_LEAST_ROOM = 0.15f;

		// Which batches these are. A batch's key moves with its species and plants.
		uint64_t FoliageBatchesKey(std::span<const scene::FoliageBatch> batches) {
			uint64_t key = batches.size();
			for (const scene::FoliageBatch &batch : batches)
				key = scene::MixSignature(key, batch.Key);
			return scene::NonzeroSignature(key);
		}

		void FillFoliageBatches(std::span<const scene::FoliageBatch> batches, FoliageFieldView &view) {
			view.Batches.clear();
			view.SpeciesOf.clear();
			view.Names.clear();
			for (const scene::FoliageBatch &batch : batches) {
				if (batch.Count() == 0) continue;
				if (view.Batches.empty()) {
					view.Minimum = batch.Minimum;
					view.Maximum = batch.Maximum;
				}
				view.Minimum = {
					std::min(view.Minimum.X, batch.Minimum.X),
					std::min(view.Minimum.Y, batch.Minimum.Y),
					std::min(view.Minimum.Z, batch.Minimum.Z)
				};
				view.Maximum = {
					std::max(view.Maximum.X, batch.Maximum.X),
					std::max(view.Maximum.Y, batch.Maximum.Y),
					std::max(view.Maximum.Z, batch.Maximum.Z)
				};
				const auto found = std::ranges::find(view.Names, batch.Species);
				view.SpeciesOf.push_back(static_cast<uint32_t>(found - view.Names.begin()));
				if (found == view.Names.end()) view.Names.push_back(batch.Species);
				view.Batches.push_back(batch);
			}
		}

		uint64_t MixSpecies(uint64_t signature, const scene::FoliageSpecies &species) {
			for (const core::Name &mesh : species.Meshes)
				signature = scene::MixSignature(signature, mesh.Id());
			for (const float distance : species.LodDistances)
				signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(distance));
			for (const float value :
				 {species.ImpostorDistance,
				  species.CullDistance,
				  species.WindStrength,
				  species.WindFlutter,
				  species.BendStrength,
				  species.TrailSeconds,
				  species.AlphaCutoff,
				  species.Translucency,
				  species.Roughness,
				  species.CrownShade})
				signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
			return scene::MixSignature(signature, species.CastShadow ? 1 : 0);
		}

		void FillFoliageSpecies(const scene::FoliageSpeciesTable &table, FoliageFieldView &view) {
			view.Species.clear();
			view.SpeciesKeys.clear();
			view.Casts = false;
			uint64_t signature = view.BatchesKey;
			for (const core::Name &name : view.Names) {
				const scene::FoliageSpecies *const held = table.Find(view.Source, name);
				view.Species.push_back(held != nullptr ? *held : scene::FoliageSpecies{});
				view.Casts = view.Casts || (held != nullptr && held->CastShadow);
				view.SpeciesKeys.push_back(MixSpecies(0, view.Species.back()));
				signature = scene::MixSignature(signature, view.SpeciesKeys.back());
			}
			view.Revision = scene::NonzeroSignature(signature);
		}

		// Everything a field can learn of the species of its world. The versions it is read by
		// move with every instance that is made, moved or named, and most of those are no species.
		uint64_t WorldSpeciesKey(ecs::Store &store) {
			uint64_t all = 0;
			store.Each<const scene::FoliageSpecies>([&](ecs::Entity entity,
														const scene::FoliageSpecies &look) {
				// A sum, as the order in the store says nothing.
				all += scene::MixSignature(
					scene::MixSignature(entity.Id, store.ParentOf(entity).Id),
					MixSpecies(store.InstanceNameOf(entity).Id(), look)
				);
			});
			return scene::NonzeroSignature(all);
		}

		// The world box of a field's box.
		core::AABB FoliageBoundsOf(const FoliageFieldView &view) {
			const glm::mat3 turn = glm::mat3_cast(view.Frame.Rotation());
			const core::Vector3 half = (view.Maximum - view.Minimum) * 0.5f;
			const core::Vector3 centre = view.Frame.PointToWorldSpace((view.Minimum + view.Maximum) * 0.5f);
			const glm::vec3 spread =
				glm::abs(turn[0]) * half.X + glm::abs(turn[1]) * half.Y + glm::abs(turn[2]) * half.Z;
			return core::AABB::FromCentre(centre, {spread.x, spread.y, spread.z});
		}

		bool SameFrame(const core::CFrame &a, const core::CFrame &b) {
			return a.Position == b.Position && a.Rotation() == b.Rotation();
		}
	}

	void CollectFoliageBenders(ecs::Store &store, std::vector<FoliageBender> &benders) {
		ENGINE_PROFILE_CAT("collect plant benders", core::ProfileCategory::Render);
		benders.clear();
		std::vector<scene::TrampleTread> treads;
		scene::CollectTrampleTreads(store, treads);
		for (const scene::TrampleTread &tread : treads) {
			// Beside a crate no more gives way than it is wide.
			const float room = tread.Walks ? FOLIAGE_BENDER_ROOM
										   : std::clamp(tread.Side, FOLIAGE_LEAST_ROOM, FOLIAGE_BENDER_ROOM);
			benders.push_back(
				{tread.Source, tread.Feet, tread.Side + room, tread.Axis, tread.Side, tread.Tall}
			);
		}
	}

	void CollectTrampleTrail(const ecs::Store &store, scene::TrampleTrail &trail) {
		if (const auto *memory = store.Resource<scene::TrampleMemory>())
			trail.Follow(memory->Trail);
		else if (trail.Longest > 0.0f)
			trail = {};
	}

	std::pair<bool, bool> TrampleMoves(const scene::TrampleTrail &trail, float seconds) {
		// One that arrives takes less than this. Some plants rise after three quarters of the
		// time of the others, and all later where the way is worn.
		constexpr double ARRIVED = 0.5;
		if (seconds <= 0.0f || trail.First == trail.Next) return {false, false};
		return {
			trail.Any(-ARRIVED, ARRIVED),
			trail.Any(0.75 * scene::TRAMPLE_STANDS * seconds, double(scene::TRAMPLE_WORN) * seconds)
		};
	}

	bool TrampleMoves(const scene::TrampleTrail &trail, std::span<const FoliageFieldView> fields) {
		if (trail.First == trail.Next) return false;
		std::vector<float> asked;
		for (const FoliageFieldView &field : fields)
			for (const scene::FoliageSpecies &species : field.Species) {
				const float seconds = species.BendStrength > 0.0f ? species.TrailSeconds : 0.0f;
				if (seconds <= 0.0f || std::ranges::find(asked, seconds) != asked.end()) continue;
				asked.push_back(seconds);
				const auto [arrives, rises] = TrampleMoves(trail, seconds);
				if (arrives || rises) return true;
			}
		return false;
	}

	void CollectFoliage(ecs::Store &store, std::vector<FoliageFieldView> &fields) {
		// A world without plants is not made to track them.
		if (store.CountMatching<scene::FoliageField>() == 0) {
			fields.clear();
			return;
		}
		store.Observe<scene::FoliageField>();
		ENGINE_PROFILE_CAT("collect foliage", core::ProfileCategory::Render);
		(void)scene::BuildFoliage(store);
		store.Observe<scene::FoliageBuilt>();
		store.Observe<scene::FoliageSpecies>();
		store.Observe<ecs::Hierarchy>();
		store.Observe<ecs::InstanceName>();
		const auto versions = [&store](std::initializer_list<uint64_t> read) {
			uint64_t mixed = store.Identity();
			for (const uint64_t version : read)
				mixed = scene::MixSignature(mixed, version);
			return scene::NonzeroSignature(mixed);
		};
		const uint64_t batches = versions(
			{store.ComponentChangeVersion<scene::FoliageField>(),
			 store.ComponentChangeVersion<scene::FoliageBuilt>()}
		);
		// A species is found by name and parent, so a rename or a move counts too.
		const uint64_t species = versions(
			{store.ComponentChangeVersion<scene::FoliageSpecies>(),
			 store.ComponentChangeVersion<ecs::Hierarchy>(),
			 store.ComponentChangeVersion<ecs::InstanceName>()}
		);

		size_t count = 0;
		bool crowded = false, strangers = false;
		std::vector<size_t> moved;
		store.Query<const scene::FoliageField, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity instance, const scene::FoliageField &field, const scene::Transform &transform) {
				if (!field.Enabled) return;
				if (count >= MAXIMUM_FOLIAGE_FIELDS) {
					crowded = true;
					return;
				}
				if (count == fields.size()) fields.emplace_back();
				FoliageFieldView &view = fields[count];
				if (view.Source != instance)
					view.BatchesRead = view.SpeciesRead = view.BatchesKey = view.WorldSpecies = 0;
				view.Source = instance;
				strangers = strangers || view.SpeciesRead != species;
				if (!SameFrame(view.Frame, transform.Frame)) {
					view.Frame = transform.Frame;
					moved.push_back(count);
				}
				++count;
			}
		);
		fields.resize(count);

		// A world that streams changes a few of its fields a tick, so the others are
		// told apart by their keys and copy nothing.
		struct Due {
			FoliageFieldView *View = nullptr;
			std::span<const scene::FoliageBatch> Held;
			bool Batches = false, Species = false;
		};
		std::vector<Due> due;
		const uint64_t kinds = strangers ? WorldSpeciesKey(store) : 0;
		for (FoliageFieldView &view : fields) {
			Due work;
			work.View = &view;
			if (view.SpeciesRead != species) {
				work.Species = std::exchange(view.WorldSpecies, kinds) != kinds;
				view.SpeciesRead = species;
			}
			if (view.BatchesRead != batches) {
				work.Held = scene::FoliageBatchesOf(store, view.Source);
				work.Batches = true;
				view.BatchesRead = batches;
			}
			if (work.Batches || work.Species) due.push_back(work);
		}
		if (!due.empty()) {
			// Telling which batches a field has takes a look at each of them.
			parallel::Jobs::For(
				due.size(),
				16,
				[&](size_t first, size_t last) {
					for (size_t index = first; index < last; ++index) {
						Due &work = due[index];
						if (!work.Batches) continue;
						const uint64_t key = FoliageBatchesKey(work.Held);
						work.Batches = work.View->BatchesKey != key;
						if (!work.Batches) continue;
						FillFoliageBatches(work.Held, *work.View);
						work.View->BatchesKey = key;
						work.Species = true;
						work.View->Bounds = FoliageBoundsOf(*work.View);
					}
				},
				32
			);
			std::erase_if(due, [](const Due &work) { return !work.Species; });
		}
		if (!due.empty()) {
			const scene::FoliageSpeciesTable table(store);
			parallel::Jobs::For(
				due.size(),
				16,
				[&](size_t first, size_t last) {
					for (size_t index = first; index < last; ++index)
						FillFoliageSpecies(table, *due[index].View);
				},
				32
			);
		}
		ENGINE_DELTA_ROWS("render.foliage.fields.collect", fields.size(), moved.size() + due.size());
		for (const size_t index : moved)
			fields[index].Bounds = FoliageBoundsOf(fields[index]);
		static std::atomic<bool> warned{false};
		if (crowded && !warned.exchange(true))
			ENGINE_WARN(
				"foliage: a world has more than {} fields; the rest are not drawn", MAXIMUM_FOLIAGE_FIELDS
			);
	}
}
