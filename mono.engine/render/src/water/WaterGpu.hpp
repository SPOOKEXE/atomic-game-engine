#pragma once

// What the renderer keeps of each world's water, and the rows the water shaders
// read. `water-common.glsl` declares the same rows in the same order.
//
// @tier L12 · client

#include "../RendererAccess.hpp"
#include "../SceneDepth.hpp"
#include "../pipeline/ShaderBuild.hpp"
#include "../pipeline/TargetPipelines.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/water/ShallowWater.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterRegion.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::render {
	class WakeTrails;

	// `WATER_OCEAN` and the rest in `water-common.glsl`.
	enum class WaterKind : uint8_t { Ocean, Rectangle, Ellipse, River, Cells, Painted };

	// Moving bodies and splashes one frame draws foam round; the strongest are kept. All of them go
	// into a uniform block of 4 KiB, the most SDL gives.
	inline constexpr size_t WATER_MAXIMUM_WAKES = 20;
	// Places on the way of a body that its wake is drawn along, with the one it is at.
	inline constexpr size_t WATER_WAKE_MARKS = 8;
	// Quads along a river between two cross-sections, and across it: near the eye, and
	// past `RIVER_FINE_METRES` of it.
	//@{
	inline constexpr std::array<uint32_t, 2> RIVER_QUADS_NEAR{4, 16};
	inline constexpr std::array<uint32_t, 2> RIVER_QUADS_FAR{1, 4};
	inline constexpr float RIVER_FINE_METRES = 160.0f;
	//@}
	// Metres from the eye a surface has waves to. No bounded one is drawn further.
	inline constexpr float OCEAN_REACH_METRES = 4096.0f;
	// Metres from the eye an ocean ends at, flat from where its waves do. From five
	// kilometres up that is a third of a degree under the horizon.
	inline constexpr float OCEAN_END_METRES = 1.0e6f;
	// Quads along one side of a surface grid.
	inline constexpr std::array<uint32_t, 4> WATER_GRID_SIDES{32, 64, 128, 256};

	// Lamps that glint on the water of one view, `WATER_MAXIMUM_LAMPS` in `water-common.glsl`.
	inline constexpr size_t MAX_WATER_LAMPS = 8;

	struct WaterViewRow {
		PassClip ViewProjection;
		PassUnclip InverseViewProjection;
		glm::mat4 LightViewProjection{1.0f};
		glm::vec4 Eye{};
		glm::vec4 CameraDepth{};
		glm::vec4 Screen{};
		glm::vec4 Images{};
		glm::vec4 Sun{};
		glm::vec4 SunColour{};
		glm::vec4 Ambient{};
		glm::vec4 Shadow{};
		glm::vec4 FogColour{};
		glm::vec4 Fog{};
		glm::vec4 Wind{};
		glm::vec4 Paint{};
		std::array<glm::vec4, 3> World{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
		//@{ The lamps that glint on the water, `MAX_WATER_LAMPS` of them at most.
		std::array<glm::vec4, MAX_WATER_LAMPS> LampPlace{};
		std::array<glm::vec4, MAX_WATER_LAMPS> LampColour{};
		//@}
		glm::vec4 Mirrored{0.0f, 0.0f, 1.0f, 1.0f};
	};

	// What `water-motion.frag` reads beside the view.
	struct WaterMotionRow {
		glm::mat4 Now{1.0f};
		glm::mat4 Before{1.0f};
		glm::vec4 Clock{};
	};

	// Water one end of a river runs into. A larger river is a rectangle as wide as it is
	// there.
	struct WaterJoin {
		glm::vec4 Place{};
		glm::vec4 Axes{};
		glm::vec4 Shape{};
	};

	// The shore of a body, `WaterShoreRow` in `water-common.glsl`.
	struct WaterShoreRow {
		// xy the low corner over X and Z, z metres a cell, w how far the map took over.
		glm::vec4 Box{};
		// xy cells, z headings of the map and w of the one before it. None is the open sea.
		glm::vec4 Maps{};
		// xy metres from that corner to the one of the map before it, zw 1 where the map and
		// the one before it have walls.
		glm::vec4 Last{};
	};

	struct WaterBodyRow {
		glm::vec4 Place{};
		glm::vec4 Axes{};
		glm::vec4 Extent{};
		// Filled per view by `PlaceWaterGrid`, but for `Grid.w`, which is `WhiteCrestsFrom`.
		//@{
		glm::vec4 Grid{};
		glm::vec4 Stretch{};
		//@}
		glm::vec4 Flow{};
		glm::vec4 Colour{};
		glm::vec4 Absorption{};
		glm::vec4 Foam{};
		glm::vec4 Look{};
		// Of a box in the air, x is 1 and the rest is filled where it is drawn.
		glm::vec4 Rows{};
		glm::vec4 Wind{};
		// x seconds until the ground is dry that waves wet, y how much it shines until then,
		// z how many pixels the relief of the ground has for one of the picture, or 0 without it,
		// w how strong the net of light on the bed is.
		glm::vec4 Drying{};
		// x how far lines under the waves take the place of that net, y what makes the mean of
		// `WaterDraw::Net` one, filled where it is drawn, z how many copies of it went by.
		glm::vec4 Net{};
		// xy the picture's left to right over X and Z, in copies a metre. z `water::ShoreGathering`
		// of its waves, over a shore.
		glm::vec4 NetWay{};
		std::array<WaterJoin, 2> Joins{};
		// Filled where it is drawn, by `ShoreRowOf`.
		WaterShoreRow Shore{};
	};

	struct WaterWaveRow {
		glm::vec4 Shape{};
		glm::vec4 Motion{};
	};
	using WaterWaveRows = std::array<WaterWaveRow, scene::MAX_WATER_WAVES>;

	struct WaterWake {
		glm::vec4 Place{};
		glm::vec4 Motion{};
		std::array<glm::vec4, WATER_WAKE_MARKS> Marks{};
	};
	using WaterWakes = std::array<WaterWake, WATER_MAXIMUM_WAKES>;
	static_assert(sizeof(WaterWakes) <= 4096);

	struct WaterSectionRow {
		glm::vec4 Centre{};
		glm::vec4 Right{};
		glm::vec4 Along{};
		glm::vec4 Way{};
		glm::vec4 Carries{};
	};

	// One body, packed.
	struct WaterDraw {
		WaterKind Kind = WaterKind::Rectangle;
		WaterBodyRow Row;
		// Its waves in `WaterSet::Waves`.
		uint32_t Waves = 0;
		// The picture it has in place of the engine's net of light, or none.
		core::Name Net;
		// Everything drawn of it, wet shore included. An ocean's has no sides.
		core::AABB Bounds;
	};

	// The channels of one river body, and which of their pieces are on the device.
	struct WaterRiver {
		// Its index in `WaterSet::Bodies`.
		size_t Body = 0;
		std::shared_ptr<const water::RiverChannels> Channels;
		core::Vector3 Zero;
		// The first row of each piece in `WaterSet::SectionRows`, or `ABSENT`.
		std::vector<uint32_t> Rows;
		// What `JoinsOf` said of each stretch that was on screen since the water it may run
		// into last moved. Empty, or one for each stretch.
		std::vector<std::optional<std::array<WaterJoin, 2>>> Joins{};
		// The pieces round the last few eyes. To ask the channels for eight kilometres of them
		// takes over a millisecond in a dev build, and an eye stays near one place for many frames.
		struct Round {
			core::AABB Reach;
			std::vector<uint32_t> Pieces;
		};
		std::vector<Round> Rounds{};
		// Metres that a place so many metres off lies under the level of the eye for the square of them:
		// on a ball, and zero in a flat world.
		float Sinks = 0.0f;

		// The pieces that lie in `reach`, over X and Z, and some beside it.
		const std::vector<uint32_t> &PiecesRound(const core::AABB &reach);

		static constexpr uint32_t ABSENT = UINT32_MAX;
	};

	// Pieces of one river that lie one after another on the device and are drawn as one.
	struct RiverRun {
		uint32_t Stretch = 0;
		uint32_t FirstRow = 0;
		// Cross-sections after the first.
		uint32_t Steps = 0;
		std::array<uint32_t, 2> Quads{};
	};

	// One simulated body on the device.
	struct WaterCells {
		ecs::Entity Body;
		int32_t CellsX = 0;
		int32_t CellsZ = 0;
		// The bed and who holds each cell; the depth the authority sent; the state,
		// twice, one read while the other is written; and the rows the surface is
		// drawn from. `water-simulate.comp` has their layouts.
		//@{
		SDL_GPUBuffer *Ground = nullptr;
		SDL_GPUBuffer *Targets = nullptr;
		std::array<SDL_GPUBuffer *, 2> States{};
		SDL_GPUBuffer *Drawn = nullptr;
		//@}
		// Which of `States` was written last.
		uint32_t Latest = 0;
		// Revisions of the region these buffers hold.
		//@{
		uint64_t GroundRevision = 0;
		uint64_t WaterRevision = 0;
		//@}
		// The water clock the state stands at, and when anything last stirred it.
		// Left alone it comes to rest, and is not stepped then.
		//@{
		double Seconds = -1.0;
		double StirredSeconds = 0.0;
		std::vector<water::ShallowBody> Bodies;
		//@}
		// The frame it was last stepped on, else zero.
		uint64_t StepFrame = 0;
	};

	// Texels along a side of the pieces an image of a shore is worked on in, the group of
	// `water-shore-memory.comp`.
	inline constexpr uint32_t SHORE_PIECE = 8;

	// The two images of `water-shore-memory.glsl`.
	using ShoreLeft = std::array<SDL_GPUTexture *, 2>;

	// Which pieces of the image of a shore the waves of one map come to, worked out a heading
	// at a time while that heading goes to the device.
	struct ShoreReach {
		// Texels of the image, whole pieces of them.
		uint32_t Width = 0;
		uint32_t Height = 0;
		// Row after row, 1 where waves come.
		std::vector<uint8_t> Pieces;
	};

	// What the waves of one shore left behind, for the picture alone: foam and how far it
	// drifted, water that runs off the ground and how wet it is.
	struct WaterShoreMemory {
		ecs::Entity Body;
		uint32_t Width = 0;
		uint32_t Height = 0;
		// Whether the waves have been carried over it, so that it may be drawn.
		bool IsReady = false;
		// The last frame a view was near it.
		uint64_t UsedFrame = 0;
		// One read while the other is written, and which was written last.
		//@{
		std::array<ShoreLeft, 2> Images{};
		uint32_t Latest = 0;
		//@}
		// Every piece of the images, the `Reached` that waves come to first, for these maps.
		//@{
		SDL_GPUBuffer *Pieces = nullptr;
		uint32_t Count = 0;
		uint32_t Reached = 0;
		std::shared_ptr<const water::ShoreMap> Map;
		std::shared_ptr<const water::ShoreMap> Last;
		//@}
		// The low corner of the box, and the water clock it stands at.
		glm::vec2 Corner{};
		double Seconds = 0.0;
	};

	// The shore a body is drawn with, whose maps are whole. It stays until the next one is,
	// so that no surf goes away while a map is on its way to the device.
	struct WaterShoreShown {
		ecs::Entity Body;
		water::ShoreView View;
		// Of the body, which moves with the zero of the world.
		core::Vector3 Position;
	};

	struct RoundSeas;
	struct SeabedRows;
	class LakeMasks;
	class RiverWindows;

	// One world's water, as the last `SyncWater` found it.
	struct WaterSet {
		// The field the rows were packed from, which says when an eye is under.
		water::WaterField Field;
		// In the order of `Field.Bodies`.
		std::vector<WaterDraw> Bodies;
		// One for each authored body. The hundreds of ponds of a ground share theirs.
		std::vector<WaterWaveRows> Waves;
		// One for each river, in the order of `Field.Bodies`.
		std::vector<WaterRiver> Rivers;
		// One for each simulated body, in the order of `Field.Bodies`.
		std::vector<WaterCells> Cells;
		// One for each body with a shore on the device.
		//@{
		std::vector<WaterShoreMemory> Memories;
		std::vector<WaterShoreShown> Shown;
		//@}
		// The seas and lakes of its round bodies, or null in a flat world.
		std::shared_ptr<RoundSeas> Round;
		WaterWakes Wakes{};
		uint32_t WakeCount = 0;
		std::shared_ptr<WakeTrails> Trails;
		// The water clock, wrapped at 1024 s.
		float Seconds = 0.0f;
		// Moves when anything above does, across every world.
		uint64_t Revision = 0;
		// Whether the last sync moved it.
		bool Moving = false;
		// Seconds `Field` went on since the frame before, zero while it stands or jumps.
		float Step = 0.0f;
		uint64_t SyncedFrame = 0;
		// The frame its rows were last made ready for pictures on, else zero.
		uint64_t PicturesFrame = 0;

		// Cross-sections of the pieces some eye was near, in world places. New ones go
		// behind the last until there is no room, and then it is filled anew.
		//@{
		SDL_GPUBuffer *SectionRows = nullptr;
		uint32_t SectionCapacity = 0;
		uint32_t SectionsUsed = 0;
		uint64_t SectionsBegunFrame = 0;
		//@}

		// What the shore of `body` is drawn with, see `WaterShoreShown`. Without a map before
		// its first one is whole.
		[[nodiscard]] water::ShoreView ShoreOf(ecs::Entity body) const;
	};

	// How high the first ocean of `set` lies at rest, or far below everything without one.
	float SeaHeight(const WaterSet *set);

	// One shore map on the device: an array of images, first its cells, then its ways
	// for each heading and then its walls.
	struct WaterShoreImage {
		std::shared_ptr<const water::ShoreMap> Map;
		SDL_GPUTexture *Rows = nullptr;
		// How many of the images have been filled.
		uint32_t Filled = 0;
		uint64_t UsedFrame = 0;
		// Of the headings that have been filled.
		ShoreReach Reach{};

		// Its cells, a way for each heading, and its walls if it has any.
		[[nodiscard]] static uint32_t Layers(const water::ShoreMap &map) {
			return static_cast<uint32_t>(map.Ways.size()) + (map.Walls.empty() ? 1 : 2);
		}

		[[nodiscard]] bool IsWhole() const {
			return Filled == Layers(*Map);
		}
	};

	// Copies of the lit image and of linear depth, which the surface reads while
	// it draws over the originals.
	struct WaterScratch {
		uint32_t Width = 0;
		uint32_t Height = 0;
		SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
		SDL_GPUTextureFormat DepthFormat = SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
		SDL_GPUTexture *Lit = nullptr;
		SDL_GPUTexture *Depth = nullptr;
		// The depth before any water was drawn, where water is drawn in more than one turn.
		SDL_GPUTexture *Ground = nullptr;
		// Metres along the view to where sight leaves painted water, and far past all else
		// without any.
		SDL_GPUTexture *PaintedBack = nullptr;
		// `Lit` with the falls of rivers in it, for other water to mirror them.
		SDL_GPUTexture *Falls = nullptr;
		uint64_t UsedFrame = 0;
	};

	// Everything above, owned by the renderer and released with its device.
	// The pipelines that every world with water draws with.
	struct WaterPipelines {
		TargetPipeline Surface;
		// The same for the seas and lakes of round bodies.
		TargetPipeline RoundSurface;
		// For those with a mouth of a river on the picture.
		TargetPipeline RoundMouths;
		// For lakes with one that a river leaves by.
		TargetPipeline RoundLeave;
		// The plainer surface of a mirror's or a doorway's picture, in the two steps
		// `water-picture-main.glsl` tells of.
		std::array<TargetPipeline, 2> Picture;
		TargetPipeline RoundPicture;
		// The two for the rivers of round bodies.
		//@{
		TargetPipeline RoundRiver;
		TargetPipeline RoundRiverPicture;
		//@}
		// The same two for water that was painted, whose vertices `TerrainDevice` has, and the
		// depth of its far sides.
		//@{
		TargetPipeline Painted;
		std::array<TargetPipeline, 2> PaintedPicture;
		TargetPipeline PaintedBack;
		//@}
		// `Picture` in one step for `WaterScratch::Falls`, over the depth of the scene and leaving it as it
		// is.
		TargetPipeline Falls;
		TargetPipeline Shore;
		// The ground waves run up, wet or under a thin sheet.
		TargetPipeline ShoreGround;
		// Still water on flat ground that a trough lies under.
		TargetPipeline Shallow;
		// The net of light on the bed: the tile of it, and what an eye under water sees of it.
		TargetPipeline Caustics;
		TargetPipeline CausticsUnder;
	};

	// The making of them. It stays where it is until they are taken.
	struct WaterBuild {
		explicit WaterBuild(const RendererAccess::Impl &state);
		WaterBuild(const WaterBuild &) = delete;
		WaterBuild &operator=(const WaterBuild &) = delete;

		WaterPipelines Made;
		ShaderBuild Build;
	};

	struct WaterResources : WaterPipelines {
		SDL_GPUDevice *Device = nullptr;
		// By owner name.
		std::unordered_map<uint32_t, WaterSet> Worlds;
		uint64_t Revisions = 0;
		std::vector<WaterScratch> Scratch;
		std::vector<WaterShoreImage> Shores;
		// Made when a planet's map is first drawn.
		std::shared_ptr<LakeMasks> Lakes;
		std::shared_ptr<RiverWindows> RoundRivers;
		// Bound where a surface has no shore; never read.
		SDL_GPUTexture *NoShore = nullptr;
		// Bound where nothing remembers a shore; dry and without foam.
		SDL_GPUTexture *NoMemory = nullptr;
		// The tile of `water-caustics.vert`, made when water with `Caustics` is first seen, and
		// the water clock it was drawn at.
		//@{
		SDL_GPUTexture *CausticsTile = nullptr;
		float CausticsSeconds = -1.0f;
		//@}
		// The last frame that filled an image.
		uint64_t ShoreFilledFrame = UINT64_MAX;
		// One range of indices for each of `WATER_GRID_SIDES`.
		SDL_GPUBuffer *GridIndices = nullptr;
		std::array<uint32_t, WATER_GRID_SIDES.size()> GridFirst{};
		// Bound where a surface has no sections; never read.
		SDL_GPUBuffer *NoRows = nullptr;
		// What `FindSolids` counted.
		SDL_GPUBuffer *Solids = nullptr;
		TargetPipeline Motion;
		TargetPipeline PaintedMotion;
		TargetPipeline RoundMotion;
		TargetPipeline RoundRiverMotion;
		TargetPipeline Absorb;
		TargetPipeline Scatter;
		SDL_GPUComputePipeline *Simulate = nullptr;
		SDL_GPUComputePipeline *Remember = nullptr;
		SDL_GPUComputePipeline *CountSolids = nullptr;
		bool SimulateTried = false;
		bool RememberTried = false;
		bool SolidsTried = false;
		// Whether `Solids` are those of the picture that is mirrored now.
		bool SolidsKnown = false;
		bool PipelinesTried = false;
		bool MotionTried = false;
		bool UnderwaterTried = false;
		// Whether a view whose images do not line up has been reported, and a device without
		// room for a shore or a river.
		//@{
		bool MismatchReported = false;
		bool RoomReported = false;
		//@}

		WaterResources() = default;
		WaterResources(const WaterResources &) = delete;
		WaterResources &operator=(const WaterResources &) = delete;
		~WaterResources();

		WaterPipelines &Pipelines() {
			return *this;
		}
		// Null for a world without water.
		const WaterSet *Find(core::Name owner) const;
		// Its rows; `ReleaseWorld` takes its cells too.
		void Release(WaterSet &set);
		void Release(WaterCells &cells);
		void Release(WaterShoreMemory &memory);
		void ReleaseWorld(WaterSet &set);
		// The `Ground` of a scratch, made when it has none, or null without memory for it.
		SDL_GPUTexture *EnsureGround(WaterScratch &scratch) const;
		// The same for its `PaintedBack`.
		SDL_GPUTexture *EnsurePaintedBack(WaterScratch &scratch) const;
		// The same for its `Falls`.
		SDL_GPUTexture *EnsureFalls(WaterScratch &scratch) const;
		// Copies for a view of this size, or null when the device refuses.
		WaterScratch *EnsureScratch(
			uint32_t width,
			uint32_t height,
			SDL_GPUTextureFormat format,
			uint64_t frame,
			SDL_GPUTextureFormat depthFormat = SDL_GPU_TEXTUREFORMAT_R32_FLOAT
		);
		// The grid indices and the empty row buffer, uploaded on first use.
		bool EnsureBuffers(SDL_GPUCommandBuffer *command);
		// Puts the pieces of `set`'s rivers a view can see on the device, where they are
		// not there already.
		bool UploadSections(
			SDL_GPUCommandBuffer *command,
			WaterSet &set,
			const glm::mat4 &viewProjection,
			const core::Vector3 &eye,
			uint64_t frame
		);
		// Fills one more image a frame of the maps `field` has, so that a new map costs no
		// frame more than that, and lets go of those no world has any more.
		//
		// @return False when there is nothing to bind for water without a shore. A map the device
		//         has no room for is left out.
		bool UploadShores(SDL_GPUCommandBuffer *command, const water::WaterField &field, uint64_t frame);
		// The same for a world, and settles what its shores are drawn with.
		bool UploadShores(SDL_GPUCommandBuffer *command, WaterSet &set, uint64_t frame);
		// Whether a map `field` has is still on its way to the device.
		[[nodiscard]] bool IsFillingShores(const water::WaterField &field, uint64_t frame) const;
		// What to draw `shore` with: its row, and the images of the map and of the one
		// before it. A map that is not whole yet is left out.
		WaterShoreRow
		ShoreRowOf(const water::ShoreView &shore, std::array<SDL_GPUTexture *, 2> &images) const;
		// `shore` without the maps that are not whole yet, as `ShoreRowOf` draws it.
		[[nodiscard]] water::ShoreView ShownShore(const water::ShoreView &shore) const;
		// Carries what waves left on every shore of `set` on to its water clock, with
		// `Remember`, where the view sees it. Returns the dispatches recorded. The images are
		// made a pair a frame before that, for a shore that is near or in sight.
		uint32_t StepShoreMemory(
			SDL_GPUCommandBuffer *command,
			WaterSet &set,
			const glm::mat4 &viewProjection,
			const core::Vector3 &eye,
			SDL_GPUSampler *nearest,
			SDL_GPUSampler *smooth,
			uint64_t frame
		);
		// Finds the parts of a picture that hold anything solid, with `CountSolids`, for the
		// surfaces that mirror it next. Returns the dispatches recorded.
		//
		// @param depth Metres along the view, and `farPlane` or nearly so in the sky.
		// @param bed   The bed of a sea round a ball, which counts as open.
		uint32_t FindSolids(
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *depth,
			SDL_GPUSampler *nearest,
			float farPlane,
			const SeabedRows &bed
		);
		// Whether the images for what waves leave are still being made for a view.
		[[nodiscard]] bool IsMakingMemories(const WaterSet &set, uint64_t frame) const;
		[[nodiscard]] bool RemembersShore(const WaterSet &set, ecs::Entity body) const;
		// What is left on the shore of `body`, dry and without foam while nothing remembers it.
		[[nodiscard]] ShoreLeft ShoreLeftOf(const WaterSet &set, ecs::Entity body) const;
		// `region`'s ground, targets and first state on the device, where they are
		// not there already.
		bool UploadCells(SDL_GPUCommandBuffer *command, WaterCells &cells, const water::WaterRegion &region);
		// The rows to draw straight from what the authority sent, for a pipeline or a
		// device that cannot step them.
		bool
		UploadDrawnCells(SDL_GPUCommandBuffer *command, WaterCells &cells, const water::WaterRegion &region);
		// Steps `cells` by `steps` times `input.Seconds`, each step going `steer` of
		// the way to the target. Returns the dispatches recorded.
		//
		// @param deepest Metres of the deepest water, as `StepShallow` would find it.
		uint32_t StepCells(
			SDL_GPUCommandBuffer *command,
			WaterCells &cells,
			const water::ShallowGrid &grid,
			const water::ShallowInput &input,
			float deepest,
			int32_t steps,
			float steer
		);
	};

	// The size of the image over the box of `map`, with no piece reached yet.
	ShoreReach EmptyReachOf(const water::ShoreMap &map);

	// Adds the pieces that waves of one heading of `map` come to, or foam of theirs does.
	void MarkReach(const water::ShoreMap &map, size_t heading, ShoreReach &reach);

	// The pieces of the image over the box of `shore`, all of them, those that the waves of
	// either map reach first. Row in the high half.
	//
	// @param now  Of `shore.Map`, all headings.
	// @param last Of `shore.Last`, or null without one.
	// @return How many waves reach.
	size_t ShorePiecesOf(
		const water::ShoreView &shore,
		const ShoreReach &now,
		const ShoreReach *last,
		std::vector<uint32_t> &pieces
	);

	// More than the crests of any waves are squeezed.
	inline constexpr float NO_WHITE_CRESTS = 2.0f;

	// The waves of level water for its shaders.
	WaterWaveRows PackWaves(const water::WaveSet &waves);

	// The `WavePoint::Crowding` from which on a crest breaks and is white, so that as much of
	// the sea is as the wind would have.
	//
	// @param windSpeed Metres a second over them, or zero for the one their height tells of.
	float WhiteCrestsFrom(const water::WaveSet &waves, float windSpeed);

	// What the waves of a shore reach, in the world.
	//
	// @param row A body's, with its shore filled in from `map`.
	core::AABB ShoreBoundsOf(const WaterBodyRow &row, const water::ShoreMap &map);

	// A buffer holding `bytes`, uploaded now: `into`, or a new one when that is null.
	// Null when the device refuses.
	//
	// @param room   Bytes a new one holds, when that is more.
	// @param offset Where in it they go. What lies elsewhere stays when it is not zero.
	SDL_GPUBuffer *UploadWaterRows(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		SDL_GPUBufferUsageFlags usage,
		std::span<const std::byte> bytes,
		SDL_GPUBuffer *into,
		std::string_view label,
		uint32_t room = 0,
		uint32_t offset = 0
	);

	// The lake or sea each end of one stretch of a river runs into, or the larger stream its
	// last one does, if any: inside that shore its surface fades into the other's.
	//
	// @param bodies `field.Bodies` packed, in their order.
	std::array<WaterJoin, 2> JoinsOf(
		std::span<const WaterDraw> bodies,
		const water::WaterField &field,
		const WaterRiver &river,
		uint32_t stretch
	);

	// Whether a body ends in the air at its sides and its bottom, so that it is seen through as
	// a whole: a box, or water that was painted.
	bool StandsInAir(const water::CompiledWater &body);

	// Whether all rays of a view start in one place.
	bool HasEye(const glm::mat4 &viewProjection);

	// Where a surface `surface` metres high is seen from, for its grid and its reach.
	//
	// @param flat Whether the picture on screen has parallel rays. Its eye, and that of a
	//             mirror in it, stands far off, so the answer is a place over the middle of
	//             the picture, as high as a lens of 70 degrees shows the same from.
	//             Otherwise it is `eye`.
	core::Vector3
	WaterEye(const glm::mat4 &viewProjection, const core::Vector3 &eye, float surface, bool flat);

	// Lays a grid over the part of a surface an eye can see: even near the eye and
	// stretched toward the far shore. Writes `Grid` and `Stretch`, and for an ocean how
	// far its last vertices stand, as `Extent`.
	//
	// @param eye What `WaterEye` gives.
	// @return The index into `WATER_GRID_SIDES` to draw.
	size_t PlaceWaterGrid(WaterBodyRow &row, WaterKind kind, const core::Vector3 &eye);

	// One axis of `WaterBodyRow::Stretch`, for a grid that begins with `spacing` metres a quad in
	// its middle and ends `reach` metres from there.
	glm::vec2 WaterStretch(float spacing, float side, float reach);

	// The part of a row that only says what the water of `body` looks like, and the picture that
	// has for its light.
	//
	// @param seconds The water clock.
	WaterBodyRow WaterLookOf(ecs::Store &store, ecs::Entity body, double seconds, core::Name &net);

	// What water a view can have on screen.
	class WaterSight {
	  public:
		// @param eye  World position of the eye.
		// @param flat As `WaterEye` takes it.
		WaterSight(const glm::mat4 &viewProjection, const core::Vector3 &eye, bool flat);

		// Whether any of `bounds` can be on screen.
		[[nodiscard]] bool Sees(const core::AABB &bounds) const;
		// The pieces of `river` on the device that can be on screen, from spring to mouth, each
		// stretch after the one it runs into.
		[[nodiscard]] std::vector<RiverRun> RunsOf(const WaterSet &set, WaterRiver &river) const;

		[[nodiscard]] const glm::mat4 &Matrix() const {
			return ViewProjection;
		}
		// Where a surface `surface` metres high is seen from, see `WaterEye`.
		[[nodiscard]] core::Vector3 EyeOver(float surface) const {
			return WaterEye(ViewProjection, Eye, surface, Flat);
		}

	  private:
		glm::mat4 ViewProjection;
		core::Vector3 Eye;
		bool Flat;
		graph::Frustum Sides;
	};

	// The bodies of a world that a view has on screen, found once for all its passes.
	struct WaterSeen {
		// Indices into `WaterSet::Bodies`. Rivers after the water their mouths fade into, and then
		// the boxes in the air, the furthest first.
		std::vector<uint32_t> Bodies;
		// One for each of `WaterSet::Rivers`.
		std::vector<std::vector<RiverRun>> Runs;
	};

	// Also finds the joins of the stretches in sight that `set` does not know yet.
	WaterSeen SeenOf(WaterSet &set, const WaterSight &sight);

	// Splits what is `seen` where a box of water stands before other water, which has to be in
	// the copy of the picture that the box is seen through.
	std::vector<WaterSeen> InTurns(const WaterSet &set, WaterSeen seen, const glm::mat4 &viewProjection);

	// Whether an eye sees a box, `frame` and half its size, through the water of body `index`: it
	// lies in that water or past it. No for one that is partly in it, and for what the eye is in
	// the same water with.
	bool SeenThrough(
		const WaterSet &set,
		size_t index,
		const core::CFrame &frame,
		const core::Vector3 &half,
		const core::Vector3 &eye
	);
}
