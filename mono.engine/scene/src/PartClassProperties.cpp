// The properties `RegisterTree` declares on each class where its component
// arrives, and the descriptor templates only they use: authored affordances,
// render feature masks, levels of detail, PBR channels and render effects.

#include "PartInternal.hpp"

#include <engine/scene/Sounds.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

namespace engine::scene::part_detail {

	template <auto Member, PropertyType Type>
	PropertyDescriptor AuthoredAffordanceProperty(std::string_view name) {
		using Field = std::remove_cvref_t<decltype(AuthoredAffordance{}.*Member)>;
		using Value = std::conditional_t<Type == PropertyType::Enum, core::Name, Field>;
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = Type;
		property.Size = sizeof(Value);
		property.Kind = PropertyKind::Structural;
		if constexpr (Type == PropertyType::Enum) property.EnumName = AuthoredAffordanceKindEnum();
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<AuthoredAffordance>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			if (!store.Alive(instance)) return false;
			const auto *existing = store.Get<AuthoredAffordance>(instance);
			const auto value = existing ? existing->*Member : AuthoredAffordance{}.*Member;
			if constexpr (Type == PropertyType::Enum)
				*static_cast<Value *>(out) =
					ecs::EnumTable::MemberAt(AuthoredAffordanceKindEnum(), static_cast<size_t>(value));
			else
				*static_cast<Value *>(out) = value;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			if (!store.Alive(instance)) return false;
			AuthoredAffordance authored;
			if (const auto *existing = store.Get<AuthoredAffordance>(instance)) authored = *existing;
			if constexpr (Type == PropertyType::Enum) {
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(
						AuthoredAffordanceKindEnum(), *static_cast<const Value *>(value), ordinal
					))
					return false;
				authored.*Member = static_cast<Field>(ordinal);
			} else
				authored.*Member = *static_cast<const Value *>(value);
			if (!authored.Id.IsValid() && authored.Kind == AuthoredAffordanceKind::None && !authored.Enabled)
				store.Remove<AuthoredAffordance>(instance);
			else
				ecs::WriteComponent(store, instance, authored);
			return true;
		};
		return property;
	}

	template <class Component, auto Policy, auto Mask>
	PropertyDescriptor RenderFeatureMaskProperty(const char *name) {
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Int32;
		property.Size = sizeof(uint32_t);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *component = store.Get<Component>(instance);
			if (component == nullptr) {
				return false;
			}
			*static_cast<uint32_t *>(out) = ((component->*Policy).*Mask) & ALL_RENDER_FEATURES;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			return ecs::EditComponent<Component>(store, instance, [&](Component &component) {
				(component.*Policy).*Mask = *static_cast<const uint32_t *>(value) & ALL_RENDER_FEATURES;
				return true;
			});
		};
		return property;
	}

	template <class Component, size_t Level> PropertyDescriptor LodMeshProperty(const char *name) {
		static_assert(Level > 0 && Level < LOD_LEVELS);
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *lod = store.Get<Component>(instance);
			*static_cast<core::Name *>(out) = lod == nullptr ? core::Name{} : lod->Meshes[Level - 1];
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Component lod;
			if (const Component *existing = store.Get<Component>(instance)) {
				lod = *existing;
			}
			lod.Meshes[Level - 1] = *static_cast<const core::Name *>(value);
			if (lod.Meshes[Level - 1].IsValid()) {
				lod.Levels = std::max<uint8_t>(lod.Levels, static_cast<uint8_t>(Level + 1));
			}
			ecs::WriteComponent(store, instance, lod);
			return true;
		};
		return property;
	}

	template <class Component, size_t Level> PropertyDescriptor LodRatioProperty(const char *name) {
		static_assert(Level > 0 && Level < LOD_LEVELS);
		// Automatic LOD uses this as the retained source-triangle fraction for
		// decimation. It is not a distance threshold.
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *lod = store.Get<Component>(instance);
			*static_cast<float *>(out) = lod == nullptr ? 0.0f : lod->Ratios[Level - 1];
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Component lod;
			if (const Component *existing = store.Get<Component>(instance)) {
				lod = *existing;
			}
			lod.Ratios[Level - 1] = std::clamp(*static_cast<const float *>(value), 0.0f, 1.0f);
			ecs::WriteComponent(store, instance, lod);
			return true;
		};
		return property;
	}

	template <class Component> PropertyDescriptor LodTargetQuadAreaProperty(const char *name) {
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *lod = store.Get<Component>(instance);
			*static_cast<float *>(out) = lod == nullptr ? 0.0f : lod->TargetQuadArea;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Component lod;
			if (const Component *existing = store.Get<Component>(instance)) {
				lod = *existing;
			}
			lod.TargetQuadArea = std::max(*static_cast<const float *>(value), 0.0f);
			ecs::WriteComponent(store, instance, lod);
			return true;
		};
		return property;
	}

	template <class Component> PropertyDescriptor LodBillboardProperty(const char *name) {
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *lod = store.Get<Component>(instance);
			*static_cast<core::Name *>(out) = lod == nullptr ? core::Name{} : lod->Billboard;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Component lod;
			if (const Component *existing = store.Get<Component>(instance)) {
				lod = *existing;
			}
			lod.Billboard = *static_cast<const core::Name *>(value);
			ecs::WriteComponent(store, instance, lod);
			return true;
		};
		return property;
	}

	template <size_t Level> PropertyDescriptor LodDistanceProperty(const char *name) {
		static_assert(Level > 0 && Level < LOD_LEVELS);
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LODSettings>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const LODSettings *settings = store.Get<LODSettings>(instance);
			*static_cast<float *>(out) = settings == nullptr ? 0.0f : settings->MinimumDistances[Level - 1];
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			LODSettings settings;
			if (const LODSettings *existing = store.Get<LODSettings>(instance)) {
				settings = *existing;
			}
			const float distance = *static_cast<const float *>(value);
			settings.MinimumDistances[Level - 1] = std::isfinite(distance) ? std::max(distance, 0.0f) : 0.0f;
			ecs::WriteComponent(store, instance, settings);
			return true;
		};
		return property;
	}

	template <class Component> PropertyDescriptor LodLevelsProperty(const char *name) {
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Int32;
		property.Size = sizeof(int32_t);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Component>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Component *lod = store.Get<Component>(instance);
			*static_cast<int32_t *>(out) = lod == nullptr ? 1 : lod->Levels;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			Component lod;
			if (const Component *existing = store.Get<Component>(instance)) {
				lod = *existing;
			}
			lod.Levels = static_cast<uint8_t>(
				std::clamp(*static_cast<const int32_t *>(value), 1, static_cast<int32_t>(LOD_LEVELS))
			);
			ecs::WriteComponent(store, instance, lod);
			return true;
		};
		return property;
	}

	// `Material.Parameters`: the material's own values, encoded as
	// `MeshPart.MaterialParameters` is.
	PropertyDescriptor MaterialRefParametersProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("Parameters");
		property.Type = PropertyType::String;
		property.Size = sizeof(std::string);
		property.Kind = PropertyKind::Computed;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<MaterialRef>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const auto *material = store.Get<MaterialRef>(instance);
			if (material == nullptr) return false;
			SurfaceAppearance values;
			std::copy(
				std::begin(material->Parameters),
				std::end(material->Parameters),
				std::begin(values.MaterialParameters)
			);
			values.MaterialParameterMask = material->ParameterMask;
			*static_cast<std::string *>(out) = FormatMaterialParameters(values);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			SurfaceAppearance values;
			if (!ParseMaterialParameters(*static_cast<const std::string *>(value), values)) return false;
			return ecs::EditComponent<MaterialRef>(store, instance, [&](MaterialRef &material) {
				std::copy(
					std::begin(values.MaterialParameters),
					std::end(values.MaterialParameters),
					std::begin(material.Parameters)
				);
				material.ParameterMask = values.MaterialParameterMask;
				return true;
			});
		};
		return property;
	}

	// `MeshPart.MaterialParameters`: the set values as `index=value` pairs joined
	// by `;`. It is how the block saves and replicates; scripts use
	// `SetMaterialParameter`, which knows the names.
	PropertyDescriptor MaterialParametersProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("MaterialParameters");
		property.Type = PropertyType::String;
		property.Size = sizeof(std::string);
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceAppearance>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const SurfaceAppearance *appearance = store.Get<SurfaceAppearance>(instance);
			if (appearance == nullptr) return false;
			*static_cast<std::string *>(out) = FormatMaterialParameters(*appearance);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			return ecs::EditComponent<SurfaceAppearance>(store, instance, [&](SurfaceAppearance &appearance) {
				return ParseMaterialParameters(*static_cast<const std::string *>(value), appearance);
			});
		};
		return property;
	}

	template <class Held, class Value> Held MemberOwner(Value Held::*);

	// Packed PBR channels remain bytes in their component, but scripts carry
	// integers. Keeping that conversion here gives every binding the same
	// four-byte value and reserves 255 as the explicit "not packed" marker.
	template <auto Channel> PropertyDescriptor PackedPbrChannelProperty(const char *name) {
		using Held = decltype(MemberOwner(Channel));
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Int32;
		property.Size = sizeof(int32_t);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Held>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Held *held = store.Get<Held>(instance);
			if (held == nullptr) return false;
			*static_cast<int32_t *>(out) = held->*Channel;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const int32_t channel = *static_cast<const int32_t *>(value);
			if (channel < 0 || (channel > 3 && channel != 255)) return false;
			return ecs::EditComponent<Held>(store, instance, [&](Held &held) {
				held.*Channel = static_cast<uint8_t>(channel);
				return true;
			});
		};
		return property;
	}

	// A surface factor that refuses a value outside its range.
	template <auto Factor, int Minimum = 0, int Maximum = 1>
	PropertyDescriptor BoundedSurfaceFactorProperty(const char *name) {
		using Held = decltype(MemberOwner(Factor));
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Field;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Held>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const Held *held = store.Get<Held>(instance);
			if (held == nullptr) return false;
			*static_cast<float *>(out) = held->*Factor;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const float factor = *static_cast<const float *>(value);
			if (!std::isfinite(factor) || factor < float(Minimum) || factor > float(Maximum)) return false;
			return ecs::EditComponent<Held>(store, instance, [&](Held &held) {
				held.*Factor = factor;
				return true;
			});
		};
		return property;
	}

	PropertyDescriptor AutoLodStrategyProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("AutoLodStrategy");
		property.Type = PropertyType::Enum;
		property.EnumName = AutoMeshLodStrategyEnum();
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LODAuto>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const LODAuto *lod = store.Get<LODAuto>(instance);
			const size_t ordinal = lod != nullptr && lod->Strategy == LodStrategy::Reduced ? 1 : 0;
			*static_cast<core::Name *>(out) = ecs::EnumTable::MemberAt(AutoMeshLodStrategyEnum(), ordinal);
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(
					AutoMeshLodStrategyEnum(), *static_cast<const core::Name *>(value), ordinal
				)) {
				return false;
			}
			LODAuto lod;
			if (const LODAuto *existing = store.Get<LODAuto>(instance)) {
				lod = *existing;
			}
			lod.Strategy = ordinal == 0 ? LodStrategy::Decimated : LodStrategy::Reduced;
			ecs::WriteComponent(store, instance, lod);
			return true;
		};
		return property;
	}

	// `AutoLodEnabled`: whether this instance holds an automatic LOD policy.
	//
	// Presence is the switch, so a policy left at its defaults still saves and
	// still reaches descendants. False removes the row; the other `AutoLod*`
	// setters add one with defaults when they write.
	PropertyDescriptor AutoLodEnabledProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("AutoLodEnabled");
		property.Type = PropertyType::Bool;
		property.Size = sizeof(bool);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LODAuto>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			*static_cast<bool *>(out) = store.Get<LODAuto>(instance) != nullptr;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const bool enabled = *static_cast<const bool *>(value);
			if (enabled == (store.Get<LODAuto>(instance) != nullptr)) return true;
			if (enabled) {
				store.Set(instance, LODAuto{});
			} else {
				store.Remove<LODAuto>(instance);
			}
			return true;
		};
		return property;
	}

	// `LODHideDistance`: past this many world units the instance and its
	// descendants are not drawn. Zero or below removes the row, so a cleared
	// distance stops blocking an ancestor's.
	PropertyDescriptor LodHideDistanceProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("LODHideDistance");
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LODHider>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const LODHider *hider = store.Get<LODHider>(instance);
			*static_cast<float *>(out) = hider == nullptr ? 0.0f : hider->Distance;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const float distance = *static_cast<const float *>(value);
			if (std::isfinite(distance) && distance > 0.0f) {
				ecs::WriteComponent(store, instance, LODHider{distance});
			} else if (store.Get<LODHider>(instance) != nullptr) {
				store.Remove<LODHider>(instance);
			}
			return true;
		};
		return property;
	}

	// `AutoLodImpostorDistance`: where the coarsest mesh hands over to an impostor.
	// Zero removes the row, which leaves the distance to an ancestor's row or to
	// be worked out; anything below zero is minus one, never.
	PropertyDescriptor AutoLodImpostorDistanceProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("AutoLodImpostorDistance");
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<LODImpostor>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const LODImpostor *impostor = store.Get<LODImpostor>(instance);
			*static_cast<float *>(out) = impostor == nullptr ? 0.0f : impostor->Distance;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const float distance = *static_cast<const float *>(value);
			if (std::isfinite(distance) && distance != 0.0f) {
				ecs::WriteComponent(store, instance, LODImpostor{distance < 0.0f ? -1.0f : distance});
			} else if (store.Get<LODImpostor>(instance) != nullptr) {
				store.Remove<LODImpostor>(instance);
			}
			return true;
		};
		return property;
	}

	// One number of a part's `BreakLimits`. Setting the last one back to zero
	// removes the row, so a part that stands anything carries nothing.
	template <float BreakLimits::*Member> PropertyDescriptor BreakLimitProperty(const char *name) {
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Float;
		property.Size = sizeof(float);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<BreakLimits>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const BreakLimits *limits = store.Get<BreakLimits>(instance);
			*static_cast<float *>(out) = limits == nullptr ? 0.0f : limits->*Member;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const float wanted = *static_cast<const float *>(value);
			if (!std::isfinite(wanted) || wanted < 0.0f) return false;
			const BreakLimits *held = store.Get<BreakLimits>(instance);
			BreakLimits limits = held == nullptr ? BreakLimits{} : *held;
			limits.*Member = wanted;
			if (limits != BreakLimits{})
				ecs::WriteComponent(store, instance, limits);
			else if (held != nullptr)
				store.Remove<BreakLimits>(instance);
			return true;
		};
		return property;
	}

	template <size_t Slot, RenderEffectStage Stage>
	PropertyDescriptor RenderEffectNodeProperty(const char *name) {
		static_assert(Slot < MAX_RENDER_EFFECT_ATTACHMENTS);
		PropertyDescriptor property;
		property.Name = core::Name(name);
		property.Type = PropertyType::Name;
		property.Size = sizeof(core::Name);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<RenderEffects>()});
		property.Writes = property.Reads;
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const RenderEffects *effects = store.Get<RenderEffects>(instance);
			*static_cast<core::Name *>(out) =
				effects == nullptr ? core::Name{} : effects->Attachments[Slot].Node;
			return true;
		};
		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			RenderEffects effects;
			if (const RenderEffects *existing = store.Get<RenderEffects>(instance)) {
				effects = *existing;
			}
			RenderEffectAttachment &attachment = effects.Attachments[Slot];
			attachment.Node = *static_cast<const core::Name *>(value);
			attachment.Stage = Stage;
			attachment.Enabled = attachment.Node.IsValid();
			effects.Count = std::max<uint8_t>(effects.Count, static_cast<uint8_t>(Slot + 1));
			ecs::WriteComponent(store, instance, effects);
			return true;
		};
		return property;
	}

	// SurfaceSize: the texture a surface camera renders into.
	//
	// **Structural, because the component's presence is the query.** A
	// camera with no `SurfaceCamera` is an ordinary camera and a consumer
	// walks past it; setting a non-zero size is what makes it one that
	// renders to a texture, and setting a zero size takes it back.
	//
	// A `Vector2` rather than two properties: a width without a height is
	// half a target, and two writes means a frame where the two disagree.
	PropertyDescriptor SurfaceSizeProperty() {
		PropertyDescriptor property;
		property.Name = core::Name("SurfaceSize");
		property.Type = PropertyType::Vector3;
		property.Size = sizeof(core::Vector3);
		property.Kind = PropertyKind::Structural;
		property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<SurfaceCamera>()});
		property.Writes = property.Reads;

		// **A `Vector3` carrying two numbers**, because `PropertyType` has
		// no `Vector2` case and adding one is a decision about what userland
		// can hold rather than a detail this property gets to take. Z is
		// unused and reads back as zero, which is the honest shape - a
		// script that set it would find it ignored rather than silently
		// meaning something.
		property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
			const SurfaceCamera *surface = store.Get<SurfaceCamera>(instance);
			*static_cast<core::Vector3 *>(out) =
				surface == nullptr
					? core::Vector3::Zero
					: core::Vector3{
						  static_cast<float>(surface->Width), static_cast<float>(surface->Height), 0.0f
					  };
			return true;
		};

		property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
			const auto size = *static_cast<const core::Vector3 *>(value);

			if (size.X < 1.0f || size.Y < 1.0f) {
				// **The component is removed, and the write reports success.**
				// A script shrinking a mirror below one texel loses the
				// mirror, which is right and is indistinguishable from a
				// mirror that never worked.
				ENGINE_DEBUG(
					"surface size {}x{} is below one texel; the SurfaceCamera on {} is removed",
					size.X,
					size.Y,
					instance.Id
				);
				store.Remove<SurfaceCamera>(instance);
				return true;
			}

			// Clamped rather than refused. A texture larger than any device
			// allows fails at creation with a driver message nobody can act
			// on; sixteen thousand is past every limit worth having and
			// small enough to allocate.
			//
			// **Read-modify-write, so a resize keeps the rest of the
			// component.** A fresh `SurfaceCamera` here silently reset
			// `Face`, `Effect`, `TagFilter` and `ImageTransparency` on
			// every size edit - a mirror that lost its thermal grade the
			// moment somebody dragged its resolution.
			SurfaceCamera surface;
			if (const SurfaceCamera *existing = store.Get<SurfaceCamera>(instance)) {
				surface = *existing;
			}
			surface.Width = static_cast<uint16_t>(std::min(size.X, 16384.0f));
			surface.Height = static_cast<uint16_t>(std::min(size.Y, 16384.0f));
			ecs::WriteComponent(store, instance, surface);
			return true;
		};
		return property;
	}

	// What each property does, shown when Studio's name cell is hovered.
	// One table per declaring class, applied at the end of
	// `RegisterClassProperties`.
	constexpr ecs::PropertyDoc PV_INSTANCE_PROPERTY_DOCS[] = {
		{"CFrame", "Position and rotation in the world."},
		{"Position", "World position in metres; writing it keeps the rotation."},
		{"Orientation", "Rotation as Y-X-Z turns in degrees; writing it keeps the position."},
		{"PivotOffset", "Where the pivot handle sits, relative to this instance's own frame."},
	};

	constexpr ecs::PropertyDoc GPU_PARTICLE_FIELD_PROPERTY_DOCS[] = {
		{"Enabled", "Whether the field is simulated and drawn."},
		{"Source",
		 "The WeatherCompute whose rain, snow and hail this field draws, or the WeatherVortex that carries "
		 "its particles; empty for none."},
		{"SourceScale",
		 "Multiplier on the source's precipitation rates, or on a vortex's wind; negative acts as 0."},
		{"Layers", "Bit mask of the three particle groups that are drawn, 0 to 7."},
		{"RequestedCount", "Desired particle count, rounded to a supported preset up to fifty million."},
		{"Seed", "Seed that picks the particle layout."},
		{"Bounds", "Half size of the box particles recycle within, in metres, around the field."},
		{"VelocityResponse", "How fast particles follow the nearest vector field; 0 does not follow."},
		{"Definition", "Saved styles and spawn samples as encoded text; not scriptable."},
	};

	constexpr ecs::PropertyDoc BASE_PART_PROPERTY_DOCS[] = {
		{"Size", "Full size of the part's box in metres, for both drawing and collision."},
		{"CanCollide", "Whether contacts push other bodies; off still reports touches."},
		{"CanTouch", "Whether contacts with this part fire touch events."},
		{"CanQuery", "Whether raycasts, overlaps and shape casts can find this part."},
		{"AffordanceId", "Stable name gameplay systems use to find this part's affordance."},
		{"AffordanceKind", "Gameplay meaning of this part: Walkable, Climbable, Interactable or Cover."},
		{"AffordanceEnabled", "Whether the affordance takes part in queries."},
		{"Anchored", "Whether physics leaves the part in place."},
		{"Kinematic", "Moved by scripts or animation and pushes bodies without being pushed back."},
		{"Color", "Colour multiplied over whatever the surface produces."},
		{"Visible", "Whether the part is drawn at all; a hidden part still collides."},
		{"RenderFeatureEnableMask",
		 "Render feature bits this part requests over the world and camera. A part honours Emission, "
		 "Displacement, and ComputeEffects and PostProcessing for its own effect nodes; no other bit."},
		{"RenderFeatureDisableMask",
		 "Render feature bits this part refuses over the world and camera, of those a part honours; a "
		 "refusal beats a request of the same part."},
		{"ComputeEffectNode", "Render graph node run as a compute effect on this part; empty for none."},
		{"PostProcessEffectNode", "Render graph node run as a post-process effect on this part."},
		{"CollisionShape", "The shape the part collides as, separate from the mesh it draws."},
		{"Material",
		 "Material name that sets friction and bounce; the drawn look comes from MaterialInstance or a "
		 "Material child."},
		{"MaterialInstance",
		 "The Material this part is drawn with, which many parts can share; empty uses a Material child."},
		{"SurfaceName",
		 "Surface the game named itself with PhysicsService:SetSurface; replaces Material, and is empty "
		 "while Material holds the surface."},
		{"CollisionGeometry",
		 "Mesh the Hull, Mesh and Compound collision shapes use, placed and stretched as the part draws "
		 "MeshId; as authored on a part that draws no mesh."},
		{"CustomPhysicalProperties",
		 "Use Density, Friction and Elasticity instead of the material's values."},
		{"Density", "Kilograms per cubic metre, used with CustomPhysicalProperties."},
		{"Friction", "Friction coefficient, used with CustomPhysicalProperties."},
		{"Elasticity",
		 "Bounce, 0 for a dead stop to 1 for no energy lost, used with CustomPhysicalProperties."},
		{"LinearDamping", "Drag on movement, per second; 0 is a vacuum."},
		{"AngularDamping", "Drag on spin, per second; 0 is a vacuum."},
		{"CollisionDetection",
		 "How a fast part is kept from passing through things: Swept stops it there, Continuous bounces it "
		 "within the step, Discrete does not check."},
		{"BreakImpulse",
		 "Push from one other part that breaks this one, in newton seconds over one step; 0 stands any."},
		{"BreakStress",
		 "Force from everything touching or jointed to the part that breaks it once held for "
		 "BreakStressTime, in newtons; 0 stands any."},
		{"BreakStressTime", "Seconds BreakStress has to last."},
		{"Mass", "Mass in kilograms, read-only; 0 while anchored."},
		{"AlphaCutoff", "Texture alpha below which a fragment is cut out, 0 to 1."},
		{"AlphaMode", "How the colour texture's alpha is used: Overlay, Transparency, TintMask or Opaque."},
		{"SurfaceColor", "Surface tint separate from Color, which Overlay reveals the part colour under."},
		{"EmissiveTint", "Colour of the light the surface gives off."},
		{"EmissiveStrength", "How strongly the surface glows, 0 to 16."},
		{"ResampleMode", "Texture filtering: Default smooths, Pixelated keeps hard pixel edges."},
		{"Transparency", "How see-through the part is, 0 solid to 1 invisible; it still collides."},
		{"LocalTransparency", "Transparency added on this machine only; read-only, set by method."},
		{"CastShadow", "Whether the part casts shadows."},
		{"Locked", "Stops Studio clicks from selecting the part; nothing else changes."},
		{"CollisionGroup", "Registered collision group that decides which other groups it touches."},
	};

	constexpr ecs::PropertyDoc BREAK_GROUP_PROPERTY_DOCS[] = {
		{"AutoBreak", "Whether a piece pushed past its break limits comes off without a script asking."},
		{"DebrisLifetime", "Seconds a fallen piece stays in the world; 0 keeps it."},
		{"MaximumDebris", "Fallen pieces the group may have at once; further ones are removed instead."},
	};

	// Declared on Folder, Model and BasePart, and inherited by everything below.
	constexpr ecs::PropertyDoc INHERITED_LOD_PROPERTY_DOCS[] = {
		{"AutoLodEnabled", "Holds an automatic LOD policy that reaches every drawable below."},
		{"AutoLodStrategy", "How coarse levels are baked: Decimated, or Reduced, which keeps silhouettes."},
		{"AutoLodLevels", "Number of LOD levels including the base mesh, 1 to 4."},
		{"AutoLod1Ratio", "Share of source triangles baked into level 1, 0 to 1."},
		{"AutoLod2Ratio", "Share of source triangles baked into level 2, 0 to 1."},
		{"AutoLod3Ratio", "Share of source triangles baked into level 3, 0 to 1."},
		{"AutoLodTargetQuadArea", "Screen pixels per triangle the level picker aims for; 0 uses 4."},
		{"Lod1Distance", "Camera distance in metres that forces level 1; all three at 0 use the defaults."},
		{"Lod2Distance", "Camera distance in metres that forces level 2; all three at 0 use the defaults."},
		{"Lod3Distance", "Camera distance in metres that forces level 3; all three at 0 use the defaults."},
		{"LODHideDistance",
		 "Past this camera distance in metres, this and its descendants are not drawn; 0 never hides."},
		{"AutoLodImpostorDistance",
		 "Camera distance in metres past which a flat image stands in for the coarsest mesh; 0 works it "
		 "out, -1 never."},
	};

	constexpr ecs::PropertyDoc PART_PROPERTY_DOCS[] = {
		{"Shape", "Built-in shape drawn and collided: Ball, Block, Cylinder, Wedge or CornerWedge."},
	};

	constexpr ecs::PropertyDoc VECTOR_FIELD_2D_PROPERTY_DOCS[] = {
		{"Vector", "Constant XZ vector added at every point."},
		{"Bounds", "Half size of the field on X and Z in metres; 0 on an axis is unbounded."},
		{"Radial", "Outward strength that grows with distance from the centre; negative pulls in."},
		{"Tangential", "Orbiting strength that grows with distance from the centre."},
		{"Falloff", "Width of the fade at the bounds' edge, as a fraction of the field; 0 is a hard edge."},
		{"LocalSpace", "Whether the bounds and terms turn with the field's rotation."},
	};

	constexpr ecs::PropertyDoc VECTOR_FIELD_3D_PROPERTY_DOCS[] = {
		{"Vector", "Constant vector added at every point."},
		{"Bounds", "Half size of the field on each axis in metres; 0 on an axis is unbounded."},
		{"Axis", "Axis the tangential term orbits around."},
		{"Radial", "Outward strength that grows with distance from the centre; negative pulls in."},
		{"Tangential", "Orbiting strength around Axis."},
		{"Falloff", "Width of the fade at the bounds' edge, as a fraction of the field; 0 is a hard edge."},
		{"LocalSpace", "Whether the bounds and terms turn with the field's rotation."},
	};

	constexpr ecs::PropertyDoc STRING_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The text held, verbatim."},
	};

	constexpr ecs::PropertyDoc LOCALIZATION_TABLE_PROPERTY_DOCS[] = {
		{"Value", "The table's CSV text, held verbatim."},
	};

	constexpr ecs::PropertyDoc BOOL_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The true or false value held."},
	};

	constexpr ecs::PropertyDoc CFRAME_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The position and rotation held."},
	};

	constexpr ecs::PropertyDoc COLOR3_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The colour held."},
	};

	constexpr ecs::PropertyDoc INT_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The whole number held."},
	};

	constexpr ecs::PropertyDoc NUMBER_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The number held."},
	};

	constexpr ecs::PropertyDoc OBJECT_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The instance referenced, or empty."},
	};

	constexpr ecs::PropertyDoc RAY_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The ray held."},
	};

	constexpr ecs::PropertyDoc VECTOR3_VALUE_PROPERTY_DOCS[] = {
		{"Value", "The vector held."},
	};

	constexpr ecs::PropertyDoc MESH_PART_PROPERTY_DOCS[] = {
		{"MeshId", "Published mesh asset drawn; empty draws the default cube."},
		{"MaterialTexture0", "First texture slot an authored shader declares."},
		{"MaterialTexture1", "Second texture slot an authored shader declares."},
		{"MaterialParameters", "Shader values set on this part, as index=value pairs joined by semicolons."},
		{"Lod1MeshId", "Authored mesh for LOD level 1; empty uses the automatic one."},
		{"Lod2MeshId", "Authored mesh for LOD level 2; empty uses the automatic one."},
		{"Lod3MeshId", "Authored mesh for LOD level 3; empty uses the automatic one."},
		{"Lod1Ratio", "Share of source triangles baked into level 1, 0 to 1."},
		{"Lod2Ratio", "Share of source triangles baked into level 2, 0 to 1."},
		{"Lod3Ratio", "Share of source triangles baked into level 3, 0 to 1."},
		{"LodTargetQuadArea", "Screen pixels per triangle the level picker aims for; 0 uses 4."},
		{"LodBillboardTexture", "Authored texture drawn on a camera-facing quad at the last LOD level."},
		{"AutoLod1MeshId", "Baked mesh for automatic LOD level 1, written by the bake step."},
		{"AutoLod2MeshId", "Baked mesh for automatic LOD level 2, written by the bake step."},
		{"AutoLod3MeshId", "Baked mesh for automatic LOD level 3, written by the bake step."},
		{"AutoLodBillboardTexture", "Texture drawn on a camera-facing quad at the last automatic LOD level."},
		{"CustomLod1MeshId", "Authored mesh for LOD level 1; empty uses the automatic one."},
		{"CustomLod2MeshId", "Authored mesh for LOD level 2; empty uses the automatic one."},
		{"CustomLod3MeshId", "Authored mesh for LOD level 3; empty uses the automatic one."},
		{"CustomLod1Ratio", "Triangle share for level 1 over the automatic one; 0 inherits it."},
		{"CustomLod2Ratio", "Triangle share for level 2 over the automatic one; 0 inherits it."},
		{"CustomLod3Ratio", "Triangle share for level 3 over the automatic one; 0 inherits it."},
		{"CustomLodTargetQuadArea", "Pixels per triangle target over the automatic one; 0 inherits it."},
		{"CustomLodBillboardTexture",
		 "Authored texture drawn on a camera-facing quad at the last LOD level."},
		{"CustomLodLevels", "Number of levels in the authored ladder including the base mesh, 1 to 4."},
		{"TrianglesCount", "Triangles in the drawn mesh, read-only; 0 when the mesh is not catalogued."},
	};

	constexpr ecs::PropertyDoc SPAWN_LOCATION_PROPERTY_DOCS[] = {
		{"TeamColor", "Team colour whose players spawn here."},
		{"Neutral", "Lets players on no team, or another team, spawn here too."},
		{"Enabled", "Whether this is a spawn at all; off keeps the part."},
		{"Forced", "Wins over every other enabled pad, team or not."},
	};

	constexpr ecs::PropertyDoc CAMERA_PROPERTY_DOCS[] = {
		{"CFrame", "Position and rotation of the camera."},
		{"Position", "Camera position in metres; writing it keeps the rotation."},
		{"Orientation", "Camera rotation as Y-X-Z turns in degrees; writing it keeps the position."},
		{"FieldOfView", "Vertical view angle, in degrees. Perspective cameras only."},
		{"Projection", "Whether far things shrink (Perspective), keep their size, or lean (Oblique)."},
		{"OrthographicSize", "Height of the image in metres, for Orthographic and Oblique cameras."},
		{"ObliqueAngle", "The way depth leans on an Oblique image, in degrees up from its right edge."},
		{"ObliqueDepth", "How long a metre of depth is drawn on an Oblique image, in metres."},
		{"ObliqueDistance", "How far ahead an Oblique image does not lean, in metres."},
		{"ShowTags", "Tags this camera draws, separated by commas; empty draws everything."},
		{"HideTags", "Tags this camera leaves out, separated by commas; they win over ShowTags."},
		{"ViewportSize", "Pixel size of the image this camera is drawn into; zero until something draws it."},
		{"GroundReady",
		 "Whether all smooth ground in the last picture was there, as fine as the camera asks for."},
		{"GroundChunks", "Chunks of smooth ground in the last picture."},
		{"GroundFineWithin",
		 "Metres round the camera within which the smooth ground in its last picture is as fine as it gets. "
		 "Reaches 200 on a planet well before `GroundReady`."},
		{"GroundChunksWaiting",
		 "Chunks of smooth ground still on their way when the last picture was drawn."},
		{"CameraSubject", "The humanoid or instance the camera follows."},
		{"CameraType", "How the pose is driven; Scriptable leaves it entirely to scripts."},
		{"CameraSubjectAutomatic", "Whether the local player's character supplies CameraSubject."},
		{"NearPlaneZ", "Near clipping distance, in metres."},
		{"FarPlaneZ", "Far clipping distance, in metres."},
		{"MaxImageWidth", "Widest image the renderer may allocate for this camera, in pixels."},
		{"MaxImageHeight", "Tallest image the renderer may allocate for this camera, in pixels."},
		{"ImageWidth", "Fixed render width in pixels; 0 uses the host's width."},
		{"ImageHeight", "Fixed render height in pixels; 0 uses the host's height."},
		{"RenderFeatureEnableMask",
		 "Render feature bits this view requests over a refusal of the world. A SurfaceCamera's are not "
		 "used: a mirror is drawn as the view that looks into it."},
		{"RenderFeatureDisableMask",
		 "Render feature bits this view is drawn without; a refusal beats a request of the same camera. "
		 "MotionVectors, RayTracing, OcclusionCulling and TwoSided are not used."},
		{"SurfaceSize", "Size in pixels of the texture this camera renders into; X or Y below 1 stops it."},
	};

	constexpr ecs::PropertyDoc SURFACE_CAMERA_PROPERTY_DOCS[] = {
		{"ImageTransparency", "How much of the part shows through the image, 0 solid image to 1 none."},
		{"FPS", "Most redraws per second; 0 redraws every frame."},
		{"DoubleSided", "Whether the mirror also reflects for a viewer behind its face."},
		{"Face", "Which face of the parent part the camera projects off."},
		{"Effect", "Image grade applied where the pane shows the image, such as thermal."},
		{"TagFilter",
		 "Comma-separated tags an instance needs to appear in the image; empty draws everything."},
	};

	constexpr ecs::PropertyDoc ATTACHMENT_PROPERTY_DOCS[] = {
		{"CFrame", "Offset and rotation relative to the parent."},
		{"Position", "Offset from the parent in metres; writing it keeps the rotation."},
		{"WorldCFrame", "Position and rotation in the world, read-only."},
		{"WorldPosition", "Position in the world in metres, read-only."},
	};

	constexpr ecs::PropertyDoc MATERIAL_PROPERTY_DOCS[] = {
		{"MaterialId", "Published material asset under this Material's own values; empty for none."},
		{"Shader", "Shader that draws parts wearing this material; empty uses the engine's."},
		{"Keywords", "Comma-separated shader switches to turn on."},
		{"MaterialTexture0", "First texture slot the shader declares, over the asset's."},
		{"MaterialTexture1", "Second texture slot the shader declares, over the asset's."},
		{"Parameters", "Shader values over the asset's, as index=value pairs joined by semicolons."},
		{"ColorMap",
		 "Base colour texture multiplied by Color; empty uses the asset's, then the mesh's own textures."},
		{"NormalMap", "Normal map texture; empty uses the asset's, then the mesh's normals."},
		{"RoughnessMap", "Roughness texture; empty uses the asset's, then a constant."},
		{"MetalnessMap", "Metalness texture; empty uses the asset's, then a constant."},
		{"OcclusionMap", "Ambient occlusion texture; empty uses the asset's, then a constant."},
		{"HeightMap",
		 "Height texture used for a bounded parallax offset; empty uses the asset's, then the plain UVs."},
		{"EmissiveMap",
		 "Texture of the light the surface gives off, scaled by the part's EmissiveStrength; empty uses "
		 "the asset's."},
		{"PackedPbrMap",
		 "One texture holding several PBR channels, picked by the Packed*Channel properties; empty uses "
		 "the asset's."},
		{"PackedRoughnessChannel",
		 "PackedPbrMap channel holding roughness, 0 to 3; 255 uses the asset's, then none."},
		{"PackedOcclusionChannel",
		 "PackedPbrMap channel holding occlusion, 0 to 3; 255 uses the asset's, then none."},
		{"PackedHeightChannel",
		 "PackedPbrMap channel holding height, 0 to 3; 255 uses the asset's, then none."},
		{"PackedMetalnessChannel",
		 "PackedPbrMap channel holding metalness, 0 to 3; 255 uses the asset's, then none."},
		{"SpecularFactor", "Specular reflection strength, 0 to 1; 1, the default, uses the asset's."},
		{"TransmissionFactor",
		 "How much light passes through the surface, 0 to 1; 0, the default, uses the asset's."},
		{"IndexOfRefraction",
		 "How much light bends passing through the surface, 1 to 3; 1.5, the default, uses the asset's."},
		{"Thickness",
		 "Thickness of the volume light passes through, 0 to 1000; 0, the default, uses the asset's."},
		{"Scattering",
		 "How far light bleeds past the edge of shade and shines through thin parts, 0 to 1; 0, the default, "
		 "uses the asset's."},
		{"Sparkle",
		 "How many grains of the surface flash in the light and how brightly, 0 to 1; 0, the default, uses "
		 "the asset's."},
		{"SparkleGrains",
		 "Grains that lie across one copy of the maps, 1 to 8192; 512, the default, uses the asset's."},
		{"ScatterMap",
		 "Texture multiplied into Sparkle by its red and into Scattering by its green; empty uses the "
		 "asset's, then 1."},
	};

	constexpr ecs::PropertyDoc LIGHT_PROPERTY_DOCS[] = {
		{"Color", "Colour of the light."},
		{"Enabled", "Whether the light is on."},
		{"Shadows", "Requests shadows; the renderer may decline."},
		{"Brightness", "Light strength, 1 by default, 0 to 10000."},
		{"Range", "How far the light reaches in metres, a hard cutoff, 0 to 60."},
	};

	// Declared on both SpotLight and SurfaceLight.
	constexpr ecs::PropertyDoc SHAPED_LIGHT_PROPERTY_DOCS[] = {
		{"Angle", "Width of the light's cone, in degrees, 0 to 180."},
		{"Face", "Which face of the parent part the light shines out of."},
	};

	constexpr ecs::PropertyDoc HUMANOID_PROPERTY_DOCS[] = {
		{"RootPart", "The part this humanoid moves; empty moves the part it is on."},
		{"MoveDirection", "World direction walked on the last step, read-only."},
		{"Jump", "Whether a jump is requested for the next step."},
		{"SimulationTier", "Detail level the character is simulated at: Full, Reduced, Coarse or Dormant."},
		{"WalkSpeed", "Walking speed in metres per second."},
		{"SwimSpeed", "Swimming speed in metres per second; 0 swims at half of WalkSpeed."},
		{"CanSwim",
		 "Whether the character swims where water reaches its chest; false walks on the ground under it."},
		{"JumpPower", "Upward speed at take-off in metres per second."},
		{"HipHeight",
		 "How high the body is held, in metres: above standing on its legs for R6, from the ground to the "
		 "bottom of the root part for a rig that states one."},
		{"PlatformStand",
		 "Lets the character go as a loose body that falls and tumbles; false stands it up again."},
		{"Enabled", "Whether the controller may move the character."},
		{"AutoRotate", "Turns the body to face where it walks."},
		{"StepHeight", "Tallest ledge walked up without jumping, in metres."},
		{"MaxSlopeAngle", "Steepest ground stood on, in degrees from level."},
		{"GroundSnapDistance", "How far below the feet ground is still stood on, in metres."},
		{"GroundNormal",
		 "Normal of the ground stood on or slid down at the last step, read-only; straight up in the air."},
		{"ExternalVelocity", "Knockback in metres per second, decaying each step, read-only."},
		{"Health", "Life left, 0 to MaxHealth; 0 is dead."},
		{"MaxHealth", "Most life the humanoid can have; lowering it lowers Health too."},
		{"Grounded", "Whether the last step found ground under the feet, read-only."},
	};

	constexpr ecs::PropertyDoc TOOL_PROPERTY_DOCS[] = {
		{"Grip", "Where the handle sits relative to the hand's grip point."},
		{"Enabled", "Whether the tool can be used, by a click or by a script."},
		{"ManualActivationOnly", "Whether only Tool:Activate() uses the tool, so a click never does."},
	};

	// Declares the properties of every class `RegisterTree` registered.
	void RegisterClassProperties(const PartClasses &classes) {
		const ecs::ClassId pvInstance = classes.pvInstance;
		const ecs::ClassId vectorField2D = classes.vectorField2D;
		const ecs::ClassId vectorField3D = classes.vectorField3D;
		const ecs::ClassId gpuParticleFieldClass = classes.gpuParticleFieldClass;
		const ecs::ClassId basePart = classes.basePart;
		const ecs::ClassId spawnLocation = classes.spawnLocation;
		const ecs::ClassId toolClass = classes.toolClass;
		const ecs::ClassId meshPart = classes.meshPart;
		const ecs::ClassId cameraClass = classes.cameraClass;
		const ecs::ClassId surfaceCameraClass = classes.surfaceCameraClass;
		const ecs::ClassId soundClass = classes.soundClass;
		const ecs::ClassId attachmentClass = classes.attachmentClass;
		const ecs::ClassId materialClass = classes.materialClass;
		const ecs::ClassId humanoidClass = classes.humanoidClass;
		const ecs::ClassId lightClass = classes.lightClass;
		const ecs::ClassId spotLightClass = classes.spotLightClass;
		const ecs::ClassId surfaceLightClass = classes.surfaceLightClass;
		const ecs::ClassId stringValue = classes.stringValue;
		const ecs::ClassId localizationTable = classes.localizationTable;
		const ecs::ClassId boolValue = classes.boolValue;
		const ecs::ClassId cframeValue = classes.cframeValue;
		const ecs::ClassId color3Value = classes.color3Value;
		const ecs::ClassId intValue = classes.intValue;
		const ecs::ClassId numberValue = classes.numberValue;
		const ecs::ClassId objectValue = classes.objectValue;
		const ecs::ClassId vector3Value = classes.vector3Value;

		// --- properties, declared where the component arrives ------------
		//
		// Each on the class that first holds what it projects, so a derived
		// class inherits it and `Classes` merges base-first. Declaring them
		// all on `Part` would work today and would be wrong the moment a
		// second `BasePart` subclass exists.

		// Everything with a place in the world has these three, and all
		// three project one `Transform` - which is exactly the fan-out
		// v0.6's per-instance `.Changed` has to handle: one component write,
		// three property names observing it.
		// On `Instance`, because everything has a name and a place in the
		// tree.
		//
		// `Name` was special-cased in the Luau binding before this and
		// absent from the JavaScript one, which is exactly the drift a
		// declared property prevents: one declaration, both languages, and
		// it appears in the manifest like everything else. A Roblox script
		// sets `.Name`, so it has to be writable rather than readable.
		// `Name` and `Parent` are declared by `RegisterInstanceRoot` above.

		// **Computed rather than a member projection**, because `Position`
		// and `Orientation` are read-modify-writes over one `CFrame` and a
		// member pointer cannot express that: writing twelve bytes over the
		// front of a frame leaves a quaternion that no longer matches it.
		//
		// The reason this comment used to give was that an authored
		// placement has to move `PreviousTransform` with it, and that reason
		// was wrong - it breaks every scripted animation in the engine.
		// `PlaceInstance` carries the refutation and the fix.
		ecs::Classes::Computed(pvInstance, CFrameProperty());
		ecs::Classes::Computed(pvInstance, PositionProperty());
		ecs::Classes::Computed(pvInstance, OrientationProperty());

		// **Roblox's `PivotOffset`, on `PVInstance` rather than on
		// `BasePart`.** Roblox declares it on the latter; here the component
		// is on the former, and a `Model` - when there is one - wants the
		// same field for the same reason. Declaring it where the storage is
		// keeps one answer to "what has a pivot".
		ecs::Classes::Property<&Pivot::Offset>(pvInstance, "PivotOffset");

		ecs::Classes::Property<&GpuParticleField::Enabled>(gpuParticleFieldClass, "Enabled");
		ecs::Classes::Property<&GpuParticleSource::Source>(gpuParticleFieldClass, "Source");
		ecs::Classes::Property<&GpuParticleSource::Scale>(gpuParticleFieldClass, "SourceScale");
		ecs::Classes::Computed(gpuParticleFieldClass, GpuParticleLayersProperty());
		ecs::Classes::Property<&GpuParticleField::RequestedCount>(gpuParticleFieldClass, "RequestedCount");
		ecs::Classes::Property<&GpuParticleField::Seed>(gpuParticleFieldClass, "Seed");
		ecs::Classes::Property<&GpuParticleField::HalfExtent>(gpuParticleFieldClass, "Bounds");
		ecs::Classes::ClampedProperty<&GpuParticleField::VelocityResponse, 0.0f, 1000.0f>(
			gpuParticleFieldClass, "VelocityResponse"
		);
		ecs::PropertyDescriptor definition;
		definition.Name = core::Name("Definition");
		definition.Type = PropertyType::String;
		definition.Size = sizeof(std::string);
		definition.Scriptable = false;
		definition.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<GpuParticleField>()});
		definition.Writes = definition.Reads;
		definition.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) {
			const auto *field = store.Get<GpuParticleField>(instance);
			if (field == nullptr) return false;
			*static_cast<std::string *>(out) = GpuParticleDefinition(*field);
			return true;
		};
		definition.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) {
			const auto *field = store.Get<GpuParticleField>(instance);
			if (field == nullptr || (store.AdoptOnly() && !(ecs::Store::IsPredicted(instance) &&
															ecs::IsClientLocalInstance(store, instance))))
				return false;
			auto candidate = *field;
			if (!ReadGpuParticleDefinition(*static_cast<const std::string *>(value), candidate)) return false;
			store.Set(instance, std::move(candidate));
			return true;
		};
		ecs::Classes::Computed(gpuParticleFieldClass, definition);

		ecs::Classes::Computed(basePart, PartSizeProperty());
		ecs::Classes::Computed(basePart, CanCollideProperty());
		ecs::Classes::Computed(basePart, CanTouchProperty());
		ecs::Classes::Property<&Collider::CanQuery>(basePart, "CanQuery");
		ecs::Classes::Computed(
			basePart, AuthoredAffordanceProperty<&AuthoredAffordance::Id, PropertyType::Name>("AffordanceId")
		);
		ecs::Classes::Computed(
			basePart,
			AuthoredAffordanceProperty<&AuthoredAffordance::Kind, PropertyType::Enum>("AffordanceKind")
		);
		ecs::Classes::Computed(
			basePart,
			AuthoredAffordanceProperty<&AuthoredAffordance::Enabled, PropertyType::Bool>("AffordanceEnabled")
		);
		ecs::Classes::Computed(basePart, AnchoredProperty());
		ecs::Classes::Computed(basePart, KinematicProperty());

		// The plain fields. `Color` is a rename rather than a conversion -
		// `Visual::Tint` is what a script calls `Color`. What a part *feels*
		// like, `Surface::Material`, is `Material` and `SurfaceName` below.
		//
		// A script that restates the look of a thousand parts writes most of
		// them as they were. Every reader of `Visual` compares values, so such
		// a write is none.
		ecs::Classes::Property<&Visual::Tint>(basePart, "Color");
		ecs::Classes::Property<&Visual::Visible>(basePart, "Visible");
		ecs::Classes::Computed(
			basePart,
			RenderFeatureMaskProperty<Visual, &Visual::RenderFeatures, &RenderFeaturePolicy::Enable>(
				"RenderFeatureEnableMask"
			)
		);
		ecs::Classes::Computed(
			basePart,
			RenderFeatureMaskProperty<Visual, &Visual::RenderFeatures, &RenderFeaturePolicy::Disable>(
				"RenderFeatureDisableMask"
			)
		);
		ecs::Classes::Computed(
			basePart, RenderEffectNodeProperty<0, RenderEffectStage::Compute>("ComputeEffectNode")
		);
		ecs::Classes::Computed(
			basePart, RenderEffectNodeProperty<1, RenderEffectStage::PostProcess>("PostProcessEffectNode")
		);

		// --- what it is made of ---------------------------------------
		//
		// **Roblox spells this as one `PhysicalProperties` value and this
		// spells it as four fields.** The value type would need a
		// `PropertyType` of its own, a Luau userdata, a wire form and a
		// panel row that edits four numbers inside one cell - for a thing
		// every caller immediately takes apart again. Four properties are
		// four rows a panel already knows how to draw and four names a
		// script already knows how to set.
		//
		// `CustomPhysicalProperties` keeps Roblox's name because it is the
		// one an author looks for, and it is the switch: without it the
		// three below are ignored and the part feels like its material.
		// **What the part collides as, which nothing else on it says.** A
		// part is drawn at its `Bounds` and collides at its `Collider`, and
		// until v0.17 the second of those was unreachable from a script or
		// the properties panel at all - a box was the only collider a part
		// could ever have without a C++ call.
		ecs::Classes::Computed(basePart, CollisionShapeProperty());
		ecs::Classes::Computed(basePart, MaterialProperty());
		ecs::Classes::Computed(basePart, SurfaceNameProperty());
		ecs::Classes::Computed(classes.part, PartShapeProperty());
		ecs::Classes::Computed(basePart, CollisionGeometryProperty());

		ecs::Classes::Property<&PhysicsProperties::Custom>(basePart, "CustomPhysicalProperties");
		ecs::Classes::Property<&PhysicsProperties::Density>(basePart, "Density");
		ecs::Classes::Property<&PhysicsProperties::Friction>(basePart, "Friction");
		ecs::Classes::Property<&PhysicsProperties::Elasticity>(basePart, "Elasticity");

		// **Drag, under the names the integrator already reads.** A second
		// pair on `PhysicsProperties` would be two places to write one
		// number; these are `RigidBody`'s own fields.
		//
		// **Generated again since v0.15.** They were briefly hand-written to
		// answer a default for a part with no `RigidBody`, because an
		// anchored part had none and `print(part.LinearDamping)` raised
		// `could not read` on an ordinary part. `RigidBody` is on the class
		// now, so there is nothing to fall back to and the generated pair is
		// correct as it stands.
		ecs::Classes::Property<&RigidBody::LinearDamping>(basePart, "LinearDamping");
		ecs::Classes::Property<&RigidBody::AngularDamping>(basePart, "AngularDamping");
		ecs::Classes::Computed(
			basePart,
			EnumFieldProperty<RigidBody, &RigidBody::Detection, CollisionDetectionEnum>("CollisionDetection")
		);

		ecs::Classes::Computed(basePart, BreakLimitProperty<&BreakLimits::Impulse>("BreakImpulse"));
		ecs::Classes::Computed(basePart, BreakLimitProperty<&BreakLimits::Stress>("BreakStress"));
		ecs::Classes::Computed(basePart, BreakLimitProperty<&BreakLimits::StressSeconds>("BreakStressTime"));
		ecs::Classes::Property<&BreakGroup::Automatic>(classes.breakGroupClass, "AutoBreak");
		ecs::Classes::ClampedProperty<&BreakGroup::DebrisLifetime, 0.0f, 86400.0f>(
			classes.breakGroupClass, "DebrisLifetime"
		);
		ecs::Classes::Property<&BreakGroup::MaximumDebris>(classes.breakGroupClass, "MaximumDebris");

		ecs::Classes::Computed(basePart, MassProperty());

		// A zero bound axis is intentionally unbounded. The shared sampler
		// clamps outside a positive extent and turns `Falloff` into a fade
		// distance only when it is positive, keeping an authored hard edge exact.
		ecs::Classes::Property<&VectorField2D::Vector>(vectorField2D, "Vector");
		ecs::Classes::Property<&VectorField2D::HalfExtent>(vectorField2D, "Bounds");
		ecs::Classes::Property<&VectorField2D::Radial>(vectorField2D, "Radial");
		ecs::Classes::Property<&VectorField2D::Tangential>(vectorField2D, "Tangential");
		ecs::Classes::ClampedProperty<&VectorField2D::Falloff, 0.0f, 100000.0f>(vectorField2D, "Falloff");
		ecs::Classes::Property<&VectorField2D::LocalSpace>(vectorField2D, "LocalSpace");

		ecs::Classes::Property<&VectorField3D::Vector>(vectorField3D, "Vector");
		ecs::Classes::Property<&VectorField3D::HalfExtent>(vectorField3D, "Bounds");
		ecs::Classes::Property<&VectorField3D::Axis>(vectorField3D, "Axis");
		ecs::Classes::Property<&VectorField3D::Radial>(vectorField3D, "Radial");
		ecs::Classes::Property<&VectorField3D::Tangential>(vectorField3D, "Tangential");
		ecs::Classes::ClampedProperty<&VectorField3D::Falloff, 0.0f, 100000.0f>(vectorField3D, "Falloff");
		ecs::Classes::Property<&VectorField3D::LocalSpace>(vectorField3D, "LocalSpace");

		// **`Mesh` and `ColorMap` are not here, and that is v0.10's
		// correction.** `BasePart` is what `Part`, `MeshPart` and a future
		// `UnionOperation` *share*, and geometry loaded from a file is not
		// shared by any of them: a `Part` is one of six built-in shapes and
		// naming a mesh on it is a property that does nothing. Offering it
		// is worse than not having it - an author sets it, the part does not
		// change, and nothing says the class was the wrong one. `MeshId` is on
		// `MeshPart` below, and the maps are a `Material`'s.
		//
		// **The storage is unchanged and stays on `BasePart`.**
		// `SurfaceAppearance`'s own comment carries why: `client::
		// CollectInstances` is a batched parallel walk over a fixed
		// signature, and an optional column is precisely what that shape
		// cannot express. A dense column of mostly-invalid names is sixteen
		// bytes an entity and no branches - where a per-class component
		// would be a join per row per frame. What moved is the *vocabulary*,
		// which is what a properties panel and a script see.
		//
		// Every part is textured by the `Material` it wears, which is
		// what `scene/Materials.hpp` is for.

		// **The alpha pair stays on `BasePart`, and the asymmetry is
		// deliberate.** These say how the alpha of whatever is being sampled
		// is treated, and a plain `Part` samples something the moment it has
		// wears a `Material` - a cut-out material on a `Part` needs `Clip`
		// exactly as one on a `MeshPart` does. They are not *content*, which
		// is the line the two above fall on the far side of.
		ecs::Classes::ClampedProperty<&SurfaceAppearance::AlphaCutoff, 0.0f, 1.0f>(basePart, "AlphaCutoff");
		ecs::Classes::Computed(basePart, AlphaModeProperty());
		ecs::Classes::Property<&SurfaceAppearance::Colour>(basePart, "SurfaceColor");
		ecs::Classes::Property<&SurfaceAppearance::EmissiveTint>(basePart, "EmissiveTint");
		ecs::Classes::ClampedProperty<&SurfaceAppearance::EmissiveStrength, 0.0f, 16.0f>(
			basePart, "EmissiveStrength"
		);
		ecs::Classes::Computed(basePart, ResampleModeProperty());
		ecs::Classes::Computed(basePart, MaterialInstanceProperty());

		// **`Transparency` has a field to project onto now**, and it arrived
		// with the sorted pass that makes it mean something rather than
		// ahead of it. A float nothing draws is a field that lies, and it
		// would have sat in a snapshot and a delta being read by nobody.
		//
		// **Not clamped, deliberately.** It was, briefly. Roblox does not
		// clamp this either - `part.Transparency = 2` reads back as 2 - and
		// the reason to match is not fidelity for its own sake: a script that
		// drives a fade by arithmetic and reads the value back expects what
		// it wrote, and a property that silently rewrites its input is one an
		// author debugs by disbelieving their own assignment.
		//
		// The renderer is where the range has to hold, and that is a
		// different place from where it is authored. `SurfaceCamera::
		// ImageTransparency` below is still clamped because it is not
		// Roblox's property and has no such expectation to honour.
		ecs::Classes::Property<&Visual::Transparency>(basePart, "Transparency");

		// **Read-only through the table and never sent**, for
		// `LocalTransparencyProperty`'s and `scene::LocalTransparency`'s
		// own reasons.
		ecs::Classes::Computed(basePart, LocalTransparencyProperty());

		// **The third of the three, and they are three questions rather
		// than one.** `Visible` decides whether the part is submitted at
		// all, `Transparency` decides which pass it lands in, and this
		// decides whether it occludes the sun. `Visual::CastShadow` carries
		// the whole argument for why collapsing any two of them is wrong.
		ecs::Classes::Property<&Visual::CastShadow>(basePart, "CastShadow");

		// **The one property on a part that only an editor reads.** A
		// locked part still draws, still collides and is still reachable
		// from a script - what it refuses is a pointer pick, which is
		// `Visual::Locked`'s whole surface. Declared here rather than kept
		// in the editor because it is authoring data that has to survive a
		// save, which an editor-side set could not.
		ecs::Classes::Property<&Visual::Locked>(basePart, "Locked");

		// Every leaf spells the member `Value`, while the class table keeps
		// its script type exact. The two text leaves share one component
		// because both carry verbatim, non-interned text.
		for (const ecs::ClassId owner : {stringValue, localizationTable}) {
			ecs::Classes::Property<&TextContent::Value>(owner, "Value");
		}
		ecs::Classes::Property<&BoolValue::Value>(boolValue, "Value");
		ecs::Classes::Property<&CFrameValue::Value>(cframeValue, "Value");
		ecs::Classes::Property<&Color3Value::Value>(color3Value, "Value");
		ecs::Classes::Property<&IntValue::Value>(intValue, "Value");
		ecs::Classes::Property<&RayValue::Value>(ecs::Classes::Find(core::Name("RayValue")), "Value");
		ecs::Classes::Property<&NumberValue::Value>(numberValue, "Value");
		ecs::Classes::Property<&ObjectValue::Value>(objectValue, "Value");
		ecs::Classes::Property<&Vector3Value::Value>(vector3Value, "Value");

		// Which surface texture this part shows, or -1 for none. An `int32`
		// rather than a reference to the camera: the renderer indexes a
		// small fixed set, and a handle would have to be resolved back to an
		// index every frame for every part.

		// The last of the two that were named as gaps at v0.5. `Material` was
		// the other and is no longer a property of a part at all: it is an
		// instance under one - see the `Material` class below.
		ecs::Classes::Computed(basePart, CollisionGroupProperty());

		// The camera's own three. `FieldOfView` is **degrees**, because
		// Roblox's is and because `Orientation` already reproduces that same
		// split - the component stores radians and the conversion is where
		// the unit changes, which is the whole shape of a property here.
		// **Roblox's names, and since v0.10 the only names.** These were
		// aliases of `BasePart.Mesh` and `BasePart.ColorMap`; those are gone
		// - see the note where they used to be declared - so a mesh
		// reference is named on the one class that has one, and its maps on
		// the `Material` it wears. One spelling rather than two also ends the trap
		// `studio/Assets.hpp` warned about, where an alias missing from the
		// picker's table gave a plain text field on the name people use.
		//
		// They still project the components `BasePart` holds, which is a
		// storage decision and not a vocabulary one.
		ecs::Classes::Property<&Visual::Mesh>(meshPart, "MeshId");
		ecs::Classes::Property<&SurfaceAppearance::MaterialTexture0>(meshPart, "MaterialTexture0");
		ecs::Classes::Property<&SurfaceAppearance::MaterialTexture1>(meshPart, "MaterialTexture1");
		ecs::Classes::Computed(meshPart, MaterialParametersProperty());
		ecs::Classes::Computed(meshPart, LodMeshProperty<LODCustom, 1>("Lod1MeshId"));
		ecs::Classes::Computed(meshPart, LodMeshProperty<LODCustom, 2>("Lod2MeshId"));
		ecs::Classes::Computed(meshPart, LodMeshProperty<LODCustom, 3>("Lod3MeshId"));
		ecs::Classes::Computed(meshPart, LodRatioProperty<LODAuto, 1>("Lod1Ratio"));
		ecs::Classes::Computed(meshPart, LodRatioProperty<LODAuto, 2>("Lod2Ratio"));
		ecs::Classes::Computed(meshPart, LodRatioProperty<LODAuto, 3>("Lod3Ratio"));
		ecs::Classes::Computed(meshPart, LodTargetQuadAreaProperty<LODAuto>("LodTargetQuadArea"));
		ecs::Classes::Computed(meshPart, LodBillboardProperty<LODCustom>("LodBillboardTexture"));

		// Policy that may sit on any container or part and reaches every drawable
		// below it; `ResolveInheritedLod` decides which row applies. Mesh names and
		// billboards stay on `MeshPart`, because they belong to one base mesh.
		const ecs::ClassId folderClass = ecs::Classes::Find(core::Name("Folder"));
		for (auto property : {
				 AutoLodEnabledProperty(),
				 AutoLodStrategyProperty(),
				 LodLevelsProperty<LODAuto>("AutoLodLevels"),
				 LodRatioProperty<LODAuto, 1>("AutoLod1Ratio"),
				 LodRatioProperty<LODAuto, 2>("AutoLod2Ratio"),
				 LodRatioProperty<LODAuto, 3>("AutoLod3Ratio"),
				 LodTargetQuadAreaProperty<LODAuto>("AutoLodTargetQuadArea"),
				 LodDistanceProperty<1>("Lod1Distance"),
				 LodDistanceProperty<2>("Lod2Distance"),
				 LodDistanceProperty<3>("Lod3Distance"),
				 LodHideDistanceProperty(),
				 AutoLodImpostorDistanceProperty(),
			 }) {
			property.PropertiesTag = core::Name("LOD");
			for (const ecs::ClassId owner : {folderClass, classes.modelClass, basePart}) {
				ecs::Classes::Computed(owner, property);
			}
		}

		for (const auto &property : {
				 LodMeshProperty<LODAuto, 1>("AutoLod1MeshId"),
				 LodMeshProperty<LODAuto, 2>("AutoLod2MeshId"),
				 LodMeshProperty<LODAuto, 3>("AutoLod3MeshId"),
				 LodBillboardProperty<LODAuto>("AutoLodBillboardTexture"),
				 LodMeshProperty<LODCustom, 1>("CustomLod1MeshId"),
				 LodMeshProperty<LODCustom, 2>("CustomLod2MeshId"),
				 LodMeshProperty<LODCustom, 3>("CustomLod3MeshId"),
				 LodRatioProperty<LODCustom, 1>("CustomLod1Ratio"),
				 LodRatioProperty<LODCustom, 2>("CustomLod2Ratio"),
				 LodRatioProperty<LODCustom, 3>("CustomLod3Ratio"),
				 LodTargetQuadAreaProperty<LODCustom>("CustomLodTargetQuadArea"),
				 LodBillboardProperty<LODCustom>("CustomLodBillboardTexture"),
				 LodLevelsProperty<LODCustom>("CustomLodLevels"),
			 }) {
			ecs::Classes::Computed(meshPart, property);
		}

		// Mesh metadata belongs to MeshPart, not every BasePart.
		ecs::Classes::Computed(meshPart, TrianglesCountProperty());

		// The spawn's three, and every one of them has a reader in
		// `scene::FindSpawn`. That is the bar `docs/DEFERRED.md` D00119 set
		// for this class existing at all: a property nothing acts on reads
		// as decided, which is what kept `Player.Team` out of the tree for
		// eight versions.
		//
		// **`TeamColor` is Roblox's spelling and the storage is British**,
		// which is `Visual::Tint` reaching a script as `Color` - the
		// vocabulary crosses and the field name does not.
		ecs::Classes::Property<&SpawnLocation::TeamColour>(spawnLocation, "TeamColor");
		ecs::Classes::Property<&SpawnLocation::Neutral>(spawnLocation, "Neutral");
		ecs::Classes::Property<&SpawnLocation::Enabled>(spawnLocation, "Enabled");

		// **Not a Roblox property, and named so it reads as one anyway.**
		// Roblox has no way to say "spawn here specifically" - the closest
		// is turning every other pad off - so this is an addition rather
		// than a match. `SpawnLocation::Forced` carries the argument.
		ecs::Classes::Property<&SpawnLocation::Forced>(spawnLocation, "Forced");

		// Local cameras may be scripted without granting writes to replicated eyes.
		for (auto property :
			 {CFrameProperty(), PositionProperty(), OrientationProperty(), FieldOfViewProperty()}) {
			property.PredictedWritable = true;
			ecs::Classes::Computed(cameraClass, property);
		}
		ecs::Classes::Computed(cameraClass, CameraSubjectProperty());
		ecs::Classes::Computed(cameraClass, CameraTypeProperty());
		ecs::Classes::Computed(cameraClass, CameraProjectionProperty());
		// A height of zero, or an infinite one, sees nothing at all.
		ecs::Classes::ClampedProperty<&Camera::OrthographicSize, 0.001f, 1.0e6f>(
			cameraClass, "OrthographicSize"
		);
		ecs::Classes::Computed(cameraClass, ObliqueAngleProperty());
		ecs::Classes::ClampedProperty<&Camera::ObliqueDepth, 0.0f, 4.0f>(cameraClass, "ObliqueDepth");
		ecs::Classes::Property<&Camera::ObliqueDistance>(cameraClass, "ObliqueDistance");
		ecs::Classes::Computed(cameraClass, ShowTagsProperty());
		ecs::Classes::Computed(cameraClass, HideTagsProperty());
		ecs::Classes::Computed(cameraClass, CameraSubjectAutomaticProperty());
		ecs::Classes::Computed(cameraClass, ViewportSizeProperty());
		ecs::Classes::Computed(cameraClass, GroundReadyProperty());
		ecs::Classes::Computed(cameraClass, GroundFineWithinProperty());
		ecs::Classes::Computed(cameraClass, GroundChunksProperty());
		ecs::Classes::Computed(cameraClass, GroundChunksWaitingProperty());
		ecs::Classes::Property<&Camera::NearPlane>(cameraClass, "NearPlaneZ");
		ecs::Classes::Property<&Camera::FarPlane>(cameraClass, "FarPlaneZ");
		ecs::Classes::Property<&Camera::MaxImageWidth>(cameraClass, "MaxImageWidth");
		ecs::Classes::Property<&Camera::MaxImageHeight>(cameraClass, "MaxImageHeight");
		ecs::Classes::Property<&Camera::ImageWidth>(cameraClass, "ImageWidth");
		ecs::Classes::Property<&Camera::ImageHeight>(cameraClass, "ImageHeight");
		ecs::Classes::Computed(
			cameraClass,
			RenderFeatureMaskProperty<Camera, &Camera::RenderFeatures, &RenderFeaturePolicy::Enable>(
				"RenderFeatureEnableMask"
			)
		);
		ecs::Classes::Computed(
			cameraClass,
			RenderFeatureMaskProperty<Camera, &Camera::RenderFeatures, &RenderFeaturePolicy::Disable>(
				"RenderFeatureDisableMask"
			)
		);
		ecs::Classes::Computed(cameraClass, SurfaceSizeProperty());

		// The surface camera's four. `SurfaceSize` above is inherited, so a
		// `SurfaceCamera` can still be resized like any other.
		ecs::Classes::ClampedProperty<&SurfaceCamera::ImageTransparency, 0.0f, 1.0f>(
			surfaceCameraClass, "ImageTransparency"
		);

		// **How often the surface may redraw, and zero is uncapped.** A
		// plain property rather than a clamped one: a ceiling here would be
		// a second opinion about what a display can do, and the floor is
		// already meaningful - see `SurfaceCamera::FPS`. A negative value
		// is refused where it is read rather than where it is written, so
		// a script that computes one gets the uncapped behaviour instead of
		// a surface that never draws again.
		ecs::Classes::Property<&SurfaceCamera::FPS>(surfaceCameraClass, "FPS");
		ecs::Classes::Property<&SurfaceCamera::DoubleSided>(surfaceCameraClass, "DoubleSided");
		ecs::Classes::Computed(surfaceCameraClass, FaceProperty());
		ecs::Classes::Computed(surfaceCameraClass, SurfaceEffectProperty());
		ecs::Classes::Computed(surfaceCameraClass, TagFilterProperty());

		RegisterSoundProperties(soundClass, ecs::Classes::Find(core::Name("SoundGroup")));

		// The attachment's four. `CFrame` is the authored local offset and
		// carries the same name a `PVInstance`'s does - which is correct
		// rather than a collision: on both classes it means "where this thing
		// is, in the terms that thing is placed in", and an attachment is
		// placed relative to its parent.
		ecs::Classes::Property<&Attachment::Frame>(attachmentClass, "CFrame");
		ecs::Classes::Computed(attachmentClass, AttachmentPositionProperty());
		ecs::Classes::Computed(attachmentClass, WorldCFrameProperty());
		ecs::Classes::Computed(attachmentClass, WorldPositionProperty());

		// The material's one. **`MaterialId` rather than `Material`**, which
		// is this tree's spelling for "a name that is an asset" - `MeshId`,
		// `SoundId` - and is what puts the studio's content
		// picker on it rather than a bare text field, through
		// `studio::ContentKindOfProperty`. Calling it `Material` on a class
		// called `Material` would also read as a self-reference at every call
		// site: `material.Material = ...`.
		ecs::Classes::Property<&MaterialRef::Asset>(materialClass, "MaterialId");

		// **Which shader draws it, and `Shader` rather than `ShaderId`.**
		// The `...Id` spelling above marks a name a *publisher* owns, which
		// is what puts the content picker on it - and this name is not one:
		// it may be a `ShaderScript` sitting in the same world, or a shader
		// the engine ships and no manifest lists. `scene/Shaders.hpp` is the
		// resolution order and why it is that way round.
		ecs::Classes::Property<&MaterialRef::Shader>(materialClass, "Shader");
		ecs::Classes::Property<&MaterialRef::Keywords>(materialClass, "Keywords");
		ecs::Classes::Property<&MaterialRef::MaterialTexture0>(materialClass, "MaterialTexture0");
		ecs::Classes::Property<&MaterialRef::MaterialTexture1>(materialClass, "MaterialTexture1");
		ecs::Classes::Computed(materialClass, MaterialRefParametersProperty());

		// The maps, channels and factors every part wearing it is drawn with.
		ecs::Classes::Property<&MaterialRef::ColourMap>(materialClass, "ColorMap");
		ecs::Classes::Property<&MaterialRef::NormalMap>(materialClass, "NormalMap");
		ecs::Classes::Property<&MaterialRef::RoughnessMap>(materialClass, "RoughnessMap");
		ecs::Classes::Property<&MaterialRef::MetalnessMap>(materialClass, "MetalnessMap");
		ecs::Classes::Property<&MaterialRef::OcclusionMap>(materialClass, "OcclusionMap");
		ecs::Classes::Property<&MaterialRef::HeightMap>(materialClass, "HeightMap");
		ecs::Classes::Property<&MaterialRef::EmissiveMap>(materialClass, "EmissiveMap");
		ecs::Classes::Property<&MaterialRef::PackedPbrMap>(materialClass, "PackedPbrMap");
		ecs::Classes::Computed(
			materialClass, PackedPbrChannelProperty<&MaterialRef::RoughnessChannel>("PackedRoughnessChannel")
		);
		ecs::Classes::Computed(
			materialClass, PackedPbrChannelProperty<&MaterialRef::OcclusionChannel>("PackedOcclusionChannel")
		);
		ecs::Classes::Computed(
			materialClass, PackedPbrChannelProperty<&MaterialRef::HeightChannel>("PackedHeightChannel")
		);
		ecs::Classes::Computed(
			materialClass, PackedPbrChannelProperty<&MaterialRef::MetalnessChannel>("PackedMetalnessChannel")
		);
		ecs::Classes::Computed(
			materialClass, BoundedSurfaceFactorProperty<&MaterialRef::SpecularFactor>("SpecularFactor")
		);
		ecs::Classes::Computed(
			materialClass,
			BoundedSurfaceFactorProperty<&MaterialRef::TransmissionFactor>("TransmissionFactor")
		);
		ecs::Classes::Computed(
			materialClass,
			BoundedSurfaceFactorProperty<&MaterialRef::IndexOfRefraction, 1, 3>("IndexOfRefraction")
		);
		ecs::Classes::Computed(
			materialClass, BoundedSurfaceFactorProperty<&MaterialRef::Thickness, 0, 1000>("Thickness")
		);
		ecs::Classes::Property<&MaterialRef::ScatterMap>(materialClass, "ScatterMap");
		ecs::Classes::Computed(
			materialClass, BoundedSurfaceFactorProperty<&MaterialRef::Scattering>("Scattering")
		);
		ecs::Classes::Computed(materialClass, BoundedSurfaceFactorProperty<&MaterialRef::Sparkle>("Sparkle"));
		ecs::Classes::Computed(
			materialClass, BoundedSurfaceFactorProperty<&MaterialRef::SparkleGrains, 1, 8192>("SparkleGrains")
		);

		// The light's shared properties. Type-specific controls are declared on
		// the two classes that consume them, so a point light never offers an
		// angle or face that it cannot use.
		ecs::Classes::Property<&Light::Colour>(lightClass, "Color");
		ecs::Classes::Property<&Light::Enabled>(lightClass, "Enabled");
		ecs::Classes::Property<&Light::Shadows>(lightClass, "Shadows");

		// Clamped, because all three are quantities with an obvious nearest
		// meaning outside their range - `ClampedProperty`'s own argument. The
		// brightness ceiling is Roblox's; the range ceiling is the one past
		// which a forward renderer's light culling stops rejecting anything.
		ecs::Classes::ClampedProperty<&Light::Brightness, 0.0f, 10000.0f>(lightClass, "Brightness");
		ecs::Classes::ClampedProperty<&Light::Range, 0.0f, 60.0f>(lightClass, "Range");
		for (const ecs::ClassId shaped : {spotLightClass, surfaceLightClass}) {
			ecs::Classes::ClampedProperty<&Light::Angle, 0.0f, 180.0f>(shaped, "Angle");
			ecs::Classes::Computed(shaped, LightFaceProperty());
		}

		// The humanoid's movement fields. Nothing here is a doubled
		// half-extent or an angle in the wrong unit, so there is no conversion
		// to write and no place for one to be wrong in one direction.
		//
		// **`MoveDirection` is the step's output and `Jump` is intent.** A
		// script steers through `Humanoid:Move` and `Humanoid.Jump`, which write
		// `CharacterIntent` under a lease, so a player's input and a script
		// never both write one field.
		// The root reference makes sibling humanoid rigs portable and cloneable.
		ecs::Classes::Computed(humanoidClass, HumanoidRootPartProperty());
		ecs::Classes::Computed(humanoidClass, MoveDirectionProperty());
		ecs::Classes::Computed(humanoidClass, JumpProperty());
		ecs::Classes::Computed(humanoidClass, SimulationTierProperty());
		ecs::Classes::ClampedProperty<&Humanoid::WalkSpeed, 0.0f, 1000.0f>(humanoidClass, "WalkSpeed");
		ecs::Classes::ClampedProperty<&Humanoid::SwimSpeed, 0.0f, 1000.0f>(humanoidClass, "SwimSpeed");
		ecs::Classes::Property<&Humanoid::CanSwim>(humanoidClass, "CanSwim");
		ecs::Classes::ClampedProperty<&Humanoid::JumpSpeed, 0.0f, 1000.0f>(humanoidClass, "JumpPower");
		ecs::Classes::Computed(humanoidClass, HipHeightProperty());
		ecs::Classes::Computed(humanoidClass, PlatformStandProperty());
		ecs::Classes::Property<&Humanoid::Enabled>(humanoidClass, "Enabled");
		ecs::Classes::Property<&Humanoid::AutoRotate>(humanoidClass, "AutoRotate");

		// The three geometric limits `physics::MoveCharacter` applies, so a
		// forked motor keeps them. A step no taller than the capsule and a
		// slope short of a wall are the meaningful ranges.
		ecs::Classes::ClampedProperty<&Humanoid::StepHeight, 0.0f, 100.0f>(humanoidClass, "StepHeight");
		ecs::Classes::ClampedProperty<&Humanoid::MaxSlopeAngle, 0.0f, 89.0f>(humanoidClass, "MaxSlopeAngle");
		ecs::Classes::ClampedProperty<&Humanoid::GroundSnapDistance, 0.0f, 100.0f>(
			humanoidClass, "GroundSnapDistance"
		);
		ecs::Classes::Computed(
			humanoidClass, HumanoidCommittedVector("GroundNormal", &Humanoid::GroundNormal)
		);
		ecs::Classes::Computed(
			humanoidClass, HumanoidCommittedVector("ExternalVelocity", &Humanoid::ExternalVelocity)
		);

		// **The two that decide whether a character is alive**, and both are
		// written conversions because each is clamped against the other. See
		// `HealthProperty` for why they are writable at all - the replica
		// refusal that answers "may a client set its own health" lives in
		// `Store::SetProperty` and covers every property here, so a second
		// answer declared on this one would be the copy that drifts.
		ecs::Classes::Computed(humanoidClass, HealthProperty());
		ecs::Classes::Computed(humanoidClass, MaxHealthProperty());

		// **Read-only, because it is what the world found rather than what an
		// author wants.** A script setting `Grounded` would be telling the
		// controller a lie it acts on immediately - the jump would fire in
		// mid-air, which is the exploit this flag exists to gate.
		ecs::Classes::Computed(humanoidClass, GroundedProperty());

		// The tool's hold. **`Grip` and not `GripPos`/`GripForward`/the rest
		// of Roblox's six**, because those are the same `CFrame` taken apart
		// into a position and three basis vectors - six properties writing
		// one field, five of which are a rotation somebody has to keep
		// orthogonal by hand. A `CFrame` is a declared property type here and
		// `Attachment.CFrame` already crosses as one.
		ecs::Classes::Property<&Tool::Grip>(toolClass, "Grip");
		ecs::Classes::Property<&Tool::Enabled>(toolClass, "Enabled");
		ecs::Classes::Property<&Tool::ManualActivationOnly>(toolClass, "ManualActivationOnly");

		ecs::Classes::Document(pvInstance, PV_INSTANCE_PROPERTY_DOCS);
		ecs::Classes::Document(gpuParticleFieldClass, GPU_PARTICLE_FIELD_PROPERTY_DOCS);
		ecs::Classes::Document(basePart, BASE_PART_PROPERTY_DOCS);
		for (const ecs::ClassId owner : {folderClass, classes.modelClass, basePart}) {
			ecs::Classes::Document(owner, INHERITED_LOD_PROPERTY_DOCS);
		}
		ecs::Classes::Document(classes.part, PART_PROPERTY_DOCS);
		ecs::Classes::Document(classes.breakGroupClass, BREAK_GROUP_PROPERTY_DOCS);
		ecs::Classes::Document(vectorField2D, VECTOR_FIELD_2D_PROPERTY_DOCS);
		ecs::Classes::Document(vectorField3D, VECTOR_FIELD_3D_PROPERTY_DOCS);
		ecs::Classes::Document(stringValue, STRING_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(localizationTable, LOCALIZATION_TABLE_PROPERTY_DOCS);
		ecs::Classes::Document(boolValue, BOOL_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(cframeValue, CFRAME_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(color3Value, COLOR3_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(intValue, INT_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(numberValue, NUMBER_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(objectValue, OBJECT_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(vector3Value, VECTOR3_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(ecs::Classes::Find(core::Name("RayValue")), RAY_VALUE_PROPERTY_DOCS);
		ecs::Classes::Document(meshPart, MESH_PART_PROPERTY_DOCS);
		ecs::Classes::Document(spawnLocation, SPAWN_LOCATION_PROPERTY_DOCS);
		ecs::Classes::Document(cameraClass, CAMERA_PROPERTY_DOCS);
		ecs::Classes::Document(surfaceCameraClass, SURFACE_CAMERA_PROPERTY_DOCS);
		ecs::Classes::Document(attachmentClass, ATTACHMENT_PROPERTY_DOCS);
		ecs::Classes::Document(materialClass, MATERIAL_PROPERTY_DOCS);
		ecs::Classes::Document(lightClass, LIGHT_PROPERTY_DOCS);
		for (const ecs::ClassId shaped : {spotLightClass, surfaceLightClass}) {
			ecs::Classes::Document(shaped, SHAPED_LIGHT_PROPERTY_DOCS);
		}
		ecs::Classes::Document(humanoidClass, HUMANOID_PROPERTY_DOCS);
		ecs::Classes::Document(toolClass, TOOL_PROPERTY_DOCS);
	}

}
