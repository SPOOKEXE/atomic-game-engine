// The smooth ground of the view's world, drawn into the G-buffer after the parts
// and the plants, since each pixel they hide saves it its layers. `TerrainDevice`
// prepared its draws before the first pass opened; the sun's maps take the same
// chunks in `ShadowNodes.cpp`.

#include "capture/ViewPreparation.hpp"
#include "capture/ViewRecording.hpp"
#include "terrain/TerrainDevice.hpp"
#include "water/WaterGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>
#include <engine/render/presentation/QualityScales.hpp>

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

	TerrainLook ViewRecording::TerrainPictureLook(
		const glm::mat4 &viewProjection, const core::Vector3 &eye, float scale, uint32_t height
	) {
		// Parallel rays have no eye that the way to the grass could be measured from.
		const bool parallel =
			viewProjection[0][3] == 0.0f && viewProjection[1][3] == 0.0f && viewProjection[2][3] == 0.0f;
		return {
			.Used = true,
			.ViewProjection = viewProjection,
			.Eye = eye,
			.FocalPixels = parallel ? 0.0f : 0.5f * float(height) * std::abs(scale)
		};
	}

	void ViewRecording::PrepareTerrainPictures(uint64_t whose, std::span<const TerrainLook> looks) {
		if (State->PaintedWater != nullptr)
			State->PaintedWater->PreparePictures(*State, Live.Command, whose, looks);
		if (State->Terrain == nullptr || !GraphEnabled(core::Name("terrain"))) return;
		State->Terrain->PreparePictures(*State, Live.Command, whose, looks);
	}

	void ViewRecording::DrawTerrainPicture(
		SDL_GPURenderPass *pass,
		size_t picture,
		const LightingUniforms &lighting,
		const FrameUniforms &frame,
		const glm::mat4 &viewProjection
	) {
		if (State->Terrain == nullptr || !State->Terrain->DrawsPicture(picture)) return;
		ENGINE_PROFILE_CAT("picture.terrain", core::ProfileCategory::Portals);
		const TargetFormats formats = State->ActiveFormats;
		Result.DrawCalls += State->Terrain->DrawPicture(
			*State,
			Live.Command,
			pass,
			picture,
			LightForwardPicture(viewProjection, lighting),
			lighting.Mirror.z > 0.5f,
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

	std::optional<core::Vector3> ViewPreparation::AimAtGround() {
		Prepared.GroundEye = Input.VisibilityCameraFrame.Position;
		const TerrainView *const land = Input.Source->Terrain;
		if (land == nullptr || !(Input.VisibilityViewer.Back > 0.0f)) return std::nullopt;

		// From the near plane to the far one along the middle ray.
		const glm::dmat4 inverse = glm::inverse(glm::dmat4(Prepared.BehaviourMatrices.ViewProjection));
		const double span = glm::length(glm::dvec3(inverse[2]));
		const glm::dvec3 along = glm::dvec3(inverse[2]) / span;
		const glm::dvec3 near = glm::dvec3(inverse[3]);
		const world::WorldPoint zero = world::WorldPointOf(land->Origin, {});
		const auto standsBefore = [&](double metres) {
			const glm::dvec3 at = near + along * metres;
			// Half the picture's height over the tangent of 35 degrees.
			const double lens = 1.0 / (std::abs(Prepared.BehaviourMatrices.Projection[1][1]) * 0.7002075);
			const glm::dvec3 eye = at - along * lens;
			Prepared.GroundEye = {float(eye.x), float(eye.y), float(eye.z)};
			return core::Vector3{float(at.x), float(at.y), float(at.z)};
		};

		if (land->Ground.Round != nullptr) {
			std::array<double, 3> hit{};
			const std::array<double, 3> start{near.x + zero.X, near.y + zero.Y, near.z + zero.Z};
			const core::Vector3 way{float(along.x), float(along.y), float(along.z)};
			if (!scene::TerrainHit(land->Ground, start, way, span, hit)) {
				standsBefore(span * 0.5);
				return std::nullopt;
			}
			return standsBefore(
				glm::length(glm::dvec3(hit[0] - start[0], hit[1] - start[1], hit[2] - start[2]))
			);
		}

		// The part of the ray that is as high as any ground.
		double from = 0.0, to = span;
		const std::array<double, 2> heights = land->Ground.Heights();
		const double first = near.y + zero.Y;
		if (std::abs(along.y) > 1e-6) {
			const double low = (heights[0] - first) / along.y, high = (heights[1] - first) / along.y;
			from = std::max(from, std::min(low, high));
			to = std::min(to, std::max(low, high));
		} else if (first < heights[0] || first > heights[1]) {
			to = -1.0;
		}

		// Of the places where it goes into the ground, the one nearest the middle of what the
		// lens reaches: a viewport of Studio has there what it looks at.
		const scene::TerrainField field = land->Ground.Field();
		const auto above = [&](double metres) {
			const glm::dvec3 at =
				(near + along * metres + glm::dvec3{zero.X, zero.Y, zero.Z}) / double(field.VoxelSize);
			return field.DistanceAt(
					   int32_t(std::floor(at.x)), int32_t(std::floor(at.y)), int32_t(std::floor(at.z))
				   ) > 0.0f;
		};
		constexpr int STEPS = 128, HALVINGS = 12;
		const double middle = span * 0.5, step = (to - from) / STEPS;
		std::optional<double> found;
		if (to > from) {
			bool open = above(from);
			for (int index = 1; index <= STEPS; ++index) {
				const double at = from + step * index;
				const bool here = above(at);
				if (open && !here && (!found || std::abs(at - middle) < std::abs(*found - middle)))
					found = at;
				open = here;
			}
		}
		if (!found) {
			standsBefore(middle);
			return std::nullopt;
		}
		double low = *found - step, high = *found;
		for (int halving = 0; halving < HALVINGS; ++halving) {
			const double half = (low + high) * 0.5;
			(above(half) ? low : high) = half;
		}
		return standsBefore(high);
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
		// Things may stand all round a ball, and a map over all of them has texels hundreds of metres wide.
		const bool alone = Prepared.Instances.empty() && source.Foliage.empty();
		bounds = alone || ground.Ground.Round != nullptr ? land : bounds.Union(land);
	}

	void ViewPreparation::PreparePaintedWater(const TerrainFrame &ground) {
		const View &source = *Input.Source;
		const water::CompiledWater *body = nullptr;
		if (source.Terrain != nullptr && State->Water != nullptr &&
			Recording.GraphEnabled(core::Name("water-surface")))
			if (const WaterSet *const set = State->Water->Find(
					source.ParticleWorldName.IsValid() ? source.ParticleWorldName : source.WorldName
				))
				for (const water::CompiledWater &each : set->Field.Bodies)
					if (each.Painted != nullptr) body = &each;
		if (body == nullptr && State->PaintedWater == nullptr) return;
		if (State->PaintedWater == nullptr)
			State->PaintedWater = std::make_shared<TerrainDevice>(TerrainUse::Water);
		// It casts no shadow, so only the camera looks.
		TerrainFrame frame;
		frame.Eye = ground.Eye;
		frame.Slot = ground.Slot;
		frame.FocalPixels = ground.FocalPixels;
		std::optional<TerrainView> water;
		if (body != nullptr) {
			water.emplace();
			water->Ground = *body->Painted;
			water->Origin = source.Terrain->Origin;
			water->Horizon = source.Terrain->Horizon;
			water->Detail = source.Terrain->Detail;
			frame.Looks[size_t(TerrainEye::Camera)] = {true, Prepared.BehaviourMatrices.ViewProjection, true};
		}
		State->PaintedWater->Prepare(*State, Live.Command, source, water ? &*water : nullptr, frame);
	}

	void ViewPreparation::PrepareTerrain() {
		const View &source = *Input.Source;
		if (State->Terrain == nullptr && source.Terrain == nullptr) return;
		if (State->Terrain == nullptr) State->Terrain = std::make_shared<TerrainDevice>();
		const bool drawn = Recording.GraphEnabled(core::Name("terrain"));
		const bool shadowed = drawn && Recording.GraphEnabled(core::Name("shadow"));
		TerrainFrame frame;
		frame.Eye = Prepared.GroundEye;
		frame.Slot = uint32_t(Input.TargetSlot);
		frame.FocalPixels = State->FocalPixels;
		frame.TurfDetail = QualityScalesOf(State->Quality).FarGrass;
		frame.TurfBegins = QualityScalesOf(State->Quality).Cover;
		frame.Looks[size_t(TerrainEye::Camera)] = {drawn, Prepared.BehaviourMatrices.ViewProjection, true};
		frame.Looks[size_t(TerrainEye::SunNear)] = {shadowed, Prepared.LightViewProjection, false};
		// A planet is seen from far up, where its cells are many texels of these maps wide. The level above
		// would then stand out of the ground it shades by more than their margin.
		const bool above = source.Terrain == nullptr || source.Terrain->Ground.Round == nullptr;
		frame.Looks[size_t(TerrainEye::SunMiddle)] = {
			shadowed && Prepared.SunMiddle, Prepared.MiddleLightViewProjection, false, above
		};
		frame.Looks[size_t(TerrainEye::SunOuter)] = {
			shadowed && Prepared.SunOuter, Prepared.OuterLightViewProjection, false, above
		};
		frame.Looks[size_t(TerrainEye::SunFar)] = {
			shadowed && Prepared.SunCascade, Prepared.FarLightViewProjection, false, above
		};
		State->TimeDeviceWork("terrain-prepare", Live.Command, Live.TimingSlot, [&] {
			State->Terrain->Prepare(*State, Live.Command, source, source.Terrain, frame);
		});
		PreparePaintedWater(frame);
	}
}
