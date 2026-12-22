// See `FoliageMethods.hpp`.

#include "FoliageMethods.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/script/ScriptCall.hpp>

#include <cmath>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		constexpr const char *FOLIAGE_FIELD_CLASS = "FoliageField";

		void RequireFoliageField(ScriptCall &call) {
			if (call.World().Get<scene::FoliageField>(call.Subject()) == nullptr)
				call.Raise("only a FoliageField has plants");
		}

		// A client may change only fields it made itself, and a server only shared
		// ones.
		void RequireOwnFoliage(ScriptCall &call) {
			RequireFoliageField(call);
			const ecs::Store &store = call.World();
			const bool client = (call.Role().Client && !call.Role().Server) || store.AdoptOnly();
			const bool local = ecs::IsClientLocalInstance(store, call.Subject());
			if (client && !(local && ecs::Store::IsPredicted(call.Subject())))
				call.Raise("client scripts may only change their own local instances");
			if (!client && local) call.Raise("server scripts cannot change client-local instances");
		}

		// The species argument, or an invalid name for every species.
		core::Name OptionalSpecies(ScriptCall &call, size_t index) {
			return call.IsNil(index) ? core::Name{} : call.AsName(index);
		}

		void AddPlants(ScriptCall &call) {
			RequireOwnFoliage(call);
			const core::Name species = call.AsName(0);
			std::vector<scene::FoliageInstance> plants;
			const bool read = scene::ReadFoliageInstances(
				call.AsBytes(1, scene::MAX_FOLIAGE_INSTANCES * scene::FOLIAGE_INSTANCE_BYTES), plants
			);
			call.ReturnBoolean(
				read && scene::AddFoliage(call.World(), call.Subject(), species, std::move(plants))
			);
		}

		void ErasePlants(ScriptCall &call) {
			RequireOwnFoliage(call);
			ecs::AttributeValue at;
			call.ReadAttribute(0, at);
			if (at.Type != ecs::PropertyType::Vector3) call.Raise("ErasePlants needs a Vector3 position");
			const double radius = call.AsNumber(1);
			if (!(radius > 0.0) || !std::isfinite(radius)) call.Raise("ErasePlants needs a positive radius");
			call.ReturnNumber(
				static_cast<double>(scene::EraseFoliage(
					call.World(),
					call.Subject(),
					at.Vector3,
					static_cast<float>(radius),
					OptionalSpecies(call, 2)
				))
			);
		}

		void GetPlants(ScriptCall &call) {
			RequireFoliageField(call);
			const core::Name species = OptionalSpecies(call, 0);
			std::vector<scene::FoliageInstance> plants;
			for (const scene::FoliageBatch &batch : scene::FoliageBatchesOf(call.World(), call.Subject()))
				if (!species.IsValid() || batch.Species == species)
					plants.insert(plants.end(), batch.Instances->begin(), batch.Instances->end());
			call.ReturnBytes(scene::PackFoliageInstances(plants));
		}

		void GetPlantCount(ScriptCall &call) {
			RequireFoliageField(call);
			call.ReturnNumber(static_cast<double>(scene::FoliageCount(call.World(), call.Subject())));
		}
	}

	std::span<const InstanceMethod> FoliageInstanceMethods() {
		static constexpr InstanceMethod METHODS[] = {
			{"AddPlants", AddPlants, FOLIAGE_FIELD_CLASS},
			{"ErasePlants", ErasePlants, FOLIAGE_FIELD_CLASS},
			{"GetPlants", GetPlants, FOLIAGE_FIELD_CLASS},
			{"GetPlantCount", GetPlantCount, FOLIAGE_FIELD_CLASS},
		};
		return METHODS;
	}
}
