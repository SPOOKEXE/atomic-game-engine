#pragma once

// The smooth ground of every world a renderer shows, on the device.
//
// `TerrainChunks` says which chunks are shown and makes their meshes. This holds
// what they come to: blocks of vertices and indices for all grounds, so that worlds of the
// same ground share its chunks. A frame sends a
// bounded share of what has arrived and draws the chunks each eye sees with one
// indirect call for each block. What the ground looks like is `terrain-cover.glsl`, over the
// weights of `terrain-weights.glsl` and the maps of its layers, which are baked into
// two arrays with a slice for each layer.
//
// Everything is placed from the eye, in double until the last step, so ground
// hundreds of kilometres off lies still.

#include "PlanetClimates.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "RoundRiverPaint.hpp"
#include "SceneDepth.hpp"
#include "TerrainBlocks.hpp"
#include "TerrainChunks.hpp"
#include "TerrainRivers.hpp"
#include "TerrainSight.hpp"
#include "TerrainTiles.hpp"
#include "TerrainWoods.hpp"
#include "capture/PictureLighting.hpp"
#include "nodes/DecalPack.hpp"
#include "pipeline/ShaderBuild.hpp"

#include <engine/render/terrain/TerrainView.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::render {
	// The most of the grounds' meshes one view sends in a frame, unless a single chunk is more.
	inline constexpr uint32_t MAXIMUM_TERRAIN_UPLOAD = 4u << 20;
	// The most vertices and indices all grounds hold: 1 GiB and 512 MiB.
	inline constexpr uint32_t MAXIMUM_TERRAIN_VERTICES = 44'000'000;
	inline constexpr uint32_t MAXIMUM_TERRAIN_INDICES = 1u << 28;
	// The blocks they lie in: 3 and 2 MiB at first, which is about a hundred chunks, and no
	// more than 24 and 16 MiB. Eight indices for a vertex are a few more than chunks have.
	inline constexpr TerrainBlocks::Limits TERRAIN_BLOCK_LIMITS{
		.Smallest = {1u << 17, 1u << 20},
		.Largest = {1u << 20, 1u << 23},
		.All = {MAXIMUM_TERRAIN_VERTICES, MAXIMUM_TERRAIN_INDICES}
	};

	// The most maps one layer reads: colour, normal, roughness, occlusion, height.
	inline constexpr size_t TERRAIN_LAYER_MAPS = 5;

	// The uniforms of `terrain-weights.glsl`, `terrain-cover.glsl` and
	// `terrain-chunk.glsl`.
	//@{
	struct TerrainRuleRow {
		glm::vec4 Slope{0.0f};
		glm::vec4 Height{0.0f};
		glm::vec4 Patch{1.0f, 0.0f, 1.0f, 0.0f};
		glm::vec4 Warmth{0.0f};
		glm::vec4 Damp{0.0f};
	};
	struct TerrainRulesUniforms {
		glm::vec4 Anchor{0.0f};
		std::array<TerrainRuleRow, scene::MAXIMUM_TERRAIN_LAYERS> Rows{};
		// xyz: the anchor in the view's own metres, where the map of crowns lies.
		glm::vec4 Eye{0.0f};
		// xyz the way up at the anchor, w metres from it to the middle of the body, zero on flat ground.
		glm::vec4 Round{0.0f};
		// xyz the anchor from that middle in the noise's repeat, w how many bodies there are.
		glm::vec4 Place{0.0f};
		// The middles from the anchor and the radii, that of `Round` first.
		std::array<glm::vec4, scene::MAXIMUM_PLANETS> Bodies{};
		// Of each its temperature, the height of its sea, which cube of `PlanetClimates` is its,
		// below zero for none yet, and half the texels of a face.
		std::array<glm::vec4, scene::MAXIMUM_PLANETS> Airs{};
	};
	struct TerrainColoursUniforms {
		std::array<glm::vec4, scene::MAXIMUM_TERRAIN_LAYERS> Rows{};
		std::array<glm::vec4, scene::MAXIMUM_TERRAIN_LAYERS> Places{};
		std::array<glm::vec4, scene::MAXIMUM_TERRAIN_LAYERS> Wraps{};
		glm::vec4 Kind{0.0f, 1.0f, 0.0f, 0.0f};
		glm::vec4 Rivers{0.0f};
		glm::uvec4 RiverRows{0u};
		glm::vec4 RiverColour{0.0f};
		glm::vec4 RiverClear{1.0f};
		std::array<glm::vec4, scene::MAXIMUM_TERRAIN_LAYERS / 4> Dullness{};
		std::array<glm::vec4, scene::MAXIMUM_TERRAIN_LAYERS> Scatter{};
		// Where in the arrays each layer's maps lie, four to a row.
		std::array<glm::uvec4, scene::MAXIMUM_TERRAIN_LAYERS / 4> Slices{};
		// The tiles of `TerrainTilesRound` the eye, where it is on the plane of each in the
		// noise's repeat, and `Places` and `Wraps` there, layer after layer.
		glm::ivec4 Tiles{-1};
		std::array<glm::vec4, TERRAIN_NEAR_TILES> TileMetres{};
		std::array<glm::vec4, TERRAIN_NEAR_TILES * scene::MAXIMUM_TERRAIN_LAYERS> TilePlaces{};
		std::array<glm::vec4, TERRAIN_NEAR_TILES * scene::MAXIMUM_TERRAIN_LAYERS> TileWraps{};
		std::array<glm::vec4, 3> RiverWindow{};
		// xyz the eye of the picture from the anchor. Zero for the camera, which stands there.
		glm::vec4 Eye{0.0f};
	};
	struct TerrainTurfUniforms {
		std::array<glm::vec4, scene::MAXIMUM_TERRAIN_LAYERS> Rows{};
		std::array<glm::vec4, scene::MAXIMUM_TERRAIN_LAYERS> Colours{};
		glm::vec4 Eye{0.0f};

		bool operator==(const TerrainTurfUniforms &) const = default;
	};
	struct TerrainDrawUniforms {
		PassClip ViewProjection;
		glm::vec4 Morph{0.0f};
		// `TerrainChunks::Slides`.
		std::array<glm::vec4, (scene::TERRAIN_LEVELS + 3) / 4> Slides{};
		// `TerrainShiftOf`.
		glm::vec4 Shift{0.0f};
		// xyz where places are measured from, in the view's own metres.
		glm::vec4 At{0.0f};
		// `TerrainRulesUniforms::Round`.
		glm::vec4 Round{0.0f};
	};
	//@}

	// The layer rules for whoever covers ground from an anchor of its own.
	//
	// @param anchor Metres from the world's zero.
	// @param round The bodies of the ground, or null for flat ground. Heights are over the one
	//        nearest to the anchor.
	// @param climates Texels a face of the pictures of their climates is long, zero for none.
	TerrainRulesUniforms TerrainRulesFor(
		std::span<const scene::TerrainLayer> layers,
		const std::array<double, 3> &anchor,
		const scene::RoundGround *round = nullptr,
		uint32_t climates = 0
	);

	// The colours and the maps' places from the same anchor. An index without a layer
	// has what the one before it has, and bare ground what the lowest has.
	//
	// @param maps The layers' materials, in their order. Layers past its end have none.
	TerrainColoursUniforms TerrainColoursFor(
		std::span<const scene::TerrainLayer> layers,
		std::span<const scene::MaterialMaps> maps,
		const std::array<double, 3> &anchor,
		const scene::RoundGround *round = nullptr
	);

	// The far grass of the layers, for `terrain-turf.glsl`. An index without a layer has none,
	// and neither has a layer that starts at a distance.
	//
	// @param focalPixels How many pixels a metre is one metre from the eye.
	// @param begins What the distance is multiplied by from which a layer's grass stands.
	TerrainTurfUniforms
	TerrainTurfFor(std::span<const scene::TerrainLayer> layers, float focalPixels, float begins = 1.0f);

	// Whether a layer with far grass may lie anywhere on a chunk, by what `TerrainWeightsWide`
	// lets a layer cover.
	//
	// @param painted The layers painted on it, a bit for each.
	// @param low, high Metres over the world's zero that it lies between.
	bool TerrainMayHaveTurf(
		const TerrainTurfUniforms &turf,
		const TerrainRulesUniforms &rules,
		uint32_t painted,
		double low,
		double high
	);

	// Which slices of far grass are drawn over a chunk.
	struct TerrainTurfSlices {
		// Metres the tallest grass of any layer stands.
		float Tall = 0.0f;
		// Metres from the eye between which there is any.
		float From = 0.0f, To = 0.0f;
		float FocalPixels = 0.0f;

		explicit TerrainTurfSlices(const TerrainTurfUniforms &turf);
		// How many a chunk gets whose box is as low and high from the eye, zero for none.
		uint32_t CountOf(const glm::vec3 &low, const glm::vec3 &high) const;
		// Metres one of `count` lies over the ground. The first is the highest, so that it
		// hides what it covers of the others.
		float AboveOf(uint32_t slice, uint32_t count) const;
	};

	// The most slices of far grass over a chunk.
	inline constexpr uint32_t MAXIMUM_TURF_SLICES = 12;

	// What the colour map of a layer counts as while it is not here: about the mean of
	// photographed grass, wood floor, sand, stones and rock. A layer's own colour is a tint of
	// its map, so over plain white the ground would lie there like snow.
	inline constexpr glm::vec3 UNMAPPED_GROUND{0.21f, 0.16f, 0.09f};

	// Whether a material has any map that ground can use.
	bool HasGroundMaps(const scene::MaterialMaps &maps);

	// Whether two layers want the same pixels of the arrays, so that one slice does for both.
	// Their colours and sizes may differ.
	bool SharesGroundMaps(
		const scene::TerrainLayer &layer,
		const scene::MaterialMaps &maps,
		const scene::TerrainLayer &other,
		const scene::MaterialMaps &others
	);

	// Whether a layer stands without the colour of the material it names, because that was
	// never published here or has not arrived. A material that has other maps and no colour
	// is whole without one.
	//
	// @param here Whether the pixels of its colour map are.
	bool LacksGroundColour(const scene::TerrainLayer &layer, const scene::MaterialMaps &maps, bool here);

	// Who looks at the ground for the view itself. An index of its eyes.
	enum class TerrainEye : uint8_t {
		Camera,
		SunNear,
		// A map of 1 km each way, in a world whose far map is too coarse for it.
		SunMiddle,
		// One as wide as plants cast, where that is further and the far one is coarse.
		SunOuter,
		SunFar,
		Count,
	};

	struct TerrainLook {
		bool Used = false;
		// Of places relative to the world's origin.
		glm::mat4 ViewProjection{1.0f};
		// Whether the near and far planes cut. A sun map clamps depth instead.
		bool Ends = true;
		// Draws every chunk in the shape of the level above, with about a quarter of its
		// triangles. For a map whose texels are wider than what that moves.
		bool Above = false;
		// Whose picture it is, relative to the world's origin, and how many pixels a metre is one
		// metre from it. `TerrainFrame` says it for the camera. Far grass stands and layers begin
		// by the way to this eye, so that ground seen through a mouth is the ground behind it.
		// Without a focal length there is no far grass.
		core::Vector3 Eye{};
		float FocalPixels = 0.0f;

		bool operator==(const TerrainLook &) const = default;
	};

	struct TerrainFrame {
		std::array<TerrainLook, size_t(TerrainEye::Count)> Looks;
		// The camera's, relative to the world's origin. Every look draws the shape
		// the camera sees.
		core::Vector3 Eye;
		// Which of the frame's views it is, for two views of one world.
		uint32_t Slot = 0;
		// How many pixels a metre is one metre from the camera.
		float FocalPixels = 0.0f;
		// Of the far grass: what its pixels count for, and what the distance is multiplied by from
		// which it stands. Less makes it thinner and ends it nearer, and nought leaves it out.
		// `QualityScales` has both.
		float TurfDetail = 1.0f, TurfBegins = 1.0f;
	};

	// What the last prepared view's ground came to.
	struct TerrainCounts {
		uint32_t Chunks = 0;
		uint32_t Triangles = 0;
		std::array<uint32_t, size_t(TerrainEye::Count)> Drawn{};
		std::array<uint32_t, size_t(TerrainEye::Count)> DrawnTriangles{};
		// Of the far grass, over all its slices.
		uint32_t TurfTriangles = 0;
		// The same in the pictures inside the view.
		uint32_t PictureTurfTriangles = 0;
		// Boxes that were looked at to tell which chunks are drawn, and the bytes that say
		// it to the device. None while the ground, the eye and the sun are as they were.
		uint32_t Looked = 0;
		uint64_t ListBytes = 0;
		uint32_t ChunksWaiting = 0;
		// `TerrainChunks::FineWithin`, and zero until its colours are there as well.
		float FineWithin = 0.0f;
		// Of the blocks that hold the meshes of every ground, and how many those are.
		uint64_t Bytes = 0;
		uint32_t Blocks = 0;
		// Of the arrays its layers' maps are in, and the slices written this frame.
		uint64_t MapBytes = 0;
		uint32_t SlicesWritten = 0;
		bool Settled = false;
	};

	// What a `TerrainDevice` holds: ground, or the surface of the water painted beside it, which
	// is a field like the ground's, has no layers and is drawn by pipelines of the water's own.
	enum class TerrainUse : uint8_t { Ground, Water };

	// What ground is drawn with, once for every world.
	struct TerrainPipelines {
		TargetPipeline Surface, Shadow, Picture, Mask, WoodedSurface, WoodsSurface;
		// For ground under far grass: the depth of both first, then the colours of what of them is seen.
		TargetPipeline SurfaceDepth, SurfaceSeen, WoodedSeen, TurfDepth, TurfSeen;
		// The same four for a picture that is lit where it is drawn.
		TargetPipeline PictureDepth, PictureSeen, PictureTurfDepth, PictureTurfSeen;
		// For a picture that shows woods from afar.
		TargetPipeline WoodedPictureSeen, WoodsPicture;
		// Those that write the maps of the layers.
		TargetPipeline Layer, Relief, Scatter;
	};

	// The making of them. It stays where it is until they are taken.
	struct TerrainBuild {
		explicit TerrainBuild(const RendererAccess::Impl &state);
		TerrainBuild(const TerrainBuild &) = delete;
		TerrainBuild &operator=(const TerrainBuild &) = delete;

		TerrainPipelines Made;
		ShaderBuild Build;
	};

	class TerrainDevice : TerrainPipelines {
	  public:
		// The uniform block of `terrain-chunk.glsl` in the vertex stages of water, behind the
		// three every surface of water has.
		static constexpr uint32_t WATER_BLOCK = 3;

		explicit TerrainDevice(TerrainUse use = TerrainUse::Ground) : Use(use) {}

		// Moves the ground's work along, sends what is due and works out what each
		// look draws. Before any pass is open.
		//
		// @param ground What `view` shows of it, or null for nothing.
		void Prepare(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			const TerrainView *ground,
			const TerrainFrame &frame
		);

		// The same for the pictures inside the view prepared last, such as mirrors.
		// Between passes, before their pass opens. Pictures that see what they saw the last
		// time send nothing.
		//
		// @param whose Tells these pictures from others of the frame, see `PictureOwner`.
		void PreparePictures(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			uint64_t whose,
			std::span<const TerrainLook> looks
		);

		bool Draws(TerrainEye eye) const {
			return Shown != nullptr && Shown->List.Own[size_t(eye)].Draws(0);
		}
		// Tells what one of the sun's wide maps gets drawn from another, but for the map's
		// matrix, or zero without any. Those maps draw a set of chunks the same wherever the
		// eye stands.
		uint64_t Content(TerrainEye eye) const {
			return Draws(eye) ? ShownContent : 0;
		}
		bool DrawsPicture(size_t picture) const {
			return Shown != nullptr && Inner != nullptr && Inner->Drawn.Draws(picture);
		}

		// Draws the chunks one eye sees in the open pass.
		//
		// @return How many draw calls that took.
		uint32_t Draw(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			TerrainEye eye,
			const glm::mat4 &viewProjection,
			TargetFormats formats
		);
		// Draws the depth of the ground the camera sees where `Draw` would begin with it, for a pass that
		// comes before and has much to hide behind hills. `Draw` leaves it out then.
		//
		// @param pass One with the targets of `Draw`'s.
		// @return How many draw calls that took.
		uint32_t DrawDepth(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const glm::mat4 &viewProjection,
			TargetFormats formats
		);
		// Says in `info` how a chunk's vertices lie, for a pipeline that draws water.
		static void DescribeVertices(SDL_GPUGraphicsPipelineCreateInfo &info);
		// Draws the chunks of water that a picture, or without one the camera, sees with the
		// pipeline and all else that is bound. Only the vertices, the indices and the vertex
		// uniform block `WATER_BLOCK` are set.
		//
		// @return How many draw calls that took.
		uint32_t DrawWater(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			std::optional<size_t> picture,
			const glm::mat4 &viewProjection
		);
		// The same for a picture, lit. Leaves the pass's pipeline, buffers and
		// uniforms to be set again.
		uint32_t DrawPicture(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			size_t picture,
			const PictureLighting &light,
			bool toneMapped,
			TargetFormats formats
		);

		// The same for a picture that is a map of depth alone, such as the sun's.
		uint32_t DrawPictureDepth(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			size_t picture,
			TargetFormats formats
		);

		// How the view prepared last draws its ground, for decals on it. The handle and
		// the tags are the caller's.
		DecalGround DetailOf(const TerrainView &ground) const;
		// Where the view prepared last changes rivers for paint, as `RiverSwitch` takes it:
		// xyz the place its ground is drawn from, w `perMetre`. Zero without painted rivers.
		glm::vec4 RiverSwitch() const {
			return Shown != nullptr ? glm::vec4(Eye, RiverMetres) : glm::vec4(0.0f);
		}
		// Writes one mark where an `InstanceMask`'s pass shows the ground.
		//
		// @param picture One of the pictures prepared last, or none for the camera.
		// @param within  Where the marks are wanted. Chunks outside may be left out.
		// @return How many draw calls that took.
		uint32_t DrawMask(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			std::optional<size_t> picture,
			const glm::mat4 &viewProjection,
			uint8_t mark,
			const core::AABB &within,
			TargetFormats formats
		);

		// Whether ground is still on its way, so a still world has to be drawn again.
		bool Arriving(uint64_t frame) const {
			return frame <= ArrivedFrame + 1;
		}
		const TerrainCounts &Counts() const {
			return Last;
		}

		// Whether the pipelines are on their way behind the frames.
		bool Awaited() const {
			return Making != nullptr;
		}

		// Tasks that have not ended, for grounds that are seen and for those that no longer are.
		size_t Working() const {
			return Ends.Outstanding() + Pool.Working();
		}

		// Says whether the frame prepared last was submitted. What one that was not should
		// have carried is sent again.
		void Settle(bool submitted);

		void Forget(RendererAccess::Impl &state, uint64_t world, const core::Name &name);
		void Release(RendererAccess::Impl &state);

	  private:
		struct Buffer {
			SDL_GPUBuffer *Handle = nullptr;
			uint32_t Bytes = 0;
		};
		// The buffers of one of `Rooms`.
		struct Block {
			SDL_GPUBuffer *Vertices = nullptr, *Indices = nullptr;
		};
		// A slice of far grass over a chunk: `TerrainChunkRow`, then metres over the ground.
		struct TurfRow {
			glm::vec4 Chunk, Slice;
		};
		// Draws of chunks in one block, which one call makes.
		struct Run {
			uint32_t Block = 0, First = 0, Count = 0;
			// Whether anything may grow on its chunks. Only `PartByGrowth` ever says no.
			bool Grown = true;
		};
		// The draws of some looks that share a buffer.
		struct Calls {
			// What one look draws.
			struct Look {
				glm::mat4 View{1.0f};
				uint32_t FirstRun = 0, Runs = 0, Chunks = 0;
				// Whether it draws the level above, see `TerrainLook::Above`.
				bool Above = false;
			};
			Buffer Arguments;
			std::vector<SDL_GPUIndexedIndirectDrawCommand> Rows;
			std::vector<Run> Runs;
			std::vector<Look> Looks;

			bool Draws(size_t look) const {
				return look < Looks.size() && Looks[look].Chunks != 0;
			}
			std::span<const Run> RunsOf(size_t look) const {
				return std::span(Runs).subspan(Looks[look].FirstRun, Looks[look].Runs);
			}
		};

		// What one view draws, as it was last sent. A still view sends nothing, and one that
		// moves only the draws of those looks that moved with it.
		struct Listed {
			// `TerrainChunks::ShownSerial`, or zero when it has to be sent again.
			uint64_t Set = 0;
			// What the places in `Table` are counted from, in voxels. Whole numbers.
			std::array<double, 3> Base{};
			// The origin that `Looks` are from.
			std::array<int64_t, 3> OriginSteps{};
			float OriginStep = 0.0f;
			std::array<TerrainLook, size_t(TerrainEye::Count)> Looks;
			std::array<uint32_t, size_t(TerrainEye::Count)> Triangles{};
			// Of the chunks, see `TerrainChunkRow`.
			Buffer Table;
			// Of one look each.
			std::array<Calls, size_t(TerrainEye::Count)> Own;
			// The camera's chunks again with a slice of far grass each, their rows, and what
			// they were listed for.
			//@{
			Calls Turf;
			Buffer TurfTable;
			TerrainTurfUniforms TurfOf;
			uint64_t TurfLayers = 0;
			std::shared_ptr<const scene::TerrainWorks> TurfWorks;
			uint32_t TurfTriangles = 0;
			//@}
			// Those with the shell of crowns, whose rows are in `TurfTable` too.
			//@{
			Calls Woods;
			glm::vec4 WoodsOf{0.0f};
			//@}
			// Made for a set, whoever looks.
			uint64_t SightSet = 0;
			TerrainSight Sight;
			uint32_t AllTriangles = 0;
			// Whether the frame that carried it has not been submitted yet.
			bool Carried = false;
		};
		// The same for some pictures inside a view, which are prepared together.
		struct Pictured {
			uint64_t Whose = 0, Seen = 0;
			uint64_t Set = 0;
			std::array<int64_t, 3> OriginSteps{};
			float OriginStep = 0.0f;
			std::vector<TerrainLook> Looks;
			Calls Drawn;
			// Far grass over it, as `Listed` has it, and what the rows are counted from.
			//@{
			Calls Turf;
			Buffer TurfTable;
			std::vector<TerrainTurfUniforms> TurfOf;
			std::array<double, 3> Base{};
			uint64_t TurfLayers = 0;
			std::shared_ptr<const scene::TerrainWorks> TurfWorks;
			uint32_t TurfTriangles = 0;
			//@}
			// The shells of crowns, whose rows are in `TurfTable` too, and what each was listed for.
			//@{
			Calls Woods;
			std::vector<glm::vec4> WoodsOf;
			//@}
			// Whether `PartByGrowth` has asked for all of its chunks.
			bool Parted = true;
		};
		struct Held {
			explicit Held(TerrainChunkPool &pool) : Chunks(pool) {}

			uint64_t World = 0;
			core::Name Name;
			uint64_t Seen = 0;
			TerrainChunks Chunks;
			Listed List;
			std::vector<std::unique_ptr<Pictured>> Pictures;
			// When a planet was first asked for and first shown, for one line of the log.
			uint64_t AskedAt = 0, ShownAt = 0;
			bool Told = false;
			// The last of its `Landings` whose ground was whole.
			uint32_t Landed = 0;
		};

		// The maps of one world's layers, shared by every view of it.
		struct Cover {
			uint64_t World = 0;
			core::Name Name;
			uint64_t Seen = 0;
			// `Scatters` is there while a layer has a map of what it scatters.
			SDL_GPUTexture *Colours = nullptr, *Reliefs = nullptr, *Scatters = nullptr;
			uint32_t Side = 0;
			// The first layer of each slice. Layers of one material share theirs.
			std::vector<uint32_t> Firsts;
			// What each slice was made of.
			std::vector<uint64_t> Slices;
			// The same of `Scatters`, zero for a layer without one.
			std::vector<uint64_t> ScatterSlices;
		};

		bool Load(RendererAccess::Impl &state);
		bool Reserve(SDL_GPUDevice *device, Buffer &buffer, uint64_t bytes, SDL_GPUBufferUsageFlags usage);
		// Makes the buffers of a block that was opened.
		bool OpenBlock(SDL_GPUDevice *device, size_t block);
		// Releases the buffers of blocks nothing is in.
		//
		// @param all Whether none is kept for what comes next.
		void CloseBlocks(SDL_GPUDevice *device, bool all);
		Held &HoldOf(const View &view, uint32_t slot);
		void DropHeld(RendererAccess::Impl &state, Held &held);
		static void DropPictured(RendererAccess::Impl &state, Pictured &pictures);
		// Ends a ground without waiting for the work that is being done for it.
		void LetGo(RendererAccess::Impl &state, std::unique_ptr<Held> held);
		// Takes back the room of chunks no ground holds, and closes the blocks that empties.
		void TendChunks(RendererAccess::Impl &state);
		void SendChunks(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, Held &held);
		// Brings the arrays up to what the layers' materials are now, and picks what the
		// passes read. Between passes.
		void CoverGround(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const View &view);
		// Says in `Colours` how the rivers far off look, and picks their table. Between passes.
		void CoverRivers(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const TerrainView &ground,
			const std::array<double, 3> &eye,
			float detail
		);
		void DropCover(RendererAccess::Impl &state, Cover &cover);
		// A clip matrix of places relative to the world's origin, for ones relative to
		// the eye.
		glm::mat4 FromEye(const glm::mat4 &viewProjection) const;
		// The eye of a picture from the anchor.
		glm::vec3 EyeOf(const TerrainLook &look) const;
		// Lists the chunks each look sees.
		void ListChunks(std::span<const TerrainLook> looks, Calls &calls);
		// Tells the device what the view draws, unless it knows. `false` when it was refused.
		bool SendList(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const TerrainView &ground,
			Held &held,
			const TerrainFrame &frame,
			const std::array<double, 3> &anchor,
			double step,
			float voxel
		);
		bool Send(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			std::span<const std::pair<Buffer *, std::span<const std::byte>>> uploads
		);
		// Tells the vertex stage of a ground pass where a look is.
		void PushDraw(SDL_GPUCommandBuffer *command, const PassClip &fromEye, bool above);
		void BindBlock(SDL_GPURenderPass *pass, uint32_t block, const Buffer &rows);
		// Lists the slices of far grass over the chunks a look sees, after those of the looks before
		// it, and their rows in `TurfRows`.
		//
		// @param ground The chunks, and `look` whose they are.
		// @param eye From the anchor.
		// @return How many triangles they are.
		uint32_t ListTurf(
			const Calls &ground,
			size_t look,
			const TerrainTurfUniforms &turf,
			const glm::vec3 &eye,
			const scene::TerrainWorks *works,
			Calls &calls
		);
		// Parts the runs of some looks into chunks on which plants may grow and others, by `Growth`. A chunk
		// it has not got to yet counts as one with plants.
		//
		// @return Whether it got to all of them.
		bool PartByGrowth(Calls &calls);
		// Lists the shell of crowns over the chunks a look sees, after those of the looks before it, and
		// their rows in `TurfRows` after the grass.
		//
		// @param woods `Eye` of its `TerrainWoodsUniforms`.
		// @param eye   From the anchor.
		void ListWoods(
			const Calls &ground, size_t look, const glm::vec4 &woods, const glm::vec3 &eye, Calls &calls
		);
		// Binds what the ground's own colours are read from.
		void BindCover(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const TerrainColoursUniforms &colours,
			const TerrainTurfUniforms &turf
		) const;
		// Binds what the vertices of the shell of crowns are placed by.
		void BindWoods(SDL_GPUCommandBuffer *command, SDL_GPURenderPass *pass) const;
		// The rows the ground's shaders read: the view's crowns, then the rivers.
		std::array<SDL_GPUBuffer *, 2> CoverRows(const RendererAccess::Impl &state) const;
		// Draws what a look sees.
		//
		// @param rows  Of the instances.
		// @param grown Of all runs, or of those alone that `PartByGrowth` found so.
		// @return How many draw calls that took.
		uint32_t DrawCalls(
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const Calls &calls,
			size_t look,
			const PassClip &fromEye,
			const Buffer &rows,
			std::optional<bool> grown = {}
		);
		// Fills `cover.Scatters` with the layers' maps of what they scatter, those that arrived, and
		// tells the shaders which there are.
		void CoverScatter(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			Cover &cover,
			const TerrainView &ground,
			const View &view
		);
		// Makes the smaller levels of some slices of `cover.Reliefs`.
		void ShrinkReliefs(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const Cover &cover,
			std::span<const uint32_t> slices
		);
		const TerrainUse Use;
		bool Tried = false, Ready = false;
		// What is being made behind the frames, which have no ground until then.
		std::shared_ptr<TerrainBuild> Making;
		// Whether there is far grass, and whether pictures have it too.
		bool Turfs = false, PictureTurfs = false, PictureWoods = false;
		// `Serial` when `DrawDepth` was last done.
		uint64_t DepthDrawn = 0;
		SDL_GPUSampler *Tiled = nullptr, *Smooth = nullptr;
		// For ground without maps, which reads none.
		SDL_GPUTexture *Blank = nullptr;
		// What the passes of the view prepared last read.
		std::array<SDL_GPUTexture *, 3> Maps{};
		SDL_GPUBuffer *RiverRows = nullptr;
		// `scene::RiverSwitchMetres` of the ground prepared last, or zero without rivers.
		float RiverMetres = 0.0f;
		bool RiversArriving = false;
		TerrainRivers Rivers;
		RoundRiverPaint RoundRivers;
		PlanetClimates Climates;
		SDL_GPUTexture *ClimateCubes = nullptr;
		TerrainWoodPages WoodPages;
		// Of the view prepared last, or null where no woods go on past its trees.
		SDL_GPUTexture *WoodTable = nullptr;
		// Whether pictures of a climate were on a frame that was not submitted.
		bool ClimatesLost = false;

		// The chunks of every ground, and where they are on the device. Before the grounds,
		// which hold some.
		TerrainChunkPool Pool;
		TerrainBlocks Rooms{TERRAIN_BLOCK_LIMITS};
		// By their number in `Rooms`.
		std::vector<Block> Blocks;
		std::unordered_map<uint64_t, std::unique_ptr<Held>> Grounds;
		std::unordered_map<uint64_t, Cover> Covers;
		// The ground of the view prepared last, or null when it has none to draw.
		Held *Shown = nullptr;
		// Which set of chunks it shows, and from where in the world.
		uint64_t ShownContent = 0;
		std::vector<glm::vec4> ChunkRows;
		std::vector<TurfRow> TurfRows;
		std::vector<uint32_t> Seen;
		// The draws of the look that is being listed, by block.
		std::vector<std::vector<SDL_GPUIndexedIndirectDrawCommand>> Sorted;
		// Where the chunks are drawn from, see `TerrainAnchorOf`, in the view's own metres
		// and in metres from the world's zero.
		glm::vec3 Eye{0.0f};
		std::array<double, 3> Zero{};
		glm::vec4 Morph{0.0f}, Shift{0.0f};
		std::array<glm::vec4, (scene::TERRAIN_LEVELS + 3) / 4> Slides{};
		TerrainRulesUniforms Rules;
		TerrainColoursUniforms Colours;
		TerrainTurfUniforms Turf;
		// As in `TerrainFrame`, for the pictures inside the view.
		float TurfDetail = 1.0f;
		TerrainWoodsUniforms Woods;
		// What `Woods` was made from, and where on that ground anything of it grows.
		//@{
		std::shared_ptr<const scene::FarWoods> WoodsFrom;
		std::shared_ptr<const scene::RoundGround> WoodsOn;
		// The places that somebody cleared there, and what `Rules` measures places from, in metres from the
		// world's zero.
		//@{
		std::shared_ptr<const std::vector<scene::ClearedPlace>> Cleared;
		scene::PlanetPlace ClearedFrom{};
		//@}
		TerrainGrowth Growth;
		//@}
		// Of the pictures prepared last, or null without any.
		const Pictured *Inner = nullptr;
		// The far grass of those that are being prepared.
		std::vector<TerrainTurfUniforms> PictureTurf;
		// And `Eye` of their woods from afar.
		std::vector<glm::vec4> PictureWoodsOf;
		SDL_GPUTransferBuffer *Staging = nullptr;
		uint32_t StagingBytes = 0;
		// What chunks go up through, while they arrive.
		SDL_GPUTransferBuffer *Burst = nullptr;
		uint32_t BurstBytes = 0;
		uint64_t BurstUsed = 0;
		uint64_t Serial = 0;
		uint64_t ArrivedFrame = 0;
		bool Full = false;
		TerrainCounts Last;
		// Where grounds end that are let go, as each waits for its own tasks first, and where the
		// memory that the last place took is given back.
		parallel::TaskScope Ends{
			"terrain ends", parallel::TaskLane::Background, core::ProfileCategory::Terrain
		};
	};

	void ReleaseTerrain(RendererAccess::Impl &state);
	void ForgetTerrain(RendererAccess::Impl &state, uint64_t world, const core::Name &name);
	// Changes every frame while ground is on its way, and zero otherwise.
	uint64_t TerrainMotionSignature(const RendererAccess::Impl &state, double seconds);
}
