#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <iterator>
#include <unordered_map>
#include <utility>

namespace engine::scene {

	MaterialMaps MaterialCatalogue::Find(const core::Name &material) const {
		if (!material.IsValid()) {
			return {};
		}
		const auto found = ColourMaps.find(material.Id());
		return found == ColourMaps.end() ? MaterialMaps{} : found->second;
	}

	MaterialCatalogue &MaterialsOf(ecs::Store &store) {
		if (!store.HasResource<MaterialCatalogue>()) {
			store.SetResource(MaterialCatalogue{});
		}
		return *store.ResourceMutable<MaterialCatalogue>();
	}

	bool RecordMaterial(ecs::Store &store, const core::Name &material, const MaterialMaps &maps) {
		if (!material.IsValid()) {
			return false;
		}

		// An untextured material is stored rather than rejected, for
		// `RecordTexture`'s reason: it reads back identically to "not known",
		// both mean the same thing to a caller - there is nothing here to sample
		// - and a separate "known to have no texture" state would be a
		// distinction nothing can act on.
		MaterialCatalogue &catalogue = MaterialsOf(store);
		const auto [held, added] = catalogue.ColourMaps.try_emplace(material.Id(), maps);
		if (added || held->second != maps) {
			held->second = maps;
			catalogue.Revision++;
		}
		return true;
	}

	MaterialMaps ColourMapOf(const ecs::Store &store, const core::Name &material) {
		// **Never creates the resource**, unlike `MaterialsOf`. This is what the
		// resolve pass calls, and a read that mutated the world would put a
		// structural change inside iteration.
		const MaterialCatalogue *catalogue = store.Resource<MaterialCatalogue>();
		return catalogue == nullptr ? MaterialMaps{} : catalogue->Find(material);
	}

	ecs::Entity MaterialOf(const ecs::Store &store, ecs::Entity part) {
		if (const MaterialBinding *binding = store.Get<MaterialBinding>(part);
			binding != nullptr && store.Get<MaterialRef>(binding->Material) != nullptr)
			return binding->Material;
		ecs::Entity found = ecs::NULL_ENTITY;
		store.EachChild(part, [&](ecs::Entity child) {
			if (store.Has<MaterialRef>(child)) found = child;
		});
		return found;
	}

	core::Name MaterialShaderOf(const ecs::Store &store, ecs::Entity material) {
		const MaterialRef *held = store.Get<MaterialRef>(material);
		if (held == nullptr) return {};
		return held->Shader.IsValid() ? held->Shader : ColourMapOf(store, held->Asset).Shader;
	}

