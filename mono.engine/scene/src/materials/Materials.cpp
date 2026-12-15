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
#include <vector>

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

		// What one `Material` comes to. Only the derived fields of `Row` are read,
		// and its maps only when `Mapped`. The default is a part wearing none.
		struct Look {
			SurfaceAppearance Row{};
			bool Mapped = true;
		};

		Look LookOf(const ecs::Store &store, const MaterialCatalogue *catalogue, ecs::Entity entity) {
			const MaterialRef &material = *store.Get<MaterialRef>(entity);
			const MaterialMaps asset =
				catalogue == nullptr ? MaterialMaps{} : catalogue->Find(material.Asset);
			const MaterialRef unset;
			Look look;
			// A shader with no asset and no maps of its own leaves the part's.
			look.Mapped = material.Asset.IsValid() || !material.Shader.IsValid();
			EachMap([&](auto row, auto own, auto shared) {
				const bool set = !(material.*own == unset.*own);
				look.Row.*row = set ? material.*own : asset.*shared;
				look.Mapped = look.Mapped || set;
			});
			look.Row.Shader = material.Shader.IsValid() ? material.Shader : asset.Shader;
			look.Row.Effect = ContentEffectOf(store, entity);
			look.Row.SharedTexture0 =
				material.MaterialTexture0.IsValid() ? material.MaterialTexture0 : asset.Texture0;
			look.Row.SharedTexture1 =
				material.MaterialTexture1.IsValid() ? material.MaterialTexture1 : asset.Texture1;
			for (size_t index = 0; index < asset.Parameters.size(); ++index)
				look.Row.SharedParameters[index] = (material.ParameterMask >> index & 1u) != 0
													   ? material.Parameters[index]
													   : asset.Parameters[index];
			look.Row.SharedParameterMask =
				static_cast<uint16_t>(material.ParameterMask | asset.ParameterMask);
			return look;
		}

		// Gives `part` a look, writing only when its row differs.
		void Wear(
			ecs::Store &store,
			const LayeredShaders *layered,
			ecs::Entity part,
			const SurfaceAppearance &row,
			const Look &look
		) {
			// A composed stack keeps its shader here: `ResolveMaterialLayers`
			// decides it, and writing the base back would redraw the part twice.
			core::Name shader = look.Row.Shader;
			if (layered != nullptr && !layered->Parts.empty()) {
				const auto held = layered->Parts.find(part.Id);
				if (held != layered->Parts.end() && held->second.Shader == row.Shader) shader = row.Shader;
			}
			bool worn = row.Shader == shader && row.Effect == look.Row.Effect &&
						row.SharedTexture0 == look.Row.SharedTexture0 &&
						row.SharedTexture1 == look.Row.SharedTexture1 &&
						row.SharedParameterMask == look.Row.SharedParameterMask &&
						std::ranges::equal(row.SharedParameters, look.Row.SharedParameters);
			if (look.Mapped)
				EachMap([&](auto field, auto, auto) { worn = worn && row.*field == look.Row.*field; });
			if (worn) return;

			SurfaceAppearance &to = *store.GetMutableImmediate<SurfaceAppearance>(part);
			if (look.Mapped) EachMap([&](auto field, auto, auto) { to.*field = look.Row.*field; });
			to.Shader = shader;
			to.Effect = look.Row.Effect;
			to.SharedTexture0 = look.Row.SharedTexture0;
			to.SharedTexture1 = look.Row.SharedTexture1;
			std::ranges::copy(look.Row.SharedParameters, std::begin(to.SharedParameters));
			to.SharedParameterMask = look.Row.SharedParameterMask;
		}

		// Clears the parts `before` names that no longer wear a `Material`, and the
		// maps of those that still do but whose `Material` stopped giving any.
		void Undress(
			ecs::Store &store,
			const LayeredShaders *layered,
			std::vector<MaterialCatalogue::WornPart> before,
			std::vector<MaterialCatalogue::WornPart> now
		) {
			const auto earlier = [](const auto &left, const auto &right) {
				return left.Part.Id < right.Part.Id;
			};
			std::ranges::sort(before, earlier);
			std::ranges::sort(now, earlier);
			auto still = now.begin();
			for (const MaterialCatalogue::WornPart &previous : before) {
				while (still != now.end() && earlier(*still, previous))
					++still;
				const bool wearing = still != now.end() && still->Part == previous.Part;
				if (wearing && (still->Mapped || !previous.Mapped)) continue;
				// Null for a part that has gone or no longer draws.
				const SurfaceAppearance *row = store.Get<SurfaceAppearance>(previous.Part);
				if (row == nullptr) continue;
				// A look that never gave maps leaves the part's own.
				Look bare{.Mapped = previous.Mapped};
				if (wearing) {
					bare.Row = *row;
					const SurfaceAppearance unset;
					EachMap([&](auto field, auto, auto) { bare.Row.*field = unset.*field; });
				}
				Wear(store, layered, previous.Part, *row, bare);
			}
		}

		size_t ResolveBaseMaterials(ecs::Store &store) {
			const MaterialCatalogue *known = store.Resource<MaterialCatalogue>();
			const LayeredShaders *layered = store.Resource<LayeredShaders>();
			std::vector<MaterialCatalogue::WornPart> worn;
			if (known != nullptr) worn.reserve(known->Worn.size());

			// The parts pointed at a `Material`, each shared one worked out once.
			std::unordered_map<uint64_t, Look> looks;
			ecs::Entity last = ecs::NULL_ENTITY;
			const Look *look = nullptr;
			store.Each<const MaterialBinding, const SurfaceAppearance>(
				[&](ecs::Entity part, const MaterialBinding &binding, const SurfaceAppearance &row) {
					if (look == nullptr || binding.Material != last) {
						if (store.Get<MaterialRef>(binding.Material) == nullptr) return;
						const auto [held, added] = looks.try_emplace(binding.Material.Id);
						if (added) held->second = LookOf(store, known, binding.Material);
						last = binding.Material;
						look = &held->second;
					}
					worn.push_back({part, look->Mapped});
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
				const Look own = LookOf(store, known, entity);
				worn.push_back({part, own.Mapped});
				Wear(store, layered, part, *row, own);
			});

			const size_t resolved = worn.size();
			// A world that never had a material does not acquire a catalogue here.
			if (known == nullptr && worn.empty()) return 0;
			MaterialCatalogue &catalogue = MaterialsOf(store);
			if (worn != catalogue.Worn) {
				Undress(store, layered, catalogue.Worn, worn);
				catalogue.Worn = std::move(worn);
			}
			return resolved;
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
		if (catalogue.Stamp == StampOf(store, catalogue)) return catalogue.Worn.size();
		const size_t resolved = ResolveMaterials(store);
		// After the pass, so its own writes do not bring it back.
		MaterialCatalogue &settled = MaterialsOf(store);
		settled.Stamp = StampOf(store, settled);
		return resolved;
	}

	ecs::ClassId MaterialClass() {
		// Through `PartClass` for `AttachmentClass`'s reason: one registration of
		// the whole tree, whichever class a caller asks for first.
		EnsureClassTree();
		return ecs::Classes::Find(core::Name("Material"));
	}
}
