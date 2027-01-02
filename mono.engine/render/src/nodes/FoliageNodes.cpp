// The plants of the view's `FoliageField`s, drawn into the G-buffer after the
// parts. `FoliageDevice` prepared their draws before the first pass opened; the
// sun's maps take the same plants in `ShadowNodes.cpp`.

#include "ContentHash.hpp"
#include "capture/ViewPreparation.hpp"
#include "capture/ViewRecording.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/PartImpostors.hpp"
#include "nodes/SunCasters.hpp"
#include "resources/Primitives.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>
#include <engine/render/presentation/QualityScales.hpp>
#include <engine/scene/environment/Atmosphere.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::render {
	namespace {
		// Steps the fitted box follows the eye in, so the far map holds still.
		constexpr float FOLIAGE_SHADOW_STEP = 64.0f;

		// A projection's vertical scale against one of 70 degrees, so zooming in
		// brings detail.
		float FoliageLens(float scale) {
			return 1.0f / std::max(std::abs(scale) * std::tan(glm::radians(35.0f)), 1e-3f);
		}
	}

	void ViewRecording::RegisterFoliageNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("foliage"), &ViewRecording::RecordNodeFoliage);
	}

	SDL_GPURenderPass *ViewRecording::OpenSurfacePass(TargetFormats &formats) {
		Live.EmptyGBufferNormals = false;
		Live.EmptyHardwareDepth = nullptr;
		Impl::PbrSlot &pbr = *Prepared.Pbr;
		const std::array planes{
			&pbr.Albedo,
			&pbr.Normal,
			&pbr.Material,
			&pbr.Emissive,
			&pbr.ObjectIds,
			&pbr.SemanticIds,
			&pbr.PartIds,
			&pbr.MeshUv,
		};
		std::array<SDL_GPUColorTargetInfo, planes.size()> targets{};
		std::array<SDL_GPUTextureFormat, planes.size()> stored{};
		for (size_t plane = 0; plane < planes.size(); ++plane) {
			targets[plane].texture = planes[plane]->Texture;
			targets[plane].load_op = SDL_GPU_LOADOP_LOAD;
			targets[plane].store_op = SDL_GPU_STOREOP_STORE;
			stored[plane] = planes[plane]->Format;
		}
		SDL_GPUDepthStencilTargetInfo depth = Live.DepthTarget;
		depth.load_op = SDL_GPU_LOADOP_LOAD;
		depth.store_op = SDL_GPU_STOREOP_STORE;
		depth.cycle = false;
		SDL_GPURenderPass *const pass =
			SDL_BeginGPURenderPass(Live.Command, targets.data(), Uint32(targets.size()), &depth);
		if (pass == nullptr) {
			ENGINE_ERROR("surface images: SDL_BeginGPURenderPass: {}", SDL_GetError());
			return nullptr;
		}
		SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
		SDL_SetGPUScissor(pass, &Prepared.SceneScissor);
		formats = PackTargetFormats(stored, Live.DepthFormat);
		return pass;
	}

	bool ViewRecording::RecordNodeFoliage(const graph::RunContext &context) {
		if (State->Foliage == nullptr || !State->Foliage->Draws(FoliageEye::Camera)) return true;
		ENGINE_PROFILE_CAT("draw foliage", core::ProfileCategory::Render);
		EnterNamedPass(context.Name);
		TargetFormats formats;
		SDL_GPURenderPass *const pass = OpenSurfacePass(formats);
		if (pass == nullptr) return false;
		// Plants behind a hill are found hidden before their leaves are cut out and coloured.
		if (State->Terrain != nullptr && GraphEnabled(core::Name("terrain")))
			Result.DrawCalls += State->Terrain->DrawDepth(
				*State, Live.Command, pass, Prepared.Matrices.ViewProjection, formats
			);
		Result.DrawCalls += State->Foliage->Draw(
			*State, Live.Command, pass, FoliageEye::Camera, Prepared.Matrices.ViewProjection, formats
		);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	SDL_GPUTextureSamplerBinding ViewRecording::CrownBinding() const {
		if (State->Foliage != nullptr && Prepared.Uniforms.Crowns.Window.z > 0.0f)
			return {State->Foliage->Crowned().Image, State->Foliage->Crowned().Sampler};
		return {State->FallbackTexture, State->SurfaceSampler};
	}

	FoliageLook ViewRecording::FoliagePictureLook(
		const glm::mat4 &viewProjection, const core::Vector3 &eye, float scale, uint32_t height
	) const {
		FoliageLook look;
		look.Used = true;
		look.ViewProjection = viewProjection;
		look.Eye = eye;
		// A picture with parallel rays has no distance of its own, so it gets the one
		// at which the view's own lens would show a metre as large.
		if (viewProjection[0][3] == 0.0f && viewProjection[1][3] == 0.0f && viewProjection[2][3] == 0.0f) {
			look.Away = Input.VisibilityViewer.Zoom / std::max(std::abs(scale), 1e-6f);
			scale = Input.VisibilityViewer.Zoom;
		}
		// A small picture of a plant is as coarse as a small plant.
		look.Lens = FoliageLens(scale) * float(Prepared.SceneHeight) / float(std::max(height, 1u));
		return look;
	}

	uint64_t ViewRecording::PictureOwner(core::Name kind, uint64_t which) const {
		return ContentHash().Add(kind.Id()).Add(Input.TargetSlot).Add(which).Value();
	}

	void ViewRecording::PrepareFoliagePictures(uint64_t whose, std::span<const FoliageLook> looks) {
		if (State->Foliage == nullptr || !GraphEnabled(core::Name("foliage"))) return;
		State->Foliage->PreparePictures(*State, Live.Command, *Input.Source, whose, looks);
	}

	void ViewRecording::DrawFoliagePicture(
		SDL_GPURenderPass *pass,
		size_t picture,
		const LightingUniforms &lighting,
		const FrameUniforms &frame,
		const glm::mat4 &viewProjection
	) {
		if (State->Foliage == nullptr || !State->Foliage->DrawsPicture(picture)) return;
		ENGINE_PROFILE_CAT("picture.foliage", core::ProfileCategory::Portals);
		const TargetFormats formats = State->ActiveFormats;
		const PictureLighting light = LightForwardPicture(viewProjection, lighting);
		Result.DrawCalls += State->Foliage->DrawPicture(*State, Live.Command, pass, picture, light, formats);
		State->ActivePipeline = {};
		PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, formats);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
	}

	bool ViewRecording::RecordSimpleCasters(SunMap map, const AtlasQuadrant &region, SunCasters *casters) {
		const FoliageEye eye = WideSunPlants(map);
		const glm::mat4 &light = WideSunLight(map);
		const bool plants = State->Foliage != nullptr && State->Foliage->Draws(eye);
		const TerrainEye groundEye = WideSunGround(map);
		const bool ground = State->Terrain != nullptr && State->Terrain->Draws(groundEye);
		const bool impostors = casters != nullptr && State->PartImpostorDraws != nullptr &&
							   State->PartImpostorDraws->CastsShadows(uint32_t(map));
		const bool copies = casters != nullptr && casters->CoarseRows(map) > 0;
		if (!plants && !ground && !impostors && !copies) return true;
		SDL_GPUDepthStencilTargetInfo target{};
		target.texture = State->BeamTexture;
		target.load_op = SDL_GPU_LOADOP_LOAD;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		target.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, nullptr, 0, &target);
		if (pass == nullptr) return false;
		const SDL_GPUViewport viewport{region.X, region.Y, region.Width, region.Height, 0.0f, 1.0f};
		const SDL_Rect scissor{int(region.X), int(region.Y), int(region.Width), int(region.Height)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		const TargetFormats formats = PackDepthFormat(State->DepthFormat);
		if (ground)
			Result.DrawCalls += State->Terrain->Draw(*State, Live.Command, pass, groundEye, light, formats);
		if (plants) Result.DrawCalls += State->Foliage->Draw(*State, Live.Command, pass, eye, light, formats);
		if (copies) Result.DrawCalls += casters->DrawCoarse(*State, Live.Command, pass, map, light, formats);
		if (impostors)
			Result.DrawCalls += State->PartImpostorDraws->DrawShadows(
				*State, Live.Command, pass, uint32_t(map), light, formats
			);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	void ViewPreparation::FitFoliageShadow(core::AABB &bounds, const SunPlace &place) {
		const View &source = *Input.Source;
		if (source.Foliage.empty() || !Recording.GraphEnabled(core::Name("foliage"))) return;
		const auto step = [](float metres) {
			return std::round(metres / FOLIAGE_SHADOW_STEP) * FOLIAGE_SHADOW_STEP;
		};
		const core::Vector3 &eye = place.Focus;
		const auto plants =
			FoliageCasterBounds(source.Foliage, {step(eye.X), step(eye.Y), step(eye.Z)}, Prepared.PlantsCast);
		if (plants) bounds = Prepared.Instances.empty() ? *plants : bounds.Union(*plants);
	}

	void ViewPreparation::PrepareFoliage() {
		const View &source = *Input.Source;
		State->ActiveCrowns = nullptr;
		if (State->Foliage == nullptr && source.Foliage.empty()) return;
		if (State->Foliage == nullptr) State->Foliage = std::make_shared<FoliageDevice>();
		const bool drawn = Recording.GraphEnabled(core::Name("foliage"));
		FoliageFrame frame;
		FoliageLook &camera = frame.Looks[size_t(FoliageEye::Camera)];
		camera.Used = drawn;
		camera.ViewProjection = Prepared.BehaviourMatrices.ViewProjection;
		camera.Eye = Input.VisibilityViewer.Position;
		camera.Lens = Input.VisibilityViewer.DetailScale();
		camera.Away = Input.VisibilityViewer.Back;
		const bool shadowed = drawn && Recording.GraphEnabled(core::Name("shadow"));
		// Rays take over where plants end if they light the picture, see `PlantsMapped`.
		const float cast = Prepared.PlantsCast;
		const float thins = Prepared.Pipeline->Upscale.SunTraced ? 0.0f : 0.8f * cast;
		FoliageLook &nearSun = frame.Looks[size_t(FoliageEye::SunNear)];
		nearSun = {
			.Used = shadowed,
			.ViewProjection = Prepared.LightViewProjection,
			.Eye = camera.Eye,
			.Lens = camera.Lens,
			.Away = camera.Away,
			.Casts = true,
			.Reach = cast,
			.Thins = thins,
			.Ends = false,
			.Skip = 1,
			.Fades = false,
		};
		// The wide maps' eye goes in steps, and their reach is longer by the most it is off, so
		// no plant near the end is missing. Past the middle map one under a texel is left out.
		// The outer map has the plants instead of the far one, which then follows nobody.
		FoliageLook &farSun = frame.Looks[size_t(FoliageEye::SunFar)];
		farSun = {
			.Used = shadowed && Prepared.SunCascade && !Prepared.SunOuter,
			.ViewProjection = Prepared.FarLightViewProjection,
			.Eye = SunPlantStand(Prepared.FarPlace.Eye, cast),
			.Lens = camera.Lens,
			.Away = camera.Away,
			.Casts = true,
			.Reach = cast + 0.5f * std::sqrt(3.0f) * SunPlantStep(cast),
			.Thins = thins,
			.Least = Prepared.SunMiddle ? SunTexel(Prepared.FarLightViewProjection, SHADOW_RESOLUTION) : 0.0f,
			.Ends = false,
			.Skip = scene::FOLIAGE_LODS,
			.Fades = false,
			.Kept = true,
		};
		FoliageLook &middleSun = frame.Looks[size_t(FoliageEye::SunMiddle)];
		middleSun = farSun;
		middleSun.Used = shadowed && Prepared.SunMiddle;
		middleSun.ViewProjection = Prepared.MiddleLightViewProjection;
		middleSun.Eye = SunWideStand(camera.Eye);
		middleSun.Reach = cast + 0.5f * std::sqrt(3.0f) * SUN_WIDE_STEP;
		middleSun.Least = 0.0f;
		FoliageLook &outerSun = frame.Looks[size_t(FoliageEye::SunOuter)];
		outerSun = farSun;
		outerSun.Used = shadowed && Prepared.SunOuter;
		outerSun.ViewProjection = Prepared.OuterLightViewProjection;
		outerSun.Eye = SunPlantStand(camera.Eye, cast);
		outerSun.Least = SunTexel(Prepared.OuterLightViewProjection, SHADOW_RESOLUTION);
		frame.Wind = State->Wind;
		frame.ToSun = Owner.CurrentLighting().Direction.Unit() * -1.0f;
		const scene::PlanetSet &planets = Owner.CurrentLighting().EnvironmentState.Planets;
		frame.Up = planets.UpAt({camera.Eye.X, camera.Eye.Y, camera.Eye.Z});
		frame.Ball = planets.Nearest({camera.Eye.X, camera.Eye.Y, camera.Eye.Z});
		frame.Seconds = State->AnimationSeconds;
		frame.Impostors = Recording.GraphEnabled(core::Name("impostors"));
		frame.Detail = FoliageDetail(
			std::min(Prepared.OutputHeight, Prepared.UpscaledHeight), Prepared.Pipeline->Upscale.Scale
		);
		const QualityScales &scales = QualityScalesOf(State->Quality);
		frame.Detail *= scales.Detail;
		frame.Scaled = scales.Detail;
		frame.Cover = scales.Cover;
		frame.Thinned = scales.Thinned;
		State->TimeDeviceWork("foliage-prepare", Live.Command, Live.TimingSlot, [&] {
			State->Foliage->Prepare(*State, Live.Command, source, frame);
		});
		// Rays find the light of the sky themselves, crowns and all.
		const bool shaded = drawn && !Recording.GraphEnabled(core::Name("ray-trace")) &&
							!Recording.GraphEnabled(core::Name("path-trace"));
		// The ground is painted by them either way.
		const bool covers = drawn && source.Terrain && Recording.GraphEnabled(core::Name("terrain")) &&
							std::ranges::any_of(source.Terrain->Layers, [](const scene::TerrainLayer &layer) {
								return layer.UnderTrees > 0.0f;
							});
		if (State->Foliage->CrownsDue(camera.Eye, frame.Ball, shaded || covers, shaded)) {
			Recording.BeginNodeProfile({});
			Recording.EnterNamedPass(core::Name("crown-cover"));
			State->Foliage->RecordCrowns(*State, Live.Command);
			(void)Recording.EndNodeProfile({});
			Result.DrawCalls += State->Foliage->Counts().CrownDraws;
			++Result.ComputeDispatches;
		}
		if (const CrownMap &crowns = State->Foliage->Crowned(); crowns.Frame.Window.z > 0.0f)
			State->ActiveCrowns = crowns.Rows;
	}
}
