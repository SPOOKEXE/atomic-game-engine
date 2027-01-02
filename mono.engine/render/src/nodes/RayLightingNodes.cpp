// The `ray-trace` and `path-trace` nodes; see raytrace/RayLighting.hpp.

#include "capture/ViewRecording.hpp"
#include "raytrace/RayDoors.hpp"
#include "raytrace/RayLighting.hpp"
#include "raytrace/RayWater.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace engine::render {
	namespace {
		// A size's word as scene pixels a traced side: 0 for off.
		uint32_t ScaleOf(const graph::Node &node, const char *parameter, uint32_t fallback) {
			const std::string *word = node.Parameter(core::Name(parameter));
			if (word == nullptr) return fallback;
			if (*word == "off") return 0;
			if (*word == "quarter") return 4;
			return *word == "half" ? 2 : 1;
		}

		uint32_t CountOf(const graph::Node &node, const char *parameter, uint32_t fallback, uint32_t most) {
			return std::clamp(uint32_t(node.Integer(core::Name(parameter), fallback)), 1u, most);
		}

		float LevelOf(const graph::Node &node, const char *parameter, float fallback, float low, float high) {
			const float value = node.Number(core::Name(parameter), fallback);
			return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
		}

		RayLightingSettings SettingsOf(const graph::Node &node, bool paths) {
			RayLightingSettings settings;
			settings.Paths = paths;
			if (paths) {
				settings.Indirect = {ScaleOf(node, "scale", 1), CountOf(node, "rays", 1, 64)};
				settings.Bounces = CountOf(node, "bounces", 3, 16);
				// Every surface is worth its own paths here.
				settings.RoughestReflection = 2.0f;
			} else {
				settings.Shadows = {ScaleOf(node, "shadows", 1), CountOf(node, "shadow-rays", 1, 16)};
				settings.Indirect = {ScaleOf(node, "indirect", 2), CountOf(node, "indirect-rays", 1, 16)};
				settings.Reflections = {
					ScaleOf(node, "reflections", 2), CountOf(node, "reflection-rays", 1, 16)
				};
				const std::string *kind = node.Parameter(core::Name("indirect-kind"));
				if (kind != nullptr && *kind == "occlusion") settings.Gathers = RayIndirect::Occlusion;
				// Counted there past the surface seen.
				settings.Bounces = CountOf(node, "bounces", 1, 8) + 1;
				settings.Steps = uint32_t(LevelOf(node, "bounce-steps", 0.0f, 0.0f, 65'536.0f));
				settings.OcclusionReach = LevelOf(node, "occlusion-distance", 3.0f, 0.01f, 1000.0f);
				settings.RoughestReflection = LevelOf(node, "reflection-roughness", 0.6f, 0.1f, 1.0f);
			}
			settings.Refraction = {ScaleOf(node, "refraction", 1), CountOf(node, "refraction-rays", 1, 16)};
			settings.SunSize = LevelOf(node, "sun-size", settings.SunSize, 0.0f, 45.0f);
			settings.Reach = LevelOf(node, "distance", 0.0f, 0.0f, 100'000.0f);
			settings.Rests = LevelOf(node, "rest-distance", settings.Rests, 0.0f, 100'000.0f);
			settings.BrightestRay = LevelOf(node, "brightest-ray", settings.BrightestRay, 0.1f, 65'000.0f);
			settings.Frames = CountOf(node, "history", settings.Frames, 256);
			settings.Passes = CountOf(node, "blur", settings.Passes, 6);
			// Twice the detail takes everything for twice as large.
			const float detail = LevelOf(node, "far-detail", 1.0f, 0.1f, 1000.0f);
			settings.Thinning.LeastPixels /= detail;
			settings.Thinning.FlatPixels /= detail;
			settings.Thinning.SlipPixels /= detail;
			settings.Thinning.MostTriangles = size_t(
				std::clamp<int64_t>(
					node.Integer(
						core::Name("most-triangles"), static_cast<uint32_t>(settings.Thinning.MostTriangles)
					),
					65'536,
					MAXIMUM_SCENE_TRIANGLES
				)
			);
			const std::string *caches = node.Parameter(core::Name("light-cache"));
			settings.Caches = caches == nullptr || *caches != "off";
			settings.Seed = uint32_t(node.Integer(core::Name("seed"), 0));
			return settings;
		}
	}

	bool ViewRecording::RecordNodeRayTrace(const graph::RunContext &context) {
		return RecordRayNode(context, false);
	}

	bool ViewRecording::RecordNodePathTrace(const graph::RunContext &context) {
		return RecordRayNode(context, true);
	}

	bool ViewRecording::RecordRayNode(const graph::RunContext &context, bool paths) {
		const graph::Node *const node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || Prepared.Temporal == nullptr) return false;
		const auto image = [&](const char *port) { return ReadPort(context, core::Name(port)); };
		const Impl::NamedTexture depth = image("depth"), normal = image("normal"),
								 material = image("material"), albedo = image("albedo"),
								 velocity = image("velocity"), environment = image("environment");
		const Impl::NamedTexture emissive = paths ? image("emissive") : albedo;
		if (!depth.IsValid() || !normal.IsValid() || !material.IsValid() || !albedo.IsValid() ||
			!velocity.IsValid() || !emissive.IsValid())
			return false;

		RayLightingFrame frame;
		frame.Command = Live.Command;
		frame.Depth = depth.Texture;
		frame.Normal = normal.Texture;
		frame.Material = material.Texture;
		frame.Albedo = albedo.Texture;
		frame.Emissive = emissive.Texture;
		frame.Velocity = velocity.Texture;
		// A world without a sky draws a black one, and is lit by its even ambient light.
		if (environment.IsValid() &&
			!State->IsBlackEnvironment(
				Prepared.CurrentLighting.EnvironmentState, Live.Command, environment.Texture
			))
			frame.Environment = environment.Texture;
		frame.Width = Prepared.SceneWidth;
		frame.Height = Prepared.SceneHeight;
		frame.Far = Prepared.Uniforms.Planes.y;
		if (Prepared.Uniforms.Shadow.w > 0.5f) {
			const Impl::NamedTexture shadow = paths ? image("shadow") : Impl::NamedTexture{};
			if (shadow.IsValid()) {
				frame.SunNear = shadow.Texture;
				frame.SunFar = State->BeamTexture;
				frame.SunProjection = Prepared.Uniforms.LightViewProjection;
				frame.SunTexel = Prepared.Uniforms.Shadow.y;
			}
			if (!paths || shadow.IsValid())
				frame.PlantsMapped = {Prepared.Uniforms.Shadow.w, Prepared.Uniforms.Shadow.z};
		}
		frame.Background = Prepared.Uniforms.FogColour;
		frame.Fog = Prepared.Uniforms.Fog;
		frame.Node = node->Name;
		for (size_t index = 0; index < context.Writes.size(); ++index) {
			const Impl::NamedTexture target = GraphTexture(context.Writes[index], context, true);
			if (!target.IsValid()) return false;
			const core::Name port = index < node->WritePorts.size() ? node->WritePorts[index] : core::Name();
			const SDL_GPUTextureFormat stored = port == core::Name("visibility")
													? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
													: SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
			if (target.Format != stored) {
				ENGINE_WARN("'{}' writes its {} to one format alone", context.Name.Text(), port.Text());
				return false;
			}
			if (port == core::Name("visibility"))
				frame.Visibility = target.Texture;
			else if (port == core::Name("bounce"))
				frame.Bounce = target.Texture;
			else if (port == core::Name("reflections"))
				frame.Reflections = target.Texture;
			else if (port == core::Name("glass"))
				frame.Glass = target.Texture;
			else
				frame.Lit = target.Texture;
		}
		if (paths ? frame.Lit == nullptr
				  : frame.Visibility == nullptr || frame.Bounce == nullptr || frame.Reflections == nullptr)
			return false;

		// The view as it was asked for, under the light the frame settled on.
		View view = *Input.Source;
		view.Slot = Input.TargetSlot;
		view.Lighting = Prepared.CurrentLighting;
		// Which a frame that keeps to whole pixels may have moved a little.
		view.CameraFrame = Input.CameraFrame;
		// The rasteriser's own, as the scene's whole pixels seldom have the view's exact
		// shape, and a history found a little to one side smears.
		view.Projection = Prepared.OutputMatrices.Projection;
		RayLightingSettings settings = SettingsOf(*node, paths);
		// With parallel rays nothing gets smaller with distance, so there is no far part to
		// leave out: such a camera often stands further back than the rays would reach.
		if (view.SeenFrom().Back > 0.0f) settings.Reach = 0.0f;
		if (Prepared.Refuses(scene::RenderFeature::Shadows)) settings.Shadows.Scale = 0;
		if (Prepared.Refuses(scene::RenderFeature::Reflections)) settings.Reflections.Scale = 0;
		if (settings.Refraction.Scale == 0 || !GlassInView()) frame.Glass = nullptr;
		// What is seen through a doorway is one picture, so rays answer for it where they meet all
		// there is: they end nowhere early, no plant is a box of haze to them and no river is missing.
		frame.Doorways =
			settings.Reach == 0.0f && view.Foliage.empty() && RaysMeetAllWater(*State, view) &&
			DoorwayInView(
				view.Lighting, graph::Frustum::FromViewProjection(Prepared.Matrices.ViewProjection)
			);
		const std::string own(context.Name.Text());
		const std::array parts{
			context.Name,
			core::Name(own + ".denoise"),
			core::Name(own + ".resolve"),
			core::Name(own + ".light-cache")
		};
		frame.Enter = [&](RayPart part) { EnterNamedPass(parts[size_t(part)]); };
		// The copies that bring the scene of the rays up to date come before the first part.
		EnterNamedPass(core::Name(own + ".scene"));
		if (!RecordRayLighting(*State, view, *Prepared.Temporal, settings, frame, Result.ComputeDispatches))
			return false;
		Live.LightTraced = true;
		Live.GlassTraced = frame.Glass != nullptr;
		StageHistoryWrites(context, Live.Command);
		return true;
	}
}
