#pragma once

// What one view works out before its first pass records.
//
// `ViewPreparation` writes it and everything after reads it through
// `ViewRecording::Prepared`, which is const: a node that has something to say
// about the view writes `RecordingState` instead.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "sky/AirModel.hpp"
#include "weather/WeatherVortexGpu.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/content/RenderFeatures.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

namespace engine::render {
	struct TemporalView;

	// Room for `N` entries that are written before they are read, up to a count
	// kept beside it. Left unconstructed: a `PreparedView` is made for every view
	// of every frame, and constructing 2,048 accepted views, each with an
	// identity matrix, cost every view about 25,000 instructions a frame
	// (`engine.render.bench.view-floor`).
	template <class T, size_t N> struct UnconstructedTable {
		static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>);

		UnconstructedTable() {}

		T &operator[](size_t index) {
			return Items[index];
		}
		const T &operator[](size_t index) const {
			return Items[index];
		}

		union {
			T Items[N];
		};
	};

	// A surface camera this frame accepted, with what it resolved to.
	struct AcceptedView {
		size_t Index = 0;
		const SurfaceView *View = nullptr;

		// **Held here rather than written straight to the slot.** A slot's
		// `ViewProjection` describes the camera that rendered the texture the
		// slot holds, so a surface that does not re-render must not take this
		// frame's matrix.
		glm::mat4 ViewProjection{1.0f};

		float ImageOpacity = 1.0f;

		// What the pane puts the image through. Composited with, like the
		// opacity, and not rendered with.
		scene::SurfaceEffect Effect = scene::SurfaceEffect::None;

		// Whether this surface renders this frame.
		bool Refresh = true;

		// What its captures show of the particles, the ribbons and the world-space signs:
		// zero for none of them, and `MOVING` where that is another picture every frame or
		// nobody looked, which matches nothing.
		static constexpr uint64_t MOVING = ~uint64_t{0};
		uint64_t Streams = 0;
	};

	struct PreparedView {
		using Impl = RendererAccess::Impl;

		// What changed since the slot last drew, with what the preparation adds:
		// new content, a snapshot, and light captures applied before the graph runs.
		PresentationDamage Damage;

		// The installed graph this view is drawing.
		const Impl::InstalledPipeline *Pipeline = nullptr;

		// The image the frame presents to.
		uint32_t Width = 0;
		uint32_t Height = 0;

		// Where the world goes. `SceneWidth`/`SceneHeight` is the rectangle the
		// world fills; `TargetWidth`/`TargetHeight` is the attachment holding
		// it, which is block-rounded and usually bigger. See `SCENE_TARGET_BLOCK`.
		//
		// `OutputWidth`/`OutputHeight` is what the view shows. It is the same as the
		// scene's until an `upscale` node draws the scene smaller, and then every
		// pass after that node works at this size. See `graph::ResourceDesc::ViewScale`.
		//
		// `UpscaledWidth`/`UpscaledHeight` is what that node builds the picture up to
		// before it is fitted to the output, and the same as the output's unless
		// `View::UpscaledLines` says otherwise. The scene is a part of this size.
		bool Offscreen = false;
		uint32_t SceneWidth = 0;
		uint32_t SceneHeight = 0;
		uint32_t OutputWidth = 0;
		uint32_t OutputHeight = 0;
		uint32_t UpscaledWidth = 0;
		uint32_t UpscaledHeight = 0;
		uint32_t TargetWidth = 0;
		uint32_t TargetHeight = 0;

		// The view's size as an image of the graph means it: what the upscaler builds up to
		// for one drawn before it.
		glm::uvec2 ExtentFor(const graph::ResourceDesc &desc) const {
			return desc.ViewScale != 1.0f ? glm::uvec2{UpscaledWidth, UpscaledHeight}
										  : glm::uvec2{OutputWidth, OutputHeight};
		}

		// What the world and the camera refuse to be drawn with. See `RefusedRenderFeatures`.
		uint32_t RefusedFeatures = 0;
		bool Refuses(scene::RenderFeature feature) const {
			return (RefusedFeatures & scene::FeatureBit(feature)) != 0;
		}

		// The camera every projection in this frame is built from.
		// arch-waiver ecs-copy: the camera this recording was built from, held so
		// every pass in the frame projects with the same copy.
		scene::Camera DrawCamera;
		scene::CameraMatrices Matrices;
		scene::CameraMatrices BehaviourMatrices;
		// `Matrices` before a temporal upscale's jitter: the camera of everything
		// drawn over the finished scene, and of any comparison between frames.
		scene::CameraMatrices OutputMatrices;
		// What this view remembers from the last frame, or null when its pipeline
		// asks for nothing; see `UpscalePlan::History`.
		TemporalView *Temporal = nullptr;
		// Whether the last picture says nothing about this one: the caller says so, or the
		// lens jumped. See `IsLensCut`.
		bool CameraCut = false;
		// What the sky and the weather are seen through. The view's own matrix, except
		// that parallel rays all meet one point of a sky, so a view with those looks at
		// it through its camera's field of view.
		glm::mat4 SkyViewProjection{1.0f};
		// The camera's position. `Uniforms.Eye` is the viewer's.
		glm::vec4 CameraEye{0.0f, 0.0f, 0.0f, 1.0f};
		// The middle of what the view looks at closely, for maps drawn around it: the
		// camera, or for parallel rays where the middle one passes through the world.
		core::Vector3 Focus;
		// Whom the smooth ground is laid out round: the behaviour camera. One with parallel
		// rays may stand any distance from the land it shows, so there it is where a lens of
		// 70 degrees would stand to show the same.
		core::Vector3 GroundEye;
		// The directional shadow fit. In a large world it is the near cascade,
		// focused on the eye; see `graph::DirectionalShadowDomain`.
		glm::mat4 LightViewProjection{1.0f};
		// The whole-world far cascade, drawn into the beam atlas and read beyond
		// the near map's edge. Only meaningful while `SunCascade` is set.
		glm::mat4 FarLightViewProjection{1.0f};
		// Around the eye like the near one and `SUN_MIDDLE_REACH` wide each way. Only
		// meaningful while `SunMiddle` is set, in a world whose far map is coarser.
		glm::mat4 MiddleLightViewProjection{1.0f};
		// Around the eye as well and as wide as plants cast. Only meaningful while `SunOuter`
		// is set, in a world so wide that the far map has no texel for a tree.
		glm::mat4 OuterLightViewProjection{1.0f};
		// The middle map if it stood where the outer one does. It moves with that one alone, so
		// what the outer map leaves to the middle one does not change in between.
		glm::mat4 MiddleOfOuterViewProjection{1.0f};
		bool SunCascade = false;
		bool SunMiddle = false;
		bool SunOuter = false;
		// Close round the eye with small texels, for shade with fine edges. Only meaningful while
		// `SunFine` is set: a world asks for it with `Lighting.FineShadowDistance`.
		glm::mat4 FineLightViewProjection{1.0f};
		bool SunFine = false;
		// How many metres off plants cast into any of them.
		float PlantsCast = 0.0f;
		// What the far one is fitted around: this frame's place, or for a frame or two an
		// earlier one. See `SunCasters::PlaceFar`.
		SunPlace FarPlace;
		// Rays shade everything opaque, so the wide maps hold plants alone. What
		// still reads the maps, such as glass, keeps the near one whole.
		bool SunTraced = false;
		core::AABB DirectionalShadowBounds;
		// The box round every row, whatever the view sees of them.
		core::AABB RowsBounds;

		// The draw list after `scene::KeepLoaded`, and what promises that it is the same one
		// as before, as `View::InstanceRevision` does. Zero promises nothing.
		std::span<const scene::DrawInstance> Instances;
		uint64_t InstanceRevision = 0;
		// `View::Written` of the view's own list, for this revision.
		WrittenRows Written;

		// Every range the three scene passes submit. See `scene::ScenePlan`.
		scene::ScenePlan Plan;
		uint32_t SceneCount = 0;
		// Whether any scene row draws a skin or authored LOD.
		static constexpr uint8_t SCENE_ROWS_SKINNED = 1;
		static constexpr uint8_t SCENE_ROWS_AUTHORED_LOD = 2;
		uint8_t SceneRowFlags = 0;
		// What changed in the scene rows since this target last packed them.
		SceneRowWatch::Changes SceneRowChanges;
		size_t SceneOpaque = 0;
		uint32_t SceneTransparent = 0;
		uint32_t SceneReflected = 0;
		uint32_t ReflectedCasters = 0;
		uint32_t SurfaceCasters = 0;

		// The camera range's own partition: plain opaque, then the mirrors, then
		// the blended tail with its own mirrors last.
		size_t OpaqueCount = 0;
		uint32_t PlainOpaque = 0;
		uint32_t SurfaceInCamera = 0;
		uint32_t TransparentCount = 0;
		uint32_t PlainTransparent = 0;
		uint32_t TransparentSurfaces = 0;
		uint32_t InstanceCount = 0;
		uint32_t UploadCount = 0;
		scene::SurfaceRun CameraRuns[scene::MAX_SURFACES];

		bool HaveInstances = false;
		bool HaveOverlay = false;
		bool UploadOverlay = false;
		bool HaveShadow = false;
		bool OcclusionCulling = false;

		// This viewport's surfaces, and not the renderer's. See
		// `Impl::SurfaceBanks`.
		Impl::SurfaceBank *Bank = nullptr;

		// Entries below `AcceptedCount` only.
		UnconstructedTable<AcceptedView, scene::MAX_SURFACES> Accepted;
		size_t AcceptedCount = 0;
		// Which surface indices a camera claimed, whether or not it was accepted.
		bool Claimed[scene::MAX_SURFACES] = {};
		uint64_t SurfaceSignature = 0;
		uint64_t ContentSignature = 0;
		core::Vector3 SceneEye;
		double FrameSeconds = 0.0;

		// How many levels the shared capture tree may descend this frame.
		uint32_t CaptureLevels = 0;

		// Whether root captures draw into atlas cells, several to a render pass.
		// Off while weather shows, which runs over a whole capture texture.
		bool AtlasCaptures = false;

		// The world's lighting, and the blocks the passes push from it.
		scene::WorldLighting CurrentLighting;
		// The round body under this view's eye, for every pass that asks which way is up.
		PlaceRows Place;
		LightUniforms SceneLights;
		std::array<core::Name, MAX_SCENE_LIGHTS> SceneLightIds{};
		std::array<bool, MAX_SCENE_LIGHTS> SceneLightShadows{};
		std::array<float, MAX_SCENE_LIGHTS> SceneLightShadowNear{};
		// `ShadowCasterUniforms::Housing` of each light.
		std::array<glm::vec4, MAX_SCENE_LIGHTS> SceneLightHousing{};
		LightingUniforms Lighting;
		FrameUniforms Frame;
		PbrUniforms Uniforms;
		// The tornado each of `Uniforms.Volumes` follows; unused slots are not read.
		std::array<VortexUniform, scene::MAX_SCENE_VOLUMES> VolumeVortices{};

		// Lenses arrive ordered by priority. A run only combines consecutive
		// entries with one shader, because combining the same shader across an
		// intervening program would change the authored composition order. There
		// can be at most one run per selected lens, so this has the exact bound of
		// the scene snapshot and never silently drops a program.
		static constexpr size_t MAX_LENS_SHADER_RUNS = scene::MAX_SCENE_SHADER_LENSES;
		struct LensGroup {
			core::Name Shader;
			size_t First = 0;
			size_t Count = 0;
		};
		std::array<LensPassUniforms::LensUniform, scene::MAX_SCENE_SHADER_LENSES> LensEntries{};
		LensPassUniforms LensPassData;
		std::array<LensGroup, MAX_LENS_SHADER_RUNS> LensGroups{};
		size_t LensGroupCount = 0;

		// The material head's targets and how big each of its images is.
		Impl::PbrDimensions PbrDimensions;
		Impl::PbrSlot *Pbr = nullptr;

		// Where the world is drawn: the slot's texture or the window's.
		SDL_GPUTexture *ViewTarget = nullptr;
		SDL_GPUViewport SceneViewport{};
		SDL_Rect SceneScissor{};

		// The sampler sets the shading nodes bind, built once because their
		// contents are this frame's textures.
		std::array<SDL_GPUTextureSamplerBinding, 1> DepthBindings{};
		std::array<SDL_GPUTextureSamplerBinding, 7> LightingBindings{};

		// The interface hooks, once each has agreed to draw. `Prepare` opens a
		// copy pass, so it has to have run before any render pass is open.
		bool DrawInterface = false;
		bool DrawHostOverlay = false;
		OverlayRecordStatus SnapshotPreparationStatus = OverlayRecordStatus::Unknown;
		OverlayRecordStatus SnapshotLayerStatus = OverlayRecordStatus::Unknown;

		// The particles and ribbons packed for this frame.
		uint32_t ParticleCount = 0;
		uint32_t RibbonCount = 0;
	};
}
