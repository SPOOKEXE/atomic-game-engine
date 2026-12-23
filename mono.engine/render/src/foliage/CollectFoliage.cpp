#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <initializer_list>

namespace engine::render {
	namespace {
		void FillFoliageBatches(const ecs::Store &store, FoliageFieldView &view) {
			view.Batches.clear();
			view.SpeciesOf.clear();
			view.Names.clear();
			for (const scene::FoliageBatch &batch : scene::FoliageBatchesOf(store, view.Source)) {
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
				  species.AlphaCutoff,
				  species.Translucency,
				  species.Roughness})
				signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(value));
			return scene::MixSignature(signature, species.CastShadow ? 1 : 0);
		}

		void FillFoliageSpecies(ecs::Store &store, FoliageFieldView &view) {
			view.Species.clear();
			view.SpeciesKeys.clear();
			view.Casts = false;
			uint64_t signature = view.Batches.size();
			for (const core::Name &name : view.Names) {
				const scene::FoliageSpecies *const held = scene::FindFoliageSpecies(store, view.Source, name);
				view.Species.push_back(held != nullptr ? *held : scene::FoliageSpecies{});
				view.Casts = view.Casts || (held != nullptr && held->CastShadow);
				view.SpeciesKeys.push_back(MixSpecies(0, view.Species.back()));
				signature = scene::MixSignature(signature, view.SpeciesKeys.back());
			}
			for (const scene::FoliageBatch &batch : view.Batches)
				signature = scene::MixSignature(signature, batch.Key);
			view.Revision = signature | 1;
		}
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
			return mixed | 1;
		};
		const uint64_t batches = versions(
			{store.ComponentChangeVersion<scene::FoliageField>(),
			 store.ComponentChangeVersion<scene::FoliageBuilt>()}
		);
		// A species is found by name and parent, so a rename or a move counts too.
		const uint64_t species = versions(
			{batches,
			 store.ComponentChangeVersion<scene::FoliageSpecies>(),
			 store.ComponentChangeVersion<ecs::Hierarchy>(),
			 store.ComponentChangeVersion<ecs::InstanceName>()}
		);

		size_t count = 0;
		bool crowded = false;
		store.Query<const scene::FoliageField, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity instance, const scene::FoliageField &field, const scene::Transform &transform) {
				if (!field.Enabled) return;
				if (count >= MAXIMUM_FOLIAGE_FIELDS) {
					crowded = true;
					return;
				}
				if (count == fields.size()) fields.emplace_back();
				FoliageFieldView &view = fields[count++];
				if (view.Source != instance) view.BatchesRead = view.SpeciesRead = 0;
				view.Source = instance;
				view.Frame = transform.Frame;
			}
		);
		fields.resize(count);
		for (FoliageFieldView &view : fields) {
			if (view.SpeciesRead == species) continue;
			if (view.BatchesRead != batches) FillFoliageBatches(store, view);
			FillFoliageSpecies(store, view);
			view.BatchesRead = batches;
			view.SpeciesRead = species;
		}
		static std::atomic<bool> warned{false};
		if (crowded && !warned.exchange(true))
			ENGINE_WARN(
				"foliage: a world has more than {} fields; the rest are not drawn", MAXIMUM_FOLIAGE_FIELDS
			);
	}
}
