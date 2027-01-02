#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <algorithm>
#include <array>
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

	namespace {
		// The last child of `parent` that is a `Fur`.
		ecs::Entity FurIn(const ecs::Store &store, ecs::Entity parent) {
			ecs::Entity found = ecs::NULL_ENTITY;
			store.EachChild(parent, [&](ecs::Entity child) {
				if (store.IsA(child, FurClass())) found = child;
			});
			return found;
		}

		// Whether a `Fur` in there is worn by what the model holds. A world's root is a
		// Model too and coats nothing.
		bool GivesFur(const ecs::Store &store, ecs::Entity parent) {
			static const ecs::ClassId model = ecs::Classes::Find(core::Name("Model"));
			static const ecs::ClassId root = ecs::Classes::Find(core::Name("WorldRoot"));
			return parent != ecs::NULL_ENTITY && store.IsA(parent, model) && !store.IsA(parent, root);
		}

		// The list of every `Fur`, or null when it was made before one came or went.
		const std::vector<ecs::Entity> *ListedFurs(const ecs::Store &store) {
			const MaterialCatalogue *catalogue = store.Resource<MaterialCatalogue>();
			return catalogue != nullptr &&
						   catalogue->Wear.FurStamp == store.ComponentMembershipVersion<MaterialRef>() + 1
					   ? &catalogue->Wear.Furs
					   : nullptr;
		}

		std::vector<ecs::Entity> FindFurs(ecs::Store &store) {
			std::vector<ecs::Entity> furs;
			store.Each<const MaterialRef>([&](ecs::Entity entity, const MaterialRef &) {
				if (store.IsA(entity, FurClass())) furs.push_back(entity);
			});
			return furs;
		}

		// The `Fur` of the nearest model around `part`. Asked of every part with no
		// Material of its own, so the list answers where there is one: a model may hold
		// thousands of children.
		ecs::Entity FurAround(const ecs::Store &store, ecs::Entity part) {
			const std::vector<ecs::Entity> *const listed = ListedFurs(store);
			if (listed != nullptr && listed->empty()) return ecs::NULL_ENTITY;
			for (ecs::Entity at = store.ParentOf(part); at != ecs::NULL_ENTITY; at = store.ParentOf(at)) {
				if (!GivesFur(store, at)) continue;
				ecs::Entity found = ecs::NULL_ENTITY;
				size_t count = 0;
				if (listed != nullptr)
					for (const ecs::Entity fur : *listed)
						if (store.ParentOf(fur) == at) found = fur, ++count;
				if (listed == nullptr || count > 1) found = FurIn(store, at);
				if (found != ecs::NULL_ENTITY) return found;
			}
			return ecs::NULL_ENTITY;
		}
	}

	ecs::Entity MaterialOf(const ecs::Store &store, ecs::Entity part) {
		if (const MaterialBinding *binding = store.Get<MaterialBinding>(part);
			binding != nullptr && store.Get<MaterialRef>(binding->Material) != nullptr)
			return binding->Material;
		ecs::Entity found = ecs::NULL_ENTITY;
		store.EachChild(part, [&](ecs::Entity child) {
			if (store.Has<MaterialRef>(child)) found = child;
		});
		return found != ecs::NULL_ENTITY ? found : FurAround(store, part);
	}

	void
	EachFurredByModel(ecs::Store &store, const std::function<void(ecs::Entity part, ecs::Entity fur)> &body) {
		const std::vector<ecs::Entity> *const listed = ListedFurs(store);
		for (const ecs::Entity fur : listed != nullptr ? *listed : FindFurs(store)) {
			const ecs::Entity model = store.ParentOf(fur);
			if (!GivesFur(store, model)) continue;
			std::vector<ecs::Entity> worn;
			store.EachDescendant(model, [&](ecs::Entity part) {
				if (store.Has<SurfaceAppearance>(part) && MaterialOf(store, part) == fur)
					worn.push_back(part);
			});
			for (const ecs::Entity part : worn)
				body(part, fur);
		}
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
			ecs::WriteComponent(store, instance, MaterialBinding{target});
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
			body(&Row::ScatterMap, &Ref::ScatterMap, &Maps::Scatter);
			body(&Row::Scattering, &Ref::Scattering, &Maps::Scattering);
			body(&Row::Sparkle, &Ref::Sparkle, &Maps::Sparkle);
			body(&Row::SparkleGrains, &Ref::SparkleGrains, &Maps::SparkleGrains);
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

		// Gives `part` a look, writing only when its row differs.
		void Dress(
			ecs::Store &store, ecs::Entity part, const SurfaceAppearance &row, const SurfaceAppearance &look
		) {
			if (!SameLook(row, look)) CopyLook(*store.GetMutableImmediate<SurfaceAppearance>(part), look);
		}

		// Gives `part` a look, unless it draws with a composed surface. That one is
		// left to `ResolveMaterialLayers`, which starts from the same look, so the row
		// is not written twice.
		void Wear(
			ecs::Store &store,
			const LayeredShaders *layered,
			ecs::Entity part,
			const SurfaceAppearance &row,
			const SurfaceAppearance &look
		) {
			if (layered == nullptr || !layered->Parts.contains(part.Id)) Dress(store, part, row, look);
		}

		size_t ResolveBaseMaterials(ecs::Store &store) {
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
						if (added) held->second = MaterialLook(store, binding.Material);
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
				// Dressed above, when the part is pointed at its own child.
				if (const auto *binding = store.Get<MaterialBinding>(part);
					binding != nullptr && binding->Material == entity)
					return;
				worn++;
				Wear(store, layered, part, *row, MaterialLook(store, entity));
			});

			// And those that wear the `Fur` of the model around them.
			EachFurredByModel(store, [&](ecs::Entity part, ecs::Entity fur) {
				const auto [held, added] = looks.try_emplace(fur.Id);
				if (added) held->second = MaterialLook(store, fur);
				worn++;
				Wear(store, layered, part, *store.Get<SurfaceAppearance>(part), held->second);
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

		// What a resolve reads of single rows. A write to one of them reaches the parts
		// that name it.
		const std::array<ecs::ComponentId, 5> &WatchedRows() {
			static const std::array ids{
				ecs::Components::Of<MaterialRef>(),
				ecs::Components::Of<MaterialBinding>(),
				ecs::Components::Of<SurfaceAppearance>(),
				ecs::Components::Of<ContentEffect>(),
				ecs::Components::Of<ecs::Hierarchy>(),
			};
			return ids;
		}

		// Moves when something does that may change every look at once.
		uint64_t SharedStampOf(ecs::Store &store, const MaterialCatalogue &catalogue) {
			uint64_t stamp = FoldStamp(1, catalogue.Revision);
			FoldMoves<MaterialLayer>(store, stamp);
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
			// A part wears its fluid or not. The rest of the row is for the renderer.
			uint64_t wetted = 0;
			store.Each<const SurfaceWetness>([&](ecs::Entity entity, const SurfaceWetness &wetness) {
				wetted += wetness.Enabled ? FoldStamp(1, entity.Id) : 0;
			});
			return FoldStamp(FoldStamp(stamp, scripts), wetted);
		}

		// Moves when anything a resolve reads does.
		uint64_t StampOf(ecs::Store &store, uint64_t shared) {
			uint64_t stamp = FoldStamp(1, shared);
			FoldMoves<MaterialRef>(store, stamp);
			FoldMoves<MaterialBinding>(store, stamp);
			FoldMoves<ContentEffect>(store, stamp);
			FoldMoves<SurfaceAppearance>(store, stamp);
			FoldMoves<ecs::Hierarchy>(store, stamp);
			return stamp | 1;
		}

		using WearIndex = MaterialCatalogue::WearIndex;

		// Files what a part names now. The material it stopped naming keeps a stale
		// entry until half of its list is stale.
		void Hold(WearIndex &index, uint64_t part, WearIndex::Held now) {
			const auto found = index.ByPart.find(part);
			const WearIndex::Held was = found == index.ByPart.end() ? WearIndex::Held{} : found->second;
			const auto names = [](const WearIndex::Held &held, uint64_t material) {
				return material != 0 && (held.Bound == material || held.Worn == material);
			};
			index.Worn += size_t(now.Worn != 0) - size_t(was.Worn != 0);
			if (now.Bound == 0 && now.Worn == 0) {
				if (found != index.ByPart.end()) index.ByPart.erase(found);
			} else if (found != index.ByPart.end()) {
				found->second = now;
			} else {
				index.ByPart.emplace(part, now);
			}
			for (const uint64_t material : {was.Bound, was.Worn == was.Bound ? 0 : was.Worn}) {
				if (material == 0 || names(now, material)) continue;
				const auto left = index.ByMaterial.find(material);
				if (left == index.ByMaterial.end()) continue;
				WearIndex::Wearers &wearers = left->second;
				if (--wearers.Live == 0) {
					index.ByMaterial.erase(left);
				} else if (wearers.Parts.size() > 2 * wearers.Live + 16) {
					std::ranges::sort(wearers.Parts);
					const auto [first, last] = std::ranges::unique(wearers.Parts);
					wearers.Parts.erase(first, last);
					std::erase_if(wearers.Parts, [&](uint64_t other) {
						const auto held = index.ByPart.find(other);
						return held == index.ByPart.end() || !names(held->second, material);
					});
				}
			}
			for (const uint64_t material : {now.Bound, now.Worn == now.Bound ? 0 : now.Worn}) {
				if (material == 0 || names(was, material)) continue;
				WearIndex::Wearers &wearers = index.ByMaterial[material];
				wearers.Parts.push_back(part);
				wearers.Live++;
			}
		}

		WearIndex::Held HeldBy(const ecs::Store &store, ecs::Entity part) {
			const MaterialBinding *binding = store.Get<MaterialBinding>(part);
			return {
				binding == nullptr ? 0 : binding->Material.Id,
				MaterialOf(store, part).Id,
			};
		}

		// Indexes every part that names a material.
		void IndexWearers(ecs::Store &store, WearIndex &index) {
			index.ByPart.clear();
			index.ByMaterial.clear();
			index.Worn = 0;
			store.Each<const MaterialBinding, const SurfaceAppearance>(
				[&](ecs::Entity part, const MaterialBinding &, const SurfaceAppearance &) {
					Hold(index, part.Id, HeldBy(store, part));
				}
			);
			store.Each<const MaterialRef>([&](ecs::Entity entity, const MaterialRef &) {
				const ecs::Entity part = store.ParentOf(entity);
				if (part != ecs::NULL_ENTITY && store.Has<SurfaceAppearance>(part))
					Hold(index, part.Id, HeldBy(store, part));
			});
			EachFurredByModel(store, [&](ecs::Entity part, ecs::Entity) {
				Hold(index, part.Id, HeldBy(store, part));
			});
			index.Ready = true;
		}

		// The parts whose model gives them another `Fur` than the one they wear, or none any more. A
		// model that moves is one write, and says nothing of what it holds.
		void AddRefurred(ecs::Store &store, const WearIndex &index, std::vector<ecs::Entity> &moved) {
			for (const ecs::Entity fur : index.Furs)
				if (const auto wearers = index.ByMaterial.find(fur.Id); wearers != index.ByMaterial.end())
					for (const uint64_t part : wearers->second.Parts)
						if (const ecs::Entity worn{part}; store.Alive(worn) && MaterialOf(store, worn) != fur)
							moved.push_back(worn);
			EachFurredByModel(store, [&](ecs::Entity part, ecs::Entity fur) {
				const auto held = index.ByPart.find(part.Id);
				if (held == index.ByPart.end() || held->second.Worn != fur.Id) moved.push_back(part);
			});
		}

		// Resolves the parts that the entities of `moved` reach.
		//
		// @return False when one of them needs a surface composed, which is for a pass
		//         over the whole world.
		bool ResolveMoved(ecs::Store &store, MaterialCatalogue &catalogue, std::vector<ecs::Entity> &moved) {
			WearIndex &index = catalogue.Wear;
			const auto once = [](std::vector<ecs::Entity> &entities) {
				std::ranges::sort(entities, {}, &ecs::Entity::Id);
				const auto [first, last] = std::ranges::unique(entities);
				entities.erase(first, last);
			};
			once(moved);
			const bool layers =
				store.CountMatching<MaterialLayer>() != 0 || store.CountMatching<SurfaceWetness>() != 0;
			std::vector<ecs::Entity> parts;
			for (const ecs::Entity entity : moved) {
				const auto wearers = index.ByMaterial.find(entity.Id);
				if (wearers != index.ByMaterial.end())
					for (const uint64_t part : wearers->second.Parts)
						parts.push_back(ecs::Entity{part});
				const bool alive = store.Alive(entity);
				// A layer that changed hands leaves a part that nothing names.
				if (alive && layers &&
					(store.Has<MaterialLayer>(entity) || store.Has<SurfaceWetness>(entity)))
					return false;
				if (index.ByPart.contains(entity.Id) || (alive && store.Has<SurfaceAppearance>(entity)))
					parts.push_back(entity);
				if (alive && store.Has<MaterialRef>(entity))
					if (const ecs::Entity part = store.ParentOf(entity); part != ecs::NULL_ENTITY)
						parts.push_back(part);
			}
			once(parts);

			const LayeredShaders *layered = store.Resource<LayeredShaders>();
			std::unordered_map<uint64_t, SurfaceAppearance> looks;
			for (const ecs::Entity part : parts) {
				const SurfaceAppearance *row =
					store.Alive(part) ? store.Get<SurfaceAppearance>(part) : nullptr;
				const LayeredShaders::Held *composed = nullptr;
				if (layered != nullptr)
					if (const auto held = layered->Parts.find(part.Id); held != layered->Parts.end())
						composed = &held->second;
				if (row == nullptr) {
					if (composed != nullptr) return false;
					Hold(index, part.Id, {});
					continue;
				}
				if (layers && HasMaterialLayers(store, part)) return false;
				const WearIndex::Held held = HeldBy(store, part);
				Hold(index, part.Id, held);
				catalogue.PartsResolved++;
				const ecs::Entity material{held.Worn};
				const MaterialRef *worn = store.Get<MaterialRef>(material);
				const core::Name base = MaterialShaderOf(store, material);
				const bool switched = worn != nullptr && base.IsValid() && worn->Keywords.IsValid() &&
									  !worn->Keywords.Text().empty();
				if (switched != (composed != nullptr)) return false;
				if (composed != nullptr &&
					(composed->Stacked || composed->Base != base || composed->Keywords != worn->Keywords))
					return false;
				if (worn == nullptr) {
					if (row->Dressed) Dress(store, part, *row, {});
					continue;
				}
				const auto [look, added] = looks.try_emplace(material.Id);
				if (added) look->second = MaterialLook(store, material);
				if (composed != nullptr) look->second.Shader = composed->Shader;
				Dress(store, part, *row, look->second);
			}
			return true;
		}
	}

	SurfaceAppearance MaterialLook(const ecs::Store &store, ecs::Entity entity) {
		const MaterialRef *held = store.Get<MaterialRef>(entity);
		if (held == nullptr) return {};
		const MaterialRef &material = *held;
		const MaterialCatalogue *catalogue = store.Resource<MaterialCatalogue>();
		const MaterialMaps asset = catalogue == nullptr ? MaterialMaps{} : catalogue->Find(material.Asset);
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

	SurfaceAppearance ResolvedAppearance(const ecs::Store &store, ecs::Entity part) {
		const SurfaceAppearance *row = store.Get<SurfaceAppearance>(part);
		if (row == nullptr) return {};
		SurfaceAppearance out = *row;
		const ecs::Entity material = MaterialOf(store, part);
		if (material != ecs::NULL_ENTITY)
			CopyLook(out, MaterialLook(store, material));
		else if (row->Dressed)
			CopyLook(out, {});
		return out;
	}

	size_t ResolveMaterials(ecs::Store &store) {
		ENGINE_PROFILE_CAT("resolve materials", engine::core::ProfileCategory::ECS);
		ENGINE_DELTA("scene.materials.all.resolve");
		const size_t resolved = ResolveBaseMaterials(store);
		ResolveMaterialLayers(store);
		return resolved;
	}

	size_t SyncMaterials(ecs::Store &store) {
		if (!store.HasResource<MaterialCatalogue>() && store.CountMatching<MaterialRef>() == 0 &&
			store.CountMatching<MaterialLayer>() == 0 && store.CountMatching<SurfaceWetness>() == 0)
			return 0;
		ecs::RegisterMembershipJournal();
		MaterialCatalogue &catalogue = MaterialsOf(store);
		const uint64_t shared = SharedStampOf(store, catalogue);
		if (catalogue.Stamp == StampOf(store, shared)) return catalogue.Worn;

		static const core::Name READER("scene.Materials");
		const std::span<const ecs::ComponentId> watched = WatchedRows();
		std::vector<ecs::Entity> moved;
		const bool complete = ecs::TakeMembership(store, READER, watched.first(4), moved, watched);
		// Taking the journal may have made a resource, which moves the others.
		MaterialCatalogue &held = MaterialsOf(store);
		WearIndex &index = held.Wear;
		size_t kind = 0;
		const auto written = [&]<class T>() {
			const uint64_t writes = store.ComponentChangeVersion<T>();
			if (std::exchange(index.Writes[kind++], writes) == writes) return false;
			const std::span<const ecs::Entity> rows = store.ChangedEntitiesOf<T>();
			moved.insert(moved.end(), rows.begin(), rows.end());
			return true;
		};
		if (const uint64_t stamp = store.ComponentMembershipVersion<MaterialRef>() + 1;
			std::exchange(index.FurStamp, stamp) != stamp)
			index.Furs = FindFurs(store);
		written.template operator()<MaterialRef>();
		written.template operator()<MaterialBinding>();
		written.template operator()<SurfaceAppearance>();
		written.template operator()<ContentEffect>();
		const bool placed = written.template operator()<ecs::Hierarchy>();
		bool resolved = false;
		if (complete && index.Ready && index.Shared == shared) {
			ENGINE_PROFILE_CAT("resolve moved materials", engine::core::ProfileCategory::ECS);
			ENGINE_DELTA("scene.materials.moved.resolve");
			if (placed && !index.Furs.empty()) AddRefurred(store, index, moved);
			resolved = ResolveMoved(store, held, moved);
			if (resolved) held.Worn = index.Worn;
		}
		if (!resolved) {
			const size_t worn = ResolveMaterials(store);
			MaterialCatalogue &whole = MaterialsOf(store);
			whole.Worn = worn;
			whole.PartsResolved += store.CountMatching<SurfaceAppearance>();
			IndexWearers(store, whole.Wear);
			whole.Wear.Shared = shared;
		}
		// After the pass, so its own writes do not bring it back.
		MaterialCatalogue &settled = MaterialsOf(store);
		settled.Stamp = StampOf(store, shared);
		return settled.Worn;
	}

	ecs::ClassId MaterialClass() {
		// Through `PartClass` for `AttachmentClass`'s reason: one registration of
		// the whole tree, whichever class a caller asks for first.
		EnsureClassTree();
		return ecs::Classes::Find(core::Name("Material"));
	}
}
