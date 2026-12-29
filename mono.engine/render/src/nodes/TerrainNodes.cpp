// The smooth ground of the view's world, drawn into the G-buffer after the parts
// and before the plants. `TerrainDevice` prepared its draws before the first pass
// opened; the sun's maps take the same chunks in `ShadowNodes.cpp`.

#include "capture/ViewPreparation.hpp"
#include "capture/ViewRecording.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>

#include <algorithm>
#include <cmath>

namespace engine::render {
	namespace {
		// How far from the eye the ground widens the sun's fit at most, in metres, and
		// the steps the fitted box follows the eye in. As far as a low sun carries the
		// shadow of a mountain; what is nearer has the sun's two finer maps.
		constexpr double TERRAIN_SHADOW_REACH = 8192.0, TERRAIN_SHADOW_STEP = 64.0;
	}

	void ViewRecording::RegisterTerrainNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("terrain"), &ViewRecording::RecordNodeTerrain);
	}

	bool ViewRecording::RecordNodeTerrain(const graph::RunContext &context) {
		if (State->Terrain == nullptr || !State->Terrain->Draws(TerrainEye::Camera)) return true;
		ENGINE_PROFILE_CAT("draw terrain", core::ProfileCategory::Render);
		EnterNamedPass(context.Name);
		TargetFormats formats;
		SDL_GPURenderPass *const pass = OpenSurfacePass(formats);
		if (pass == nullptr) return false;
		Result.DrawCalls += State->Terrain->Draw(
			*State, Live.Command, pass, TerrainEye::Camera, Prepared.Matrices.ViewProjection, formats
		);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	void ViewRecording::PrepareTerrainPictures(std::span<const TerrainLook> looks) {
		if (State->Terrain == nullptr || !GraphEnabled(core::Name("terrain"))) return;
		State->Terrain->PreparePictures(*State, Live.Command, looks);
	}

	void ViewRecording::DrawTerrainPicture(
		SDL_GPURenderPass *pass, size_t picture, const LightingUniforms &lighting, const FrameUniforms &frame
	) {
		if (State->Terrain == nullptr || !State->Terrain->DrawsPicture(picture)) return;
		const TargetFormats formats = State->ActiveFormats;
		const ShadowBinding shadow = ShadowBindings();
		Result.DrawCalls += State->Terrain->DrawPicture(
			*State,
			Live.Command,
			pass,
			picture,
			lighting,
			{shadow.Texture, shadow.Sampler},
			Prepared.LightViewProjection,
			formats
		);
		State->ActivePipeline = {};
		PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, formats);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
	}

	void ViewRecording::DrawGroundMask(
		SDL_GPURenderPass *pass, const MaskedPicture &picture, uint8_t mark, const core::AABB &within
	) {
		if (State->Terrain == nullptr) return;
		Result.DrawCalls += State->Terrain->DrawMask(
			*State,
			Live.Command,
			pass,
			picture.GroundLook,
			picture.ViewProjection,
			mark,
			within,
			PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R8_UNORM, picture.Depth.Format)
		);
		State->ActivePipeline = {};
	}

	void ViewPreparation::FitTerrainShadow(core::AABB &bounds, const SunPlace &place) {
		const View &source = *Input.Source;
		if (source.Terrain == nullptr || !Recording.GraphEnabled(core::Name("terrain"))) return;
		const auto step = [](double metres) {
			return std::round(metres / TERRAIN_SHADOW_STEP) * TERRAIN_SHADOW_STEP;
		};
		const TerrainView &ground = *source.Terrain;
		const core::Vector3 &eye = place.Camera;
		const double sea = world::WorldPointOf(ground.Origin, {}).Y;
		const std::array<double, 2> heights = ground.Ground.Heights();
		const double reach =
			std::min(TERRAIN_SHADOW_REACH, std::max<double>(ground.Horizon, TERRAIN_SHADOW_STEP));
		// The ground above and below the eye, no further than along it.
		const double low = std::max(heights[0] - sea, step(eye.Y) - reach);
		const double high = std::min(heights[1] - sea, step(eye.Y) + reach);
		if (low >= high) return;
		const core::AABB land(
			{float(step(eye.X) - reach), float(low), float(step(eye.Z) - reach)},
			{float(step(eye.X) + reach), float(high), float(step(eye.Z) + reach)}
		);
		bounds = Prepared.Instances.empty() && source.Foliage.empty() ? land : bounds.Union(land);
	}

	void ViewPreparation::PrepareTerrain() {
		const View &source = *Input.Source;
		if (State->Terrain == nullptr && source.Terrain == nullptr) return;
		if (State->Terrain == nullptr) State->Terrain = std::make_shared<TerrainDevice>();
		const bool drawn = Recording.GraphEnabled(core::Name("terrain"));
		const bool shadowed = drawn && Recording.GraphEnabled(core::Name("shadow"));
		TerrainFrame frame;
		frame.Eye = Input.VisibilityCameraFrame.Position;
		frame.Slot = uint32_t(Input.TargetSlot);
		frame.Looks[size_t(TerrainEye::Camera)] = {drawn, Prepared.BehaviourMatrices.ViewProjection, true};
		frame.Looks[size_t(TerrainEye::SunNear)] = {shadowed, Prepared.LightViewProjection, false};
		frame.Looks[size_t(TerrainEye::SunMiddle)] = {
			shadowed && Prepared.SunMiddle, Prepared.MiddleLightViewProjection, false, true
		};
		frame.Looks[size_t(TerrainEye::SunFar)] = {
			shadowed && Prepared.SunCascade, Prepared.FarLightViewProjection, false, true
		};
		State->TimeDeviceWork("terrain-prepare", Live.Command, Live.TimingSlot, [&] {
			State->Terrain->Prepare(*State, Live.Command, source, frame);
		});
	}
}
