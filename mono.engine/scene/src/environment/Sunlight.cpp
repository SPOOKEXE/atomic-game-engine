#include "LightingProviders.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/Sunlight.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace engine::scene {

	namespace {
		core::Vector3 Normalised(core::Vector3 direction) {
			const float length = direction.Magnitude();
			return length > 0.0f ? direction / length : SUN_DIRECTION;
		}

		core::Vector3 SolarDirection(float clockTime, float latitude) {
			constexpr float DEGREES_TO_RADIANS = std::numbers::pi_v<float> / 180.0f;

			const float wrappedHours = clockTime - std::floor(clockTime / 24.0f) * 24.0f;
			const float hourAngle = (wrappedHours - 12.0f) * 15.0f * DEGREES_TO_RADIANS;
			const float clampedLatitude = std::clamp(latitude, -90.0f, 90.0f) * DEGREES_TO_RADIANS;

			const float cosineHour = std::cos(hourAngle);
			return Normalised(
				core::Vector3{
					-std::sin(hourAngle),
					-std::cos(clampedLatitude) * cosineHour,
					-std::sin(clampedLatitude) * cosineHour,
				}
			);
		}

		// `value` inside its property's range; NaN reads as the low end.
		float Bounded(float value, float low, float high) {
			return std::isnan(value) ? low : std::clamp(value, low, high);
		}

		core::Color3 Bounded(const core::Color3 &colour) {
			return {
				Bounded(colour.R, 0.0f, 1000.0f),
				Bounded(colour.G, 0.0f, 1000.0f),
				Bounded(colour.B, 0.0f, 1000.0f)
			};
		}

		AuroraEffect ResolveAurora(const AuroraEffect &authored) {
			AuroraEffect aurora = authored;
			aurora.Brightness = Bounded(authored.Brightness, 0.0f, 20.0f);
			aurora.Cover = Bounded(authored.Cover, 0.0f, 1.0f);
			aurora.Speed = Bounded(authored.Speed, 0.0f, 100.0f);
			aurora.Color = Bounded(authored.Color);
			aurora.CrownColor = Bounded(authored.CrownColor);
			aurora.Enabled = aurora.Brightness > 0.0f && aurora.Cover > 0.0f;
			return aurora;
		}

		StarsEffect ResolveStars(const StarsEffect &authored) {
			StarsEffect stars = authored;
			stars.Density = Bounded(authored.Density, 0.0f, 1.0f);
			stars.Size = Bounded(authored.Size, 0.5f, 8.0f);
			stars.Brightness = Bounded(authored.Brightness, 0.0f, 20.0f);
			stars.Color = Bounded(authored.Color);
			stars.ColorVariation = Bounded(authored.ColorVariation, 0.0f, 1.0f);
			stars.Twinkle = Bounded(authored.Twinkle, 0.0f, 1.0f);
			stars.HorizonFade = Bounded(authored.HorizonFade, 0.0f, 0.5f);
			stars.Enabled = stars.Density > 0.0f && stars.Brightness > 0.0f;
			return stars;
		}

		// Capture lighting requires a finite, strictly positive fog interval.
		// The next representable float preserves Start except at the largest float.
		void ResolveFogRange(float authoredStart, float authoredEnd, float &start, float &end) {
			const float maximum = std::numeric_limits<float>::max();
			const float largestStart = std::nextafter(maximum, 0.0f);
			start = std::isnan(authoredStart) ? 0.0f : std::clamp(authoredStart, 0.0f, largestStart);
			end = std::isnan(authoredEnd) ? 0.0f : std::clamp(authoredEnd, 0.0f, maximum);
			if (end <= start) end = std::nextafter(start, maximum);
		}
	}

	WorldLighting LightingOf(const ecs::Store &store) {
		WorldLighting lighting;
		if (const auto *player = store.Resource<PlayerGraphics>()) lighting.Quality = player->Quality;

		const ecs::ClassId lightingClass = ecs::Classes::Find(core::Name("Lighting"));
		const ecs::Entity service = ServiceOf(store, lightingClass);
		if (const auto authored = LightingShownOn(store, service)) {
			lighting.Direction = SolarDirection(authored->ClockTime, authored->GeographicLatitude);
			lighting.Ambient = authored->Ambient;
			lighting.OutdoorAmbient = authored->OutdoorAmbient;

			// The equinox altitude is the only daylight signal the two authored
			// solar properties provide. Below the horizon the directional term is
			// zero rather than an upward light from beneath the world.
			// Round a planet the sun has a height of its own at every place, and the air and the
			// ground take from it there: see `engine-air.glsl`.
			const float daylight =
				PlanetsOf(store).Any() ? 1.0f : std::clamp(-lighting.Direction.Y, 0.0f, 1.0f);
			const float direct = std::max(authored->Brightness, 0.0f) * daylight;
			lighting.Direct = core::Color3{direct, direct, direct};
			if (const auto *sun = store.Get<SunTintSettings>(service)) {
				const core::Color3 tint = ClampedSunColor(sun->Color);
				lighting.Direct = {direct * tint.R, direct * tint.G, direct * tint.B};
			}

			lighting.RenderFeatures = authored->RenderFeatures;
		}
		lighting.PassCount =
			service == ecs::NULL_ENTITY ? 0 : ResolveRenderPasses(store, service, lighting.Passes);
		if (const auto *occlusion = store.Get<AmbientOcclusionSettings>(service)) {
			lighting.HalfResolutionAmbientOcclusion = occlusion->Quality == AmbientOcclusionQuality::Half;
		}
		if (const auto *reflections = store.Get<ScreenSpaceReflectionSettings>(service))
			lighting.ScreenSpaceReflections = reflections->Quality;
		if (service != ecs::NULL_ENTITY) lighting.BouncedLight = BouncedLightOn(store, service);
		if (const auto *shadows = store.Get<SunShadowSettings>(service))
			lighting.SunShadows = ClampedSunShadows(*shadows);

		if (service != ecs::NULL_ENTITY) {
			const ecs::ClassId bloomClass = ecs::Classes::Find(core::Name("BloomEffect"));
			const ecs::ClassId depthClass = ecs::Classes::Find(core::Name("DepthOfFieldEffect"));
			const ecs::ClassId raysClass = ecs::Classes::Find(core::Name("GodRaysEffect"));
			const ecs::ClassId fogClass = ecs::Classes::Find(core::Name("FogEffect"));
			const ecs::ClassId starsClass = ecs::Classes::Find(core::Name("StarsEffect"));
			const ecs::ClassId auroraClass = ecs::Classes::Find(core::Name("AuroraEffect"));
			bool hasStars = false;
			bool hasAurora = false;
			bool hasBloom = false;
			bool hasDepthOfField = false;
			bool hasGodRays = false;
			bool hasFog = false;
			// The first provider of each class owns that effect, even when disabled.
			// A fresh walk also observes mutation, removal and reparenting this frame.
			// Parts, models and rigs under Lighting are storage and are not
			// entered; see `EachLightingProvider`.
			EachLightingProvider(store, service, [&](ecs::Entity descendant) {
				if (!hasBloom && store.IsA(descendant, bloomClass)) {
					if (const BloomEffect *effect = store.Get<BloomEffect>(descendant)) {
						hasBloom = true;
						if (effect->Enabled) {
							lighting.BloomIntensity = std::max(effect->Intensity, 0.0f);
							lighting.BloomThreshold = std::max(effect->Threshold, 0.0f);
							lighting.BloomRadius = std::max(effect->Radius, 0.0f);
						}
					}
				}
				if (!hasDepthOfField && store.IsA(descendant, depthClass)) {
					if (const DepthOfFieldEffect *effect = store.Get<DepthOfFieldEffect>(descendant)) {
						hasDepthOfField = true;
						if (effect->Enabled) {
							lighting.DepthOfFieldIntensity = std::clamp(effect->Intensity, 0.0f, 1.0f);
							lighting.DepthOfFieldFocusDistance = std::max(effect->FocusDistance, 0.0f);
							lighting.DepthOfFieldFocusRange = std::max(effect->FocusRange, 0.0f);
							lighting.DepthOfFieldRadius = std::max(effect->Radius, 0.0f);
						}
					}
				}
				if (!hasGodRays && store.IsA(descendant, raysClass)) {
					if (const GodRaysEffect *effect = store.Get<GodRaysEffect>(descendant)) {
						hasGodRays = true;
						if (effect->Enabled) {
							lighting.GodRayIntensity = std::max(effect->Intensity, 0.0f);
							lighting.GodRayThreshold = std::max(effect->Threshold, 0.0f);
							lighting.GodRayRadius = std::max(effect->Radius, 0.0f);
						}
					}
				}
				if (!hasAurora && store.IsA(descendant, auroraClass)) {
					if (const AuroraEffect *effect = store.Get<AuroraEffect>(descendant)) {
						hasAurora = true;
						if (effect->Enabled) lighting.Aurora = ResolveAurora(*effect);
					}
				}
				if (!hasStars && store.IsA(descendant, starsClass)) {
					if (const StarsEffect *effect = store.Get<StarsEffect>(descendant)) {
						hasStars = true;
						if (effect->Enabled) lighting.Stars = ResolveStars(*effect);
					}
				}
				if (!hasFog && store.IsA(descendant, fogClass)) {
					if (const FogEffect *effect = store.Get<FogEffect>(descendant)) {
						hasFog = true;
						if (effect->Enabled) {
							lighting.FogColor = effect->Color;
							ResolveFogRange(effect->Start, effect->End, lighting.FogStart, lighting.FogEnd);
							lighting.HazeDistance =
								effect->HazeDistance > 0.0f
									? std::min(effect->HazeDistance, MAXIMUM_HAZE_DISTANCE)
									: 0.0f;
						}
					}
				}
			});
			// The sky of a planet has stars, unless a `StarsEffect` says otherwise.
			if (!hasStars && PlanetsOf(store).Any()) lighting.Stars = ResolveStars(StarsEffect{});
		}

		// **Resolved here rather than left to whoever draws**, for the reason
		// this function exists at all: a portal's far half is a copy of a world
		// lit by the same authored state, and a second resolver reading the
		// instance tree from inside a render pass would have to find the same
		// `Atmosphere` twice and could disagree about which one.
		lighting.EnvironmentState = EnvironmentOf(store);
		lighting.VolumeCount = ResolveVolumes(store, lighting.Volumes);
		lighting.LightProbeCount = ResolveLightProbes(store, lighting.LightProbes);
		lighting.ReflectionProbeCount = ResolveReflectionProbes(store, lighting.ReflectionProbes);
		lighting.ShaderLensCount = ResolveShaderLenses(store, lighting.ShaderLenses);
		lighting.WormholeCount = ResolveWormholes(store, lighting.Wormholes);
		lighting.WormholeRiderCount = ResolveWormholeRiders(
			store,
			std::span<const WormholeState>(lighting.Wormholes.data(), lighting.WormholeCount),
			lighting.WormholeRiders,
			lighting.WormholeEye
		);

		if (const Sun *override = store.Resource<Sun>()) {
			lighting.Direction = Normalised(override->Direction);
			lighting.Ambient = override->Ambient;
		}

		lighting.Direction = Normalised(lighting.Direction);
		return lighting;
	}
}