	ecs::PropertyDescriptor MaterialInstanceProperty() {
		ecs::PropertyDescriptor property;
		property.Name = core::Name("MaterialInstance");
		property.Type = ecs::PropertyType::Reference;
		property.ReferenceClass = core::Name("Material");
		property.Nullable = true;
		property.Size = sizeof(ecs::Entity);
		// Structural: the first write adds the row and an empty one takes it away.
		property.Kind = ecs::PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<MaterialBinding>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const MaterialBinding *binding = store.Get<MaterialBinding>(instance);
			*static_cast<ecs::Entity *>(out) =
				binding != nullptr && store.Alive(binding->Material) ? binding->Material : ecs::NULL_ENTITY;
			return true;
		};
		property.GetStoredReference = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const MaterialBinding *binding = store.Get<MaterialBinding>(instance);
			if (binding == nullptr) return false;
			*static_cast<ecs::Entity *>(out) = binding->Material;
			return true;
		};
		property.PrepareStoredReference =
			[](ecs::Store &store, ecs::Entity instance, ecs::Entity target) -> ecs::Entity * {
			if (target != ecs::NULL_ENTITY && !store.Has<MaterialRef>(target)) return nullptr;
			MaterialBinding *binding = store.GetMutable<MaterialBinding>(instance);
			return binding == nullptr ? nullptr : &binding->Material;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const ecs::Entity target = *static_cast<const ecs::Entity *>(value);
			if (target == ecs::NULL_ENTITY) {
				if (store.Has<MaterialBinding>(instance)) store.Remove<MaterialBinding>(instance);
				return true;
			}
			if (!store.Has<MaterialRef>(target)) return false;
			store.Set(instance, MaterialBinding{target});
			return true;
		};
		return property;
	}

	namespace {
		// Every map, channel and factor, as the row, the instance and the asset
		// hold it.
		template <class Body> void EachMap(Body &&body) {
			using Row = SurfaceAppearance;
			using Ref = MaterialRef;
			using Maps = MaterialMaps;
			body(&Row::ColourMap, &Ref::ColourMap, &Maps::Colour);
			body(&Row::NormalMap, &Ref::NormalMap, &Maps::Normal);
			body(&Row::RoughnessMap, &Ref::RoughnessMap, &Maps::Roughness);
			body(&Row::OcclusionMap, &Ref::OcclusionMap, &Maps::Occlusion);
			body(&Row::HeightMap, &Ref::HeightMap, &Maps::Height);
			body(&Row::MetalnessMap, &Ref::MetalnessMap, &Maps::Metalness);
			body(&Row::EmissiveMap, &Ref::EmissiveMap, &Maps::Emissive);
			body(&Row::PackedPbrMap, &Ref::PackedPbrMap, &Maps::PackedPbr);
			body(&Row::RoughnessChannel, &Ref::RoughnessChannel, &Maps::RoughnessChannel);
			body(&Row::OcclusionChannel, &Ref::OcclusionChannel, &Maps::OcclusionChannel);
			body(&Row::HeightChannel, &Ref::HeightChannel, &Maps::HeightChannel);
			body(&Row::MetalnessChannel, &Ref::MetalnessChannel, &Maps::MetalnessChannel);
			body(&Row::SpecularFactor, &Ref::SpecularFactor, &Maps::SpecularFactor);
			body(&Row::TransmissionFactor, &Ref::TransmissionFactor, &Maps::TransmissionFactor);
			body(&Row::IndexOfRefraction, &Ref::IndexOfRefraction, &Maps::IndexOfRefraction);
			body(&Row::Thickness, &Ref::Thickness, &Maps::Thickness);
		}

		// What one `Material` gives: only the derived fields are read. The default
		// is a part wearing none.
		SurfaceAppearance
		LookOf(const ecs::Store &store, const MaterialCatalogue *catalogue, ecs::Entity entity) {
			const MaterialRef &material = *store.Get<MaterialRef>(entity);
			const MaterialMaps asset =
				catalogue == nullptr ? MaterialMaps{} : catalogue->Find(material.Asset);
			const MaterialRef unset;
			SurfaceAppearance look;
			look.Dressed = true;
			EachMap([&](auto row, auto own, auto shared) {
				look.*row = material.*own == unset.*own ? asset.*shared : material.*own;
			});
			look.Shader = material.Shader.IsValid() ? material.Shader : asset.Shader;
			look.Effect = ContentEffectOf(store, entity);
			look.SharedTexture0 =
				material.MaterialTexture0.IsValid() ? material.MaterialTexture0 : asset.Texture0;
			look.SharedTexture1 =
				material.MaterialTexture1.IsValid() ? material.MaterialTexture1 : asset.Texture1;
			for (size_t index = 0; index < asset.Parameters.size(); ++index)
				look.SharedParameters[index] = (material.ParameterMask >> index & 1u) != 0
												   ? material.Parameters[index]
												   : asset.Parameters[index];
			look.SharedParameterMask = static_cast<uint16_t>(material.ParameterMask | asset.ParameterMask);
			return look;
		}

		bool SameLook(const SurfaceAppearance &row, const SurfaceAppearance &look) {
			bool same = row.Dressed == look.Dressed && row.Shader == look.Shader &&
						row.Effect == look.Effect && row.SharedTexture0 == look.SharedTexture0 &&
						row.SharedTexture1 == look.SharedTexture1 &&
						row.SharedParameterMask == look.SharedParameterMask &&
						row.BakedTexture == look.BakedTexture && row.BakedSlot == look.BakedSlot &&
						std::ranges::equal(row.SharedParameters, look.SharedParameters);
			EachMap([&](auto field, auto, auto) { same = same && row.*field == look.*field; });
			return same;
		}

		void CopyLook(SurfaceAppearance &to, const SurfaceAppearance &look) {
			EachMap([&](auto field, auto, auto) { to.*field = look.*field; });
			to.Dressed = look.Dressed;
			to.Shader = look.Shader;
			to.Effect = look.Effect;
			to.SharedTexture0 = look.SharedTexture0;
			to.SharedTexture1 = look.SharedTexture1;
			std::ranges::copy(look.SharedParameters, std::begin(to.SharedParameters));
			to.SharedParameterMask = look.SharedParameterMask;
			to.BakedTexture = look.BakedTexture;
			to.BakedSlot = look.BakedSlot;
		}

		// Gives `part` a look, writing only when its row differs. A part with a
		// layer stack is left to `ResolveMaterialLayers`, which starts from the same
		// look, so the row is not written twice.
		void Wear(
			ecs::Store &store,
			const LayeredShaders *layered,
			ecs::Entity part,
			const SurfaceAppearance &row,
			const SurfaceAppearance &look
		) {
			if (layered != nullptr && layered->Parts.contains(part.Id)) return;
			if (!SameLook(row, look)) CopyLook(*store.GetMutableImmediate<SurfaceAppearance>(part), look);
		}

		size_t ResolveBaseMaterials(ecs::Store &store) {
			const MaterialCatalogue *known = store.Resource<MaterialCatalogue>();
			const LayeredShaders *layered = store.Resource<LayeredShaders>();
			size_t worn = 0;

			// The parts pointed at a `Material`, each shared one worked out once.
			std::unordered_map<uint64_t, SurfaceAppearance> looks;
			ecs::Entity last = ecs::NULL_ENTITY;
			const SurfaceAppearance *look = nullptr;
			store.Each<const MaterialBinding, const SurfaceAppearance>(
				[&](ecs::Entity part, const MaterialBinding &binding, const SurfaceAppearance &row) {
					if (look == nullptr || binding.Material != last) {
						if (store.Get<MaterialRef>(binding.Material) == nullptr) return;
						const auto [held, added] = looks.try_emplace(binding.Material.Id);
						if (added) held->second = LookOf(store, known, binding.Material);
						last = binding.Material;
						look = &held->second;
					}
					worn++;
					Wear(store, layered, part, row, *look);
				}
			);

			// The parts wearing a child. Anything that draws has the row, so it is
			// the test rather than a class.
			store.Each<const MaterialRef>([&](ecs::Entity entity, const MaterialRef &) {
				const ecs::Entity part = store.ParentOf(entity);
				if (part == ecs::NULL_ENTITY) return;
				const SurfaceAppearance *row = store.Get<SurfaceAppearance>(part);
				if (row == nullptr || MaterialOf(store, part) != entity) return;
				worn++;
				Wear(store, layered, part, *row, LookOf(store, known, entity));
			});

			// More dressed rows than parts wearing something means some stopped.
			// The mark is on the row, so a copy of a part is found too.
			size_t dressed = 0;
			store.Each<const SurfaceAppearance>([&](ecs::Entity, const SurfaceAppearance &row) {
				dressed += row.Dressed ? 1 : 0;
			});
			size_t expected = worn;
			if (layered != nullptr)
				for (const auto &[part, held] : layered->Parts)
					if (MaterialOf(store, ecs::Entity{part}) == ecs::NULL_ENTITY) expected++;
			if (dressed != expected)
				store.Each<const SurfaceAppearance>([&](ecs::Entity part, const SurfaceAppearance &row) {
					if (row.Dressed && MaterialOf(store, part) == ecs::NULL_ENTITY)
						Wear(store, layered, part, row, {});
				});
			return worn;
		}

		uint64_t FoldStamp(uint64_t hash, uint64_t value) {
			hash ^= value + 0x9e3779b97f4a7c15ull + (hash << 6) + (hash >> 2);
			return hash * 0xBF58476D1CE4E5B9ull;
		}

		template <class T> void FoldMoves(ecs::Store &store, uint64_t &stamp) {
			store.Observe<T>();
			stamp = FoldStamp(stamp, store.ComponentChangeVersion<T>());
			stamp = FoldStamp(stamp, store.ComponentMembershipVersion<T>());
		}

		// Moves when anything a resolve reads does.
		uint64_t StampOf(ecs::Store &store, const MaterialCatalogue &catalogue) {
			uint64_t stamp = FoldStamp(1, catalogue.Revision);
			FoldMoves<MaterialRef>(store, stamp);
			FoldMoves<MaterialBinding>(store, stamp);
			FoldMoves<MaterialLayer>(store, stamp);
			FoldMoves<ContentEffect>(store, stamp);
			FoldMoves<SurfaceAppearance>(store, stamp);
			FoldMoves<ecs::Hierarchy>(store, stamp);
			// A stack is composed from named text. A world holds few scripts, so
			// they are read rather than tracking every instance's name. A sum, so
			// walk order does not matter.
			uint64_t scripts = 0;
			store.Each<const ShaderSource>([&](ecs::Entity entity, const ShaderSource &source) {
				scripts += FoldStamp(
					FoldStamp(1, entity.Id),
					uint64_t(store.InstanceNameOf(entity).Id()) << 32 | source.Revision
				);
			});
			return FoldStamp(stamp, scripts) | 1;
		}
	}

	SurfaceAppearance ResolvedAppearance(const ecs::Store &store, ecs::Entity part) {
		const SurfaceAppearance *row = store.Get<SurfaceAppearance>(part);
		if (row == nullptr) return {};
		SurfaceAppearance out = *row;
		const ecs::Entity material = MaterialOf(store, part);
		if (material != ecs::NULL_ENTITY)
			CopyLook(out, LookOf(store, store.Resource<MaterialCatalogue>(), material));
		else if (row->Dressed)
			CopyLook(out, {});
		return out;
	}

	size_t ResolveMaterials(ecs::Store &store) {
		ENGINE_PROFILE_CAT("resolve materials", engine::core::ProfileCategory::ECS);
		const size_t resolved = ResolveBaseMaterials(store);
		ResolveMaterialLayers(store);
		return resolved;
	}

	size_t SyncMaterials(ecs::Store &store) {
		if (!store.HasResource<MaterialCatalogue>() && store.CountMatching<MaterialRef>() == 0 &&
			store.CountMatching<MaterialLayer>() == 0)
			return 0;
		MaterialCatalogue &catalogue = MaterialsOf(store);
		if (catalogue.Stamp == StampOf(store, catalogue)) return catalogue.Worn;
		const size_t resolved = ResolveMaterials(store);
		// After the pass, so its own writes do not bring it back.
		MaterialCatalogue &settled = MaterialsOf(store);
		settled.Stamp = StampOf(store, settled);
		settled.Worn = resolved;
		return resolved;
	}

	ecs::ClassId MaterialClass() {
		// Through `PartClass` for `AttachmentClass`'s reason: one registration of
		// the whole tree, whichever class a caller asks for first.
		EnsureClassTree();
		return ecs::Classes::Find(core::Name("Material"));
	}
}
