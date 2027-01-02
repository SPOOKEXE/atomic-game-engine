#include "../PropertyTags.hpp"
#include "LightingProviders.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace engine::scene {
	namespace {
		const core::Name &RaytraceModeEnum() {
			static const core::Name name("RaytraceMode");
			return name;
		}
		const core::Name &RaytraceResolutionEnum() {
			static const core::Name name("RaytraceResolution");
			return name;
		}
		const core::Name &RaytraceProfileEnum() {
			static const core::Name name("RaytraceProfile");
			return name;
		}
		const core::Name &RaytraceUpscalerEnum() {
			static const core::Name name("RaytraceUpscaler");
			return name;
		}

		// The file is the object representation, so no byte of it may be padding.
		static_assert(sizeof(RaytraceOptions) == 9 * sizeof(float) + 9 * sizeof(int32_t) + 12);

		using Options = RaytraceOptions;

		// The settings a property of `instance` is about. On Lighting they may be an old
		// child's, or not there yet.
		template <bool OnLighting> const Options *Held(const ecs::Store &store, ecs::Entity instance) {
			return store.Get<Options>(OnLighting ? RaytraceOptionsHolder(store, instance) : instance);
		}

		// Edits the settings a property of `instance` is about. Lighting gets its own with the
		// first edit that changes one.
		template <bool OnLighting, class Edit>
		bool Change(ecs::Store &store, ecs::Entity instance, Edit &&edit) {
			const ecs::Entity holder = OnLighting ? RaytraceOptionsHolder(store, instance) : instance;
			const Options *held = store.Get<Options>(holder);
			if (held == nullptr && !OnLighting) return false;
			const Options before = held == nullptr ? Options{} : *held;
			Options next = before;
			edit(next);
			if (next != before) store.Set(holder, next);
			return true;
		}

		// One setting, as a property of the old class or of Lighting. A number is kept in range,
		// and one that is not finite is refused. An enum crosses as its member's name.
		template <auto Member, bool OnLighting, const core::Name &(*EnumName)() = nullptr>
		ecs::PropertyDescriptor Setting() {
			using Value = std::remove_cvref_t<decltype(std::declval<Options &>().*Member)>;
			ecs::PropertyDescriptor property;
			// The first write to Lighting adds the component.
			property.Kind = OnLighting ? ecs::PropertyKind::Structural : ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Options>()});
			property.Writes = property.Reads;
			if constexpr (std::is_enum_v<Value>) {
				property.Type = ecs::PropertyType::Enum;
				property.EnumName = EnumName();
				property.Size = sizeof(core::Name);
			} else {
				static_assert(
					std::is_same_v<Value, float> || std::is_same_v<Value, int32_t> ||
					std::is_same_v<Value, bool>
				);
				property.Type = std::is_same_v<Value, float>	 ? ecs::PropertyType::Float
								: std::is_same_v<Value, int32_t> ? ecs::PropertyType::Int32
																 : ecs::PropertyType::Bool;
				property.Size = sizeof(Value);
			}
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Options *held = Held<OnLighting>(store, instance);
				if (held == nullptr && !OnLighting) return false;
				const Value value = held == nullptr ? Options{}.*Member : held->*Member;
				if constexpr (std::is_enum_v<Value>)
					*static_cast<core::Name *>(out) =
						ecs::EnumTable::MemberAt(EnumName(), static_cast<size_t>(value));
				else
					*static_cast<Value *>(out) = value;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				Options ranged;
				if constexpr (std::is_enum_v<Value>) {
					size_t ordinal = 0;
					if (!ecs::EnumTable::OrdinalOf(
							EnumName(), *static_cast<const core::Name *>(value), ordinal
						))
						return false;
					ranged.*Member = static_cast<Value>(ordinal);
				} else {
					ranged.*Member = *static_cast<const Value *>(value);
					if constexpr (std::is_same_v<Value, float>)
						if (!std::isfinite(ranged.*Member)) return false;
				}
				ranged = ClampedRaytraceOptions(ranged);
				return Change<OnLighting>(store, instance, [&](Options &options) {
					options.*Member = ranged.*Member;
				});
			};
			return property;
		}

		// `Lighting.RaytraceProfile`: all the settings as one choice.
		ecs::PropertyDescriptor ProfileProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("RaytraceProfile");
			property.Type = ecs::PropertyType::Enum;
			property.EnumName = RaytraceProfileEnum();
			property.Size = sizeof(core::Name);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<Options>()});
			property.Writes = property.Reads;
			// A document keeps the settings, so that a world looks the same after a profile changes.
			property.DocumentWritable = false;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Options *held = Held<true>(store, instance);
				const RaytraceProfile profile = RaytraceProfileOf(held == nullptr ? Options{} : *held);
				*static_cast<core::Name *>(out) =
					ecs::EnumTable::MemberAt(RaytraceProfileEnum(), static_cast<size_t>(profile));
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				size_t ordinal = 0;
				if (!ecs::EnumTable::OrdinalOf(
						RaytraceProfileEnum(), *static_cast<const core::Name *>(value), ordinal
					))
					return false;
				return Change<true>(store, instance, [&](Options &options) {
					options = WithRaytraceProfile(options, static_cast<RaytraceProfile>(ordinal));
				});
			};
			return property;
		}

		bool Hybrid(const Options &options) {
			return options.Mode == RaytraceMode::Hybrid;
		}

		// Whether a setting does anything with the others as they are, for `Applies`.
		template <bool (*When)(const Options &)>
		bool AppliesWhen(const ecs::Store &store, ecs::Entity instance) {
			const Options *held = Held<true>(store, instance);
			return held != nullptr && held->Enabled && When(*held);
		}

		constexpr std::string_view LIGHTING_PREFIX = "Raytrace";
		// The groups Studio shows on Lighting: what most games set, and the rest.
		constexpr std::string_view COMMON = "Ray Tracing", DETAIL = "Ray Tracing Details";

		struct SettingRow {
			// As Lighting spells it. The old class has it without the prefix.
			std::string_view Name;
			ecs::PropertyDescriptor Property;
			bool (*Applies)(const ecs::Store &store, ecs::Entity instance);
			std::string_view Group;
			std::string_view Description;
		};

		// Every setting, in the order Studio shows them.
		template <bool OnLighting> std::vector<SettingRow> Settings() {
#define APPLIES(Rule) AppliesWhen<[]([[maybe_unused]] const Options &rays) { return Rule; }>
			return {
				{"RaytraceEnabled",
				 Setting<&Options::Enabled, OnLighting>(),
				 nullptr,
				 COMMON,
				 "Whether rays light the world. Off keeps the other settings for later. A player's own "
				 "Lighting.RenderingProfile goes before them."},
				{"RaytraceMode",
				 Setting<&Options::Mode, OnLighting, RaytraceModeEnum>(),
				 APPLIES(true),
				 COMMON,
				 "Hybrid traces the parts the settings below name and rasterises the rest. PathTraced "
				 "follows paths for all of the light, at the size, rays and bounces of the global "
				 "illumination."},
				{"RaytraceBounces",
				 Setting<&Options::Bounces, OnLighting>(),
				 APPLIES(true),
				 COMMON,
				 "How many more surfaces light may come off after the first, 1 to 8."},
				{"RaytraceShadows",
				 Setting<&Options::Shadows, OnLighting, RaytraceResolutionEnum>(),
				 APPLIES(Hybrid(rays)),
				 COMMON,
				 "The size the sun's shadows are traced at; Off uses shadow maps. Hybrid only."},
				{"RaytraceGlobalIllumination",
				 Setting<&Options::GlobalIllumination, OnLighting, RaytraceResolutionEnum>(),
				 APPLIES(true),
				 COMMON,
				 "The size light off the surroundings is traced at; Off uses the sky's even light. "
				 "PathTraced takes Off for Quarter."},
				{"RaytraceReflections",
				 Setting<&Options::Reflections, OnLighting, RaytraceResolutionEnum>(),
				 APPLIES(Hybrid(rays)),
				 COMMON,
				 "The size reflections are traced at; Off uses the sky and screen space. Hybrid only."},
				{"RaytraceRefraction",
				 Setting<&Options::Refraction, OnLighting, RaytraceResolutionEnum>(),
				 APPLIES(true),
				 COMMON,
				 "The size of what is seen in and through glass; Off bends the picture behind it instead."},
				{"RaytraceMaxDistance",
				 Setting<&Options::MaxDistance, OnLighting>(),
				 APPLIES(true),
				 COMMON,
				 "Metres from the camera past which nothing is traced, up to 100000; 0 has no end."},
				{"RaytraceUpscaler",
				 Setting<&Options::Upscaler, OnLighting, RaytraceUpscalerEnum>(),
				 APPLIES(true),
				 COMMON,
				 "What builds a smaller picture up to the view's size: Temporal, FSR1 or FSR2. None, the "
				 "default, draws and traces every pixel."},
				{"RaytraceResolutionScale",
				 Setting<&Options::ResolutionScale, OnLighting>(),
				 APPLIES(rays.Upscaler != RaytraceUpscaler::None),
				 COMMON,
				 "Part of each side of the view that is drawn and traced before Upscaler builds it up, 0.25 "
				 "to 1. Not used when Upscaler is None."},
				{"RaytraceSharpness",
				 Setting<&Options::Sharpness, OnLighting>(),
				 APPLIES(rays.Upscaler != RaytraceUpscaler::None),
				 COMMON,
				 "How much the upscaled picture is sharpened, 0 to 1. Not used when Upscaler is None."},
				{"RaytraceShadowRays",
				 Setting<&Options::ShadowRays, OnLighting>(),
				 APPLIES(Hybrid(rays) && rays.Shadows != RaytraceResolution::Off),
				 DETAIL,
				 "Shadow rays a traced pixel sends, 1 to 16. Hybrid only."},
				{"RaytraceIndirectRays",
				 Setting<&Options::IndirectRays, OnLighting>(),
				 APPLIES(!Hybrid(rays) || rays.GlobalIllumination != RaytraceResolution::Off),
				 DETAIL,
				 "Rays a traced pixel sends for bounced light, 1 to 16."},
				{"RaytraceReflectionRays",
				 Setting<&Options::ReflectionRays, OnLighting>(),
				 APPLIES(Hybrid(rays) && rays.Reflections != RaytraceResolution::Off),
				 DETAIL,
				 "Rays a traced pixel sends for reflections, 1 to 16. Hybrid only."},
				{"RaytraceRefractionRays",
				 Setting<&Options::RefractionRays, OnLighting>(),
				 APPLIES(rays.Refraction != RaytraceResolution::Off),
				 DETAIL,
				 "Rays a pixel of glass sends, 1 to 16."},
				{"RaytraceSunSize",
				 Setting<&Options::SunSize, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "Degrees across the sun, 0 to 45. Wider makes softer shadows; the real one is 0.53."},
				{"RaytraceBounceSteps",
				 Setting<&Options::BounceSteps, OnLighting>(),
				 APPLIES(Hybrid(rays)),
				 DETAIL,
				 "Tree nodes a bounced path may read before it ends, up to 65536; 0 has no end. Lower bounds "
				 "the time a frame takes. Hybrid only."},
				{"RaytraceReflectionRoughness",
				 Setting<&Options::ReflectionRoughness, OnLighting>(),
				 APPLIES(Hybrid(rays) && rays.Reflections != RaytraceResolution::Off),
				 DETAIL,
				 "Roughness past which a surface shows bounced light in place of a reflection, 0.1 to 1. "
				 "Hybrid only."},
				{"RaytraceOcclusionOnly",
				 Setting<&Options::OcclusionOnly, OnLighting>(),
				 APPLIES(Hybrid(rays) && rays.GlobalIllumination != RaytraceResolution::Off),
				 DETAIL,
				 "Whether indirect light is only how open a surface is, without colour from around it. "
				 "Hybrid only."},
				{"RaytraceOcclusionDistance",
				 Setting<&Options::OcclusionDistance, OnLighting>(),
				 APPLIES(
					 Hybrid(rays) && rays.GlobalIllumination != RaytraceResolution::Off && rays.OcclusionOnly
				 ),
				 DETAIL,
				 "Metres within which things darken a surface with OcclusionOnly, 0.01 to 1000."},
				{"RaytraceLightCache",
				 Setting<&Options::LightCache, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "Whether paths may end at light the view keeps by place in the world. Faster, and light "
				 "comes off any number of surfaces."},
				{"RaytraceRestDistance",
				 Setting<&Options::RestDistance, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "Metres past which rough surfaces send rays every other frame, up to 100000; 0 is never."},
				{"RaytraceDetail",
				 Setting<&Options::Detail, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "How finely rays see far things, 0.1 to 1000. Rays meet coarser shapes and plain colours "
				 "far away; 2 moves that twice as far."},
				{"RaytraceMaxTriangles",
				 Setting<&Options::MaxTriangles, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "The most triangles the rays' copy of the world holds, 65536 to 4194304. The smallest "
				 "things on screen are left out first."},
				{"RaytraceBrightestRay",
				 Setting<&Options::BrightestRay, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "The most light one ray may bring, 0.1 to 65000. Lower hides specks and dims."},
				{"RaytraceHistoryFrames",
				 Setting<&Options::HistoryFrames, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "Frames a pixel averages, 1 to 256. More is cleaner and slower to follow a change."},
				{"RaytraceDenoisePasses",
				 Setting<&Options::DenoisePasses, OnLighting>(),
				 APPLIES(true),
				 DETAIL,
				 "Times a pixel is blended with those around it on the same surface, 1 to 6. More is "
				 "smoother and softer."},
			};
#undef APPLIES
		}
	}

	RaytraceOptions ClampedRaytraceOptions(RaytraceOptions options) {
		const RaytraceOptions usual;
		const auto level = [&](float RaytraceOptions::*member, float low, float high) {
			float &value = options.*member;
			value = std::isfinite(value) ? std::clamp(value, low, high) : usual.*member;
		};
		level(&RaytraceOptions::OcclusionDistance, 0.01f, 1000.0f);
		level(&RaytraceOptions::ReflectionRoughness, 0.1f, 1.0f);
		level(&RaytraceOptions::SunSize, 0.0f, 45.0f);
		level(&RaytraceOptions::MaxDistance, 0.0f, 100'000.0f);
		level(&RaytraceOptions::RestDistance, 0.0f, 100'000.0f);
		level(&RaytraceOptions::Detail, 0.1f, 1000.0f);
		level(&RaytraceOptions::BrightestRay, 0.1f, 65'000.0f);
		level(&RaytraceOptions::ResolutionScale, 0.25f, 1.0f);
		level(&RaytraceOptions::Sharpness, 0.0f, 1.0f);
		for (int32_t RaytraceOptions::*rays :
			 {&RaytraceOptions::ShadowRays,
			  &RaytraceOptions::IndirectRays,
			  &RaytraceOptions::ReflectionRays,
			  &RaytraceOptions::RefractionRays})
			options.*rays = std::clamp(options.*rays, 1, 16);
		options.Bounces = std::clamp(options.Bounces, 1, 8);
		options.BounceSteps = std::clamp(options.BounceSteps, 0, 65'536);
		options.MaxTriangles = std::clamp(options.MaxTriangles, 65'536, 4'194'304);
		options.HistoryFrames = std::clamp(options.HistoryFrames, 1, 256);
		options.DenoisePasses = std::clamp(options.DenoisePasses, 1, 6);
		options.Mode = std::min(options.Mode, RaytraceMode::PathTraced);
		options.Upscaler = std::min(options.Upscaler, RaytraceUpscaler::FSR2);
		for (RaytraceResolution RaytraceOptions::*size :
			 {&RaytraceOptions::Shadows,
			  &RaytraceOptions::GlobalIllumination,
			  &RaytraceOptions::Reflections,
			  &RaytraceOptions::Refraction})
			options.*size = std::min(options.*size, RaytraceResolution::Full);
		return options;
	}

	RaytraceProfile RaytraceProfileOf(const RaytraceOptions &options) {
		const RaytraceOptions held = ClampedRaytraceOptions(options);
		if (!held.Enabled) return RaytraceProfile::Off;
		for (const RaytraceProfile ready :
			 {RaytraceProfile::Performance,
			  RaytraceProfile::Balanced,
			  RaytraceProfile::Quality,
			  RaytraceProfile::PathTraced})
			if (held == WithRaytraceProfile({}, ready)) return ready;
		return RaytraceProfile::Custom;
	}

	RaytraceOptions WithRaytraceProfile(RaytraceOptions options, RaytraceProfile profile) {
		if (profile != RaytraceProfile::Off && profile != RaytraceProfile::Custom) options = {};
		options.Enabled = profile != RaytraceProfile::Off;
		switch (profile) {
		case RaytraceProfile::Performance:
			options.GlobalIllumination = RaytraceResolution::Quarter;
			options.Reflections = RaytraceResolution::Half;
			options.Refraction = RaytraceResolution::Half;
			options.Bounces = 2;
			options.BounceSteps = 384;
			break;
		case RaytraceProfile::Balanced:
			options.GlobalIllumination = RaytraceResolution::Quarter;
			options.Bounces = 3;
			options.BounceSteps = 384;
			break;
		case RaytraceProfile::PathTraced:
			options.Mode = RaytraceMode::PathTraced;
			options.GlobalIllumination = RaytraceResolution::Full;
			break;
		case RaytraceProfile::Off:
		case RaytraceProfile::Quality:
		case RaytraceProfile::Custom:
			break;
		}
		return options;
	}

	ecs::Entity RaytraceOptionsHolder(const ecs::Store &store, ecs::Entity lighting) {
		// Few worlds have the old instance, and Lighting may have many children. Counting
		// changes nothing in the store but the query it remembers.
		if (store.IsOnOwningThread()) {
			const size_t own = store.Has<RaytraceOptions>(lighting) ? 1 : 0;
			if (const_cast<ecs::Store &>(store).CountMatching<RaytraceOptions>() == own) return lighting;
		}
		ecs::Entity first = ecs::NULL_ENTITY;
		EachLightingProvider(store, lighting, [&](ecs::Entity provider) {
			if (first == ecs::NULL_ENTITY && store.Has<RaytraceOptions>(provider)) first = provider;
		});
		return first == ecs::NULL_ENTITY ? lighting : first;
	}

	std::optional<RaytraceOptions> RaytraceOptionsOf(const ecs::Store &store) {
		if (const auto *own = store.Resource<LocalRenderingProfile>(); own && own->Profile.IsValid())
			return std::nullopt;
		static const core::Name LIGHTING("Lighting");
		const ecs::Entity lighting = ServiceOf(store, ecs::Classes::Find(LIGHTING));
		if (lighting == ecs::NULL_ENTITY) return std::nullopt;
		const auto *held = store.Get<RaytraceOptions>(RaytraceOptionsHolder(store, lighting));
		if (held == nullptr || !held->Enabled) return std::nullopt;
		return ClampedRaytraceOptions(*held);
	}

	void RegisterRaytraceOptionsComponent() {
		ecs::Components::Register<RaytraceOptions>("scene.RaytraceOptions");
	}

	void RegisterRaytraceOptionsClass(ecs::ClassId instance) {
		ecs::EnumTable::Register(
			RaytraceModeEnum().Text(), std::array<std::string_view, 2>{"Hybrid", "PathTraced"}
		);
		ecs::EnumTable::Register(
			RaytraceResolutionEnum().Text(), std::array<std::string_view, 4>{"Off", "Quarter", "Half", "Full"}
		);
		ecs::EnumTable::Register(
			RaytraceUpscalerEnum().Text(), std::array<std::string_view, 4>{"None", "Temporal", "FSR1", "FSR2"}
		);
		const ecs::ClassId klass = ecs::Classes::Register(
			"RaytraceOptions", instance, std::array{ecs::Components::Of<RaytraceOptions>()}
		);
		for (SettingRow &row : Settings<false>()) {
			const std::string_view name = row.Name.substr(LIGHTING_PREFIX.size());
			row.Property.Name = core::Name(name);
			ecs::Classes::Computed(klass, row.Property);
			ecs::Classes::Document(klass, std::array{ecs::PropertyDoc{name, row.Description}});
		}
		TagDeclaredProperties(klass, core::Name("Rendering"));
		TagProperty(klass, "Enabled", "Behavior");
		ecs::Classes::Retire(
			klass,
			"Kept for old saves and scripts. Use RaytraceProfile and the other Raytrace properties of "
			"Lighting, which read and write the first RaytraceOptions under it while there is one."
		);
	}

	void RegisterRaytraceLightingProperties(ecs::ClassId lighting) {
		ecs::EnumTable::Register(
			RaytraceProfileEnum().Text(),
			std::array<std::string_view, 6>{
				"Off", "Performance", "Balanced", "Quality", "PathTraced", "Custom"
			}
		);
		ecs::Classes::Computed(lighting, ProfileProperty());
		ecs::Classes::Document(
			lighting,
			std::array{ecs::PropertyDoc{
				"RaytraceProfile",
				"Ready ray tracing settings, cheapest first. Choosing one fills all the settings below, and "
				"changing one of those makes it Custom. Off and Custom only switch the rays off and on."
			}}
		);
		TagProperty(lighting, "RaytraceProfile", COMMON);
		for (SettingRow &row : Settings<true>()) {
			row.Property.Name = core::Name(row.Name);
			row.Property.Applies = row.Applies;
			ecs::Classes::Computed(lighting, row.Property);
			ecs::Classes::Document(lighting, std::array{ecs::PropertyDoc{row.Name, row.Description}});
			TagProperty(lighting, row.Name, row.Group);
		}
	}
}
