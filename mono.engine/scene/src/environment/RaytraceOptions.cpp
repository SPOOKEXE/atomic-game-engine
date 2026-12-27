#include "../PartInternal.hpp"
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
#include <type_traits>
#include <utility>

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
		const core::Name &RaytraceUpscalerEnum() {
			static const core::Name name("RaytraceUpscaler");
			return name;
		}

		// The file is the object representation, so no byte of it may be padding.
		static_assert(sizeof(RaytraceOptions) == 9 * sizeof(float) + 9 * sizeof(int32_t) + 8);

		// A number of the options, kept in range. One that is not finite is refused.
		template <auto Member> ecs::PropertyDescriptor NumberProperty(std::string_view name) {
			using Value = std::remove_cvref_t<decltype(std::declval<RaytraceOptions &>().*Member)>;
			static_assert(std::is_same_v<Value, float> || std::is_same_v<Value, int32_t>);
			ecs::PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type =
				std::is_same_v<Value, float> ? ecs::PropertyType::Float : ecs::PropertyType::Int32;
			property.Size = sizeof(Value);
			property.Kind = ecs::PropertyKind::Field;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<RaytraceOptions>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *options = store.Get<RaytraceOptions>(instance);
				if (options == nullptr) return false;
				*static_cast<Value *>(out) = options->*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const auto asked = *static_cast<const Value *>(value);
				if constexpr (std::is_same_v<Value, float>)
					if (!std::isfinite(asked)) return false;
				auto *options = store.GetMutable<RaytraceOptions>(instance);
				if (options == nullptr) return false;
				RaytraceOptions ranged;
				ranged.*Member = asked;
				options->*Member = ClampedRaytraceOptions(ranged).*Member;
				return true;
			};
			return property;
		}

		constexpr ecs::PropertyDoc RAYTRACE_OPTIONS_PROPERTY_DOCS[] = {
			{"Enabled",
			 "Whether rays light the world. Off by default. The first RaytraceOptions under Lighting "
			 "wins even when off, and a player's own Lighting.RenderingProfile goes before it."},
			{"Mode",
			 "Hybrid traces the parts the options below name and rasterises the rest. PathTraced follows "
			 "paths for all of the light, at the size, rays and bounces of the global illumination."},
			{"Shadows", "The size the sun's shadows are traced at; Off uses shadow maps. Hybrid only."},
			{"ShadowRays", "Shadow rays a traced pixel sends, 1 to 16. Hybrid only."},
			{"SunSize", "Degrees across the sun, 0 to 45. Wider makes softer shadows; the real one is 0.53."},
			{"GlobalIllumination",
			 "The size light off the surroundings is traced at; Off uses the sky's even light. PathTraced "
			 "takes Off for Quarter."},
			{"IndirectRays", "Rays a traced pixel sends for bounced light, 1 to 16."},
			{"Bounces", "How many more surfaces light may come off after the first, 1 to 8."},
			{"BounceSteps",
			 "Tree nodes a bounced path may read before it ends, up to 65536; 0 has no end. Lower bounds "
			 "the time a frame takes. Hybrid only."},
			{"OcclusionOnly",
			 "Whether indirect light is only how open a surface is, without colour from around it. "
			 "Hybrid only."},
			{"OcclusionDistance",
			 "Metres within which things darken a surface with OcclusionOnly, 0.01 to 1000."},
			{"Reflections",
			 "The size reflections are traced at; Off uses the sky and screen space. Hybrid only."},
			{"ReflectionRays", "Rays a traced pixel sends for reflections, 1 to 16. Hybrid only."},
			{"ReflectionRoughness",
			 "Roughness past which a surface shows bounced light in place of a reflection, 0.1 to 1. "
			 "Hybrid only."},
			{"Refraction",
			 "The size of what is seen in and through glass; Off bends the picture behind it instead."},
			{"RefractionRays", "Rays a pixel of glass sends, 1 to 16."},
			{"MaxDistance",
			 "Metres from the camera past which nothing is traced, up to 100000; 0 has no end."},
			{"RestDistance",
			 "Metres past which rough surfaces send rays every other frame, up to 100000; 0 is never."},
			{"Detail",
			 "How finely rays see far things, 0.1 to 1000. Rays meet coarser shapes and plain colours far "
			 "away; 2 moves that twice as far."},
			{"MaxTriangles",
			 "The most triangles the rays' copy of the world holds, 65536 to 4194304. The smallest things "
			 "on screen are left out first."},
			{"BrightestRay", "The most light one ray may bring, 0.1 to 65000. Lower hides specks and dims."},
			{"HistoryFrames",
			 "Frames a pixel averages, 1 to 256. More is cleaner and slower to follow a change."},
			{"DenoisePasses",
			 "Times a pixel is blended with those around it on the same surface, 1 to 6. More is smoother "
			 "and softer."},
			{"ResolutionScale",
			 "Part of each side of the view that is drawn and traced before Upscaler builds it up, 0.25 to "
			 "1. "
			 "Not used when Upscaler is None."},
			{"Upscaler",
			 "What builds a smaller picture up to the view's size: Temporal, FSR1 or FSR2. None, the "
			 "default, draws and traces every pixel."},
			{"Sharpness",
			 "How much the upscaled picture is sharpened, 0 to 1. Not used when Upscaler is None."},
		};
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

	std::optional<RaytraceOptions> RaytraceOptionsOf(const ecs::Store &store) {
		if (const auto *own = store.Resource<LocalRenderingProfile>(); own && own->Profile.IsValid())
			return std::nullopt;
		static const core::Name LIGHTING("Lighting"), OPTIONS("RaytraceOptions");
		const ecs::Entity lighting = ServiceOf(store, ecs::Classes::Find(LIGHTING));
		const ecs::ClassId klass = ecs::Classes::Find(OPTIONS);
		if (lighting == ecs::NULL_ENTITY || !klass.IsValid()) return std::nullopt;
		const RaytraceOptions *first = nullptr;
		EachLightingProvider(store, lighting, [&](ecs::Entity provider) {
			if (first == nullptr && store.IsA(provider, klass)) first = store.Get<RaytraceOptions>(provider);
		});
		if (first == nullptr || !first->Enabled) return std::nullopt;
		return ClampedRaytraceOptions(*first);
	}

	void RegisterRaytraceOptionsComponent() {
		ecs::Components::Register<RaytraceOptions>("scene.RaytraceOptions");
	}

	void RegisterRaytraceOptionsClass(ecs::ClassId instance) {
		using Options = RaytraceOptions;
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
		ecs::Classes::Property<&Options::Enabled>(klass, "Enabled");
		ecs::Classes::Property<&Options::OcclusionOnly>(klass, "OcclusionOnly");
		for (const ecs::PropertyDescriptor &property : {
				 part_detail::EnumFieldProperty<Options, &Options::Mode, RaytraceModeEnum>("Mode"),
				 part_detail::EnumFieldProperty<Options, &Options::Upscaler, RaytraceUpscalerEnum>(
					 "Upscaler"
				 ),
				 part_detail::EnumFieldProperty<Options, &Options::Shadows, RaytraceResolutionEnum>(
					 "Shadows"
				 ),
				 part_detail::
					 EnumFieldProperty<Options, &Options::GlobalIllumination, RaytraceResolutionEnum>(
						 "GlobalIllumination"
					 ),
				 part_detail::EnumFieldProperty<Options, &Options::Reflections, RaytraceResolutionEnum>(
					 "Reflections"
				 ),
				 part_detail::EnumFieldProperty<Options, &Options::Refraction, RaytraceResolutionEnum>(
					 "Refraction"
				 ),
				 NumberProperty<&Options::OcclusionDistance>("OcclusionDistance"),
				 NumberProperty<&Options::ReflectionRoughness>("ReflectionRoughness"),
				 NumberProperty<&Options::SunSize>("SunSize"),
				 NumberProperty<&Options::MaxDistance>("MaxDistance"),
				 NumberProperty<&Options::RestDistance>("RestDistance"),
				 NumberProperty<&Options::Detail>("Detail"),
				 NumberProperty<&Options::BrightestRay>("BrightestRay"),
				 NumberProperty<&Options::ResolutionScale>("ResolutionScale"),
				 NumberProperty<&Options::Sharpness>("Sharpness"),
				 NumberProperty<&Options::ShadowRays>("ShadowRays"),
				 NumberProperty<&Options::IndirectRays>("IndirectRays"),
				 NumberProperty<&Options::ReflectionRays>("ReflectionRays"),
				 NumberProperty<&Options::RefractionRays>("RefractionRays"),
				 NumberProperty<&Options::Bounces>("Bounces"),
				 NumberProperty<&Options::BounceSteps>("BounceSteps"),
				 NumberProperty<&Options::MaxTriangles>("MaxTriangles"),
				 NumberProperty<&Options::HistoryFrames>("HistoryFrames"),
				 NumberProperty<&Options::DenoisePasses>("DenoisePasses"),
			 })
			ecs::Classes::Computed(klass, property);
		ecs::Classes::Document(klass, RAYTRACE_OPTIONS_PROPERTY_DOCS);
		TagDeclaredProperties(klass, core::Name("Rendering"));
		TagProperty(klass, "Enabled", "Behavior");
	}
}
