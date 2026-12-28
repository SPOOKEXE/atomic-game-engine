#pragma once

// The plants of every `FoliageField` a renderer shows, on the device.
//
// Plants live in one buffer, a run a batch, and stay there while some view shows
// their batch. So do the tables over them: each view keeps the rows of its batches and
// of its species on the device, and sends one again when something in it changed. Each
// frame the device alone looks for what an eye sees:
//
//   cull       files the plants by species and level
//   arguments  gives each draw the count of its bucket
//   draw       one indirect draw a material run, in the foliage and shadow nodes
//
// A view's own eyes are the camera and the sun's maps. The pictures inside the view,
// mirrors and doorways, are eyes too: their node asks for them just before it draws them.
//
// **Room is made on the CPU, for wherever the eye looks.** An eye's buckets are sized from
// the levels a batch's box can reach by its distance, some metres more than it is, so the
// device never runs out and never reads a count back. That walk over the batches is made
// again only when the eye has gone those metres or the plants are others. Turning about
// changes no table: a frame only asks which fields are in sight, for the draws they need.
// The sun's two wide maps are kept while nothing in them changes, which only the batches
// in their sight can tell, so for them the walk is exact and their plants are filed once.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "capture/PictureLighting.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/render/foliage/FoliageView.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {
	// The most plants on the device at once, 256 MiB of them.
	inline constexpr uint32_t MAXIMUM_RESIDENT_PLANTS = 1u << 23;
	// The most plants one frame uploads. The rest follow in the next frames, so a
	// forest that appears whole costs several frames a little and none a lot.
	inline constexpr uint32_t MAXIMUM_PLANTS_UPLOADED = 1u << 20;
	// How far from the eye plants cast into the sun's maps and widen its fit, in
	// metres. The near map reaches 96; past this the far map's texels are coarser than
	// a crown.
	inline constexpr float FOLIAGE_SHADOW_REACH = 512.0f;
	// Texels a side of the map of crowns, metres a texel, and the smallest crown it shows, as
	// a radius in texels.
	inline constexpr uint32_t CROWN_SIDE = 512;
	inline constexpr float CROWN_TEXEL = 1.0f;
	inline constexpr float CROWN_LEAST = 0.5f;
	// Texels of the map one of the first copied level is across.
	inline constexpr uint32_t CROWN_ROWS_SKIP = 2;
	// Plants one group of `foliage-cull.comp` looks at.
	inline constexpr uint32_t FOLIAGE_CHUNK = 64;

	// Rows of `foliage-common.glsl`.
	//@{
	struct FoliageBatchRow {
		glm::vec4 Position{0.0f};
		glm::vec4 Rotation{0.0f, 0.0f, 0.0f, 1.0f};
		// First plant, count, species, and `Run::Serial`, which no shader reads.
		std::array<uint32_t, 4> Range{};
		// The box round the origins of its plants in the field's frame, with the scales of the
		// smallest and the largest.
		glm::vec4 Low{0.0f}, High{0.0f};
	};
	static_assert(sizeof(FoliageBatchRow) == 80);

	struct FoliageSpeciesRow {
		glm::vec4 Centre{0.0f};
		glm::vec4 Starts{0.0f};
		glm::vec4 Shape{0.0f};
		glm::vec4 Wind{0.0f};
		std::array<uint32_t, 4> Levels{};
		glm::vec4 Crown{0.0f};
		glm::vec4 Shrink{1.0f, 1.0f, 1.0f, 0.0f};
	};
	static_assert(sizeof(FoliageSpeciesRow) == 112);
	//@}

	// The ball a plant's leaves fill.
	struct FoliageCrown {
		glm::vec3 Centre{0.0f};
		glm::vec3 Half{1.0f};
		// How fast light fades in it, for a metre at scale one.
		float Density = 0.0f;
		// `FoliageCoversOf`.
		std::array<glm::vec2, 2> Covers{};
	};

	struct GeometryMesh;

	// Whether a mesh's leaves are flat: nearly all of its area stores the normals of its own
	// triangles, so what is seen from behind is lit from behind. A leaf modelled with both
	// windings over the same corners is not, and neither is a crown with bent normals.
	bool FoliageLiesFlat(std::span<const assets::MeshVertex> vertices, std::span<const uint32_t> indices);

	// The ball that has the middle and the spread of a mesh's triangles, wood and leaves,
	// and how fast light fades in it.
	//
	// @param solid The share of each material run that is no hole, or all of it for a
	//              run past the end.
	FoliageCrown FoliageCrownOf(const GeometryMesh &mesh, std::span<const float> solid);

	// The disc a crown shades on level ground, straight down and on a slant: its radius, and
	// how thick a ball of that radius has to be to stop as much light as the triangles do.
	// Leaves in clumps leave gaps, so this is less than their area says.
	//
	// @param triangles Which of the mesh's count, each leaf once.
	// @param middle    What the discs lie round.
	std::array<glm::vec2, 2> FoliageCoversOf(
		const GeometryMesh &mesh,
		std::span<const uint32_t> triangles,
		std::span<const float> solid,
		const glm::vec3 &middle
	);

	// What `crown-sky.glsl` reads: how much light crowns stop, from above.
	struct CrownMap {
		SDL_GPUTexture *Image = nullptr;
		SDL_GPUSampler *Sampler = nullptr;
		// Its coarser levels, for a shader that has no sampler left.
		SDL_GPUBuffer *Rows = nullptr;
		// xz of its low corner, one over its side in metres, and the height its heights
		// count from. A side of zero is a view no crown shades.
		glm::vec4 Window{0.0f};
	};

	// The world whose plants a view shows.
	std::pair<uint64_t, core::Name> FoliageWorldOf(const View &view);
	// Who has a mesh of a plant, and a picture that mesh wears. What a script made is in the
	// world the plants are from, which for a player's panel is not the world of its parts.
	core::Name FoliageMeshOwner(const RendererAccess::Impl &state, const View &view, const core::Name &name);
	core::Name FoliageTextureOwner(
		const RendererAccess::Impl &state, const View &view, const core::Name &name, const core::Name &mesh
	);
	uint64_t FoliageFieldKey(uint64_t world, const core::Name &name, ecs::Entity source);
	inline glm::vec3 FoliageVector(const core::Vector3 &v) {
		return {v.X, v.Y, v.Z};
	}

	// Who looks at the plants for the view itself. An index of its eyes.
	enum class FoliageEye : uint8_t {
		Camera,
		SunNear,
		SunMiddle,
		SunFar,
		Count,
	};

	// How one eye looks.
	struct FoliageLook {
		bool Used = false;
		glm::mat4 ViewProjection{1.0f};
		// Levels are chosen by the distance from here, times the lens: one for a
		// vertical field of view of 70 degrees at the view's own height.
		core::Vector3 Eye;
		float Lens = 1.0f;
		// With parallel rays, how far away every plant counts as, wherever the camera
		// stands: only its size on the screen matters. Zero with a vanishing point.
		float Away = 0.0f;
		// Whether it draws a shadow, which plants may opt out of.
		bool Casts = false;
		// Metres from the eye past which it draws no plant. Zero is no end, and with
		// parallel rays there is none.
		float Reach = 0.0f;
		// Metres from which on plants thin out up to `Reach`, for a sun map that follows its
		// eye in steps. Zero has them whole up to the end.
		float Thins = 0.0f;
		// Whether the near and far planes cut. A sun map clamps depth instead.
		bool Ends = true;
		// Mesh levels coarser than the camera would draw. `scene::FOLIAGE_LODS`
		// takes the impostor of everything that has one.
		uint32_t Skip = 0;
		// Whether plants fade between levels.
		bool Fades = true;
		// Whether what it sees is drawn into a map that is kept until something in it
		// changes, see `FoliageDevice::Content`.
		bool Kept = false;
	};

	// How much nearer coarser levels start in a picture of fewer lines than their
	// distances are meant for. More lines keep those, so 4K draws no more triangles. Half the
	// distance is the least: a small picture is cheap, and with less a bush right before
	// the camera takes its coarsest mesh.
	//
	// @param shown Lines of the finished picture.
	// @param scale The share of them the profile draws. The finished picture is built up
	//        from several frames and shows more than one, so the lines that count lie
	//        between the two.
	inline float FoliageDetail(uint32_t shown, float scale) {
		constexpr float MEANT_FOR = 1440.0f, LEAST = 0.5f;
		const float lines = float(shown) * std::sqrt(std::clamp(scale, 0.0f, 1.0f));
		return std::clamp(lines / MEANT_FOR, LEAST, 1.0f);
	}

	// Everything a frame's foliage is prepared from.
	struct FoliageFrame {
		std::array<FoliageLook, size_t(FoliageEye::Count)> Looks;
		// Metres a second.
		core::Vector3 Wind;
		// A unit vector to the sun.
		core::Vector3 ToSun{0.0f, 1.0f, 0.0f};
		double Seconds = 0.0;
		// Whether far plants may be impostors, which takes the `impostors` node.
		bool Impostors = false;
		// What every mesh level's distance is multiplied by, and that of an impostor whose
		// species leaves it to the engine. They are meant for a picture 1440 lines high.
		float Detail = 1.0f;
	};

	// What the last prepared view asked of the device, for panels and tests.
	struct FoliageCounts {
		uint32_t Fields = 0;
		uint32_t Batches = 0;
		uint32_t ResidentPlants = 0;
		// Plants of the fields an eye sees that are near enough to be drawn, for each eye.
		std::array<uint32_t, size_t(FoliageEye::Count)> Candidates{};
		std::array<uint32_t, size_t(FoliageEye::Count)> Draws{};
		// Species whose far plants are impostors.
		uint32_t Impostors = 0;
		// Species that are never shown as one, and cast its shade far away.
		uint32_t ImpostorShades = 0;
		// The same for all of its pictures together, and how many saw a plant.
		uint32_t Pictures = 0;
		uint32_t PictureCandidates = 0;
		uint32_t PictureDraws = 0;
		// Species whose far plants are impostors in them.
		uint32_t PictureImpostors = 0;
		// Draws and plants of the map of crowns, in a frame that drew it again.
		uint32_t CrownDraws = 0;
		uint32_t Crowns = 0;
		// Whether what the sun's wide maps draw was still known from a frame before.
		bool WideFiled = false;
	};

	// What bends the plants in one frame, as `foliage-plant.glsl` has it.
	struct FoliageBreeze {
		glm::vec4 Wind{0.0f};
		glm::vec4 Clock{0.0f};
		// `Eye` of `foliage-cull.comp`, which the camera and the sun maps share.
		glm::vec4 Eye{0.0f};
		std::array<glm::vec4, 2 * MAXIMUM_FOLIAGE_TREADS> Treads{};
	};

	// How the plants' own motion is drawn for the `velocity` node.
	struct FoliageMotion {
		// What the depth was drawn with, jitter and all.
		glm::mat4 Drawn{1.0f};
		// This frame's camera and the last one's, neither jittered.
		glm::mat4 Current{1.0f}, Previous{1.0f};
		// Last frame's.
		FoliageBreeze Before;
		// Pixels one metre covers at a distance of one.
		float Focal = 1.0f;
	};

	class FoliageDevice {
	  public:
		// Brings the view's plants to the device and culls them for every used eye,
		// outside any pass.
		void Prepare(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			const FoliageFrame &frame
		);

		// Culls the plants `Prepare` brought for some pictures inside the view,
		// outside any pass. Replaces the pictures asked for before, whose draws must
		// be recorded by then.
		void PreparePictures(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			std::span<const FoliageLook> looks
		);

		// Whether the map of the crowns round an eye has to be drawn again. Call it once
		// after `Prepare`, and `RecordCrowns` when it says so.
		//
		// @param wanted Whether this view reads the map at all.
		bool CrownsDue(const View &view, const core::Vector3 &eye, bool wanted);

		// Draws the map, outside any pass.
		void RecordCrowns(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const View &view);

		// The map of the last prepared view.
		const CrownMap &Crowned() const {
			static constexpr CrownMap NONE;
			return Now != nullptr ? Now->Shade : NONE;
		}

		// Whether an eye has anything to draw.
		bool Draws(FoliageEye eye) const {
			return Now != nullptr && !Now->Own.Eyes.empty() && !Now->Own.Eyes[size_t(eye)].Draws.empty();
		}

		// Tells what one of the sun's wide maps gets drawn from another, or zero without
		// any. Plants stand still in those maps, so wind and feet do not count.
		uint64_t Content(FoliageEye eye) const {
			return Draws(eye) ? Now->Own.Eyes[size_t(eye)].Content : 0;
		}
		// Sends every table again, for a command buffer that never ran.
		void ForgetSent();

		// Whether a picture has.
		bool DrawsPicture(size_t picture) const {
			return Now != nullptr && picture < Now->Inner.Eyes.size() &&
				   !Now->Inner.Eyes[picture].Draws.empty();
		}

		// Draws an eye's plants in the open pass.
		//
		// @return How many draw calls that took.
		uint32_t Draw(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			FoliageEye eye,
			const glm::mat4 &viewProjection,
			TargetFormats formats
		);

		// Draws how far the wind moved the camera's plants since the last frame,
		// over the depth they were drawn into. Plants too far off to move a pixel's
		// twentieth are left out.
		//
		// @return How many draw calls that took.
		uint32_t DrawMotion(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const FoliageMotion &motion,
			TargetFormats formats
		);

		// What bends the last prepared view's plants.
		const FoliageBreeze &Breeze() const {
			return Bent;
		}

		// Draws the plants of one picture, lit, in the open pass. Leaves the pass's
		// pipeline, buffers and uniforms to be set again.
		//
		// @param picture An index of the looks last given to `PreparePictures`.
		// @return How many draw calls that took.
		uint32_t DrawPicture(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			size_t picture,
			const PictureLighting &light,
			TargetFormats formats
		);

		// Draws the plants of one picture that is a map of depth alone, such as the
		// sun's. Leaves the pass's pipeline, buffers and uniforms to be set again.
		uint32_t DrawPictureDepth(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			size_t picture,
			TargetFormats formats
		);

		// Batches whose plants are still on their way to the device.
		size_t Waiting() const {
			return Arriving.size();
		}

		// Whether the wind or a character moved a plant in the frame last recorded.
		bool Moving(uint64_t frame) const {
			return MovedFrame != 0 && MovedFrame + 1 >= frame;
		}

		// The draws the device wrote for an eye of the last prepared view, as
		// `SDL_GPUIndexedIndirectDrawCommand`, and how many. For tests.
		std::pair<SDL_GPUBuffer *, uint32_t> DrawsOf(FoliageEye eye) const {
			if (!Draws(eye)) return {nullptr, 0};
			const Eye &own = Now->Own.Eyes[size_t(eye)];
			return {own.Arguments.Handle, uint32_t(own.Draws.size())};
		}
		// The same for one of the pictures last prepared.
		std::pair<SDL_GPUBuffer *, uint32_t> DrawsOfPicture(size_t picture) const {
			if (!DrawsPicture(picture)) return {nullptr, 0};
			const Eye &inner = Now->Inner.Eyes[picture];
			return {inner.Arguments.Handle, uint32_t(inner.Draws.size())};
		}
		const FoliageCounts &Counts() const {
			return Last;
		}

		// The plants, their number and the frame's tables, for a pass that builds
		// its own structure over them. Null before the first plant arrives.
		SDL_GPUBuffer *Plants() const {
			return Arena.Handle;
		}

		// Drops what one world's fields hold.
		void Forget(SDL_GPUDevice *device, uint64_t world, const core::Name &name);
		void Release(SDL_GPUDevice *device);

	  private:
		struct Buffer {
			SDL_GPUBuffer *Handle = nullptr;
			uint32_t Bytes = 0;
		};

		// Where one batch's plants are.
		struct Run {
			uint32_t First = 0;
			uint32_t Count = 0;
			uint32_t References = 0;
			// Another for every run, since the next one may lie in the same place.
			uint32_t Serial = 0;
			// Held until they are uploaded.
			std::shared_ptr<const std::vector<scene::FoliageInstance>> Waiting;
		};

		struct Held {
			uint64_t World = 0;
			core::Name Name;
			uint64_t Revision = 0;
			uint64_t Seen = 0;
			// By batch, null where the device had no room.
			std::vector<Run *> Runs;
			std::vector<uint64_t> Keys;
			// The scale of its largest plant, for a box round all of them.
			float LargestScale = 0.0f;
			// Whether a batch of it found no room.
			bool Short = false;
			// Whether some of its plants are not on the device yet, and a number that is another
			// whenever some arrived or it holds others.
			bool Waits = false;
			uint64_t Version = 0;
		};

		// A species as this frame draws it.
		struct Ladder {
			// Of `FoliageFieldView::SpeciesKeys`.
			uint64_t Key = 0;
			std::array<const MeshEntry *, scene::FOLIAGE_LODS> Meshes{};
			// Levels that are meshes, and with the impostor after them.
			uint32_t MeshCount = 0;
			uint32_t Count = 0;
			const ImpostorAtlas *Impostor = nullptr;
			// Tells its impostor from others, or zero when it may have none.
			uint64_t ImpostorKey = 0;
			// Where the impostor takes over.
			float ImpostorStart = 0.0f;
			// The world that asked, for its textures.
			core::Name ContentOwner;
			FoliageSpeciesRow Row;
			// Of its finest mesh, where its species has a shade.
			FoliageCrown Crown;
			scene::FoliageSpecies Look;
			// Whether every level lies flat, so that no switch between them turns a leaf.
			bool Flat = false;
		};

		struct DrawCall {
			SDL_GPUTexture *Texture = nullptr;
			// Set for an impostor, which has no texture of its own.
			const ImpostorAtlas *Impostor = nullptr;
			glm::vec4 Colour{1.0f};
			glm::vec4 Surface{0.0f};
			// How far its nearest plant is, over that plant's scale.
			float Nearest = 0.0f;
			// How far it leans and shakes at scale one, and how far its top goes when
			// a character pushes it over.
			glm::vec3 Sway{0.0f};
			// `ContentHash` of its shape and its holes. For the sun's maps alone.
			uint64_t Content = 0;
			// Whether nothing of it is in the picture, or its texture is still on its way.
			bool Hidden = false;
		};

		// The rows of a view's batches, whoever looks at them.
		struct Stock {
			Buffer Batches;
			std::vector<FoliageBatchRow> Rows;
			// By field of the view: where it stands and its first row, with the end after them.
			std::vector<core::CFrame> Frames;
			std::vector<uint32_t> First;
			// Tells the view's fields and what they hold from others.
			uint64_t Fields = 0;
			// What the rows were made from. `Version` is another when they are of other plants,
			// and `Content` when a field stands elsewhere as well.
			uint64_t Key = 0, Version = 0, Content = 0;
			// How far fields went in all.
			double Gone = 0.0;
			// The content the device has.
			uint64_t Sent = 0;
		};

		// What an eye wants of a species.
		struct Use {
			// No plant is nearer than this, over its scale, wherever the eye goes before it
			// looks again. For the camera and the pictures alone.
			float Nearest = 1e12f;
			// Plants past where its impostor takes over.
			uint64_t Beyond = 0;
			// Plants a map draws that takes nothing but impostors.
			uint64_t Shading = 0;
		};

		struct Eye {
			// `Rooms` is what `Buckets` starts each frame from.
			Buffer Chunks, Rooms, Buckets, Visible, Table, Arguments;
			// A batch and its first plant to look at.
			std::vector<std::array<uint32_t, 2>> ChunkRows;
			std::vector<std::array<uint32_t, 4>> BucketRows;
			std::vector<std::array<uint32_t, 4>> TableRows;
			std::vector<DrawCall> Draws;
			// Those that are not hidden.
			uint32_t Drawn = 0;
			uint32_t Capacity = 0;
			// By ladder, and the ladders with the nearest first.
			std::vector<Use> Uses;
			std::vector<uint32_t> Order;
			// By field: its plants near enough, the ball round them in its frame, and a bit for
			// each bucket they may be filed in.
			std::vector<uint32_t> Plants;
			std::vector<glm::vec4> Balls;
			std::vector<uint64_t> Masks;
			// Words of one field's bits, and those of all fields in sight together.
			size_t Words = 0;
			std::vector<uint64_t> Shown;
			// Plants of the fields in sight.
			uint32_t Candidates = 0;
			glm::mat4 ViewProjection{1.0f};

			// What the walk over the batches was made for, and a hash of its rows.
			uint64_t Walked = 0, Rows = 0;
			FoliageLook From;
			double Gone = 0.0;
			// See `FoliageDevice::Content`, and the part of it that its batches are.
			uint64_t Content = 0, BatchContent = 0;
			// What the device has, and for a kept map everything its plants were filed from.
			uint64_t ChunksSent = 0, RoomsSent = 0, TableSent = 0, Filed = 0;
		};

		// What some eyes that are drawn together share.
		struct Tables {
			Buffer Species;
			std::vector<FoliageSpeciesRow> SpeciesRows;
			std::vector<Ladder> Ladders;
			std::unordered_map<uint64_t, uint32_t> LadderRows;
			// Never fewer than were asked for, so their buffers are kept.
			std::vector<Eye> Eyes;
			uint32_t BucketCount = 0;
			// The fields the ladders are for, what is in them, and what the device has.
			uint64_t Key = 0, Content = 0, SpeciesSent = 0;
		};

		// What is kept for one picture of one world. Two panels that take turns each keep
		// their own.
		struct Scene {
			uint64_t World = 0;
			core::Name Name;
			const void *Target = nullptr;
			uint64_t Seen = 0;
			// Its fields, as the view has them. For the frame it was prepared in alone.
			std::vector<const Held *> Holds;
			Stock Plants;
			// Those of the view itself, and of the pictures inside it.
			Tables Own, Inner;
			// The map of crowns, where it lies and what it was made from.
			CrownMap Shade;
			glm::vec4 CrownWindow{0.0f};
			uint64_t CrownKey = 0;
			// The part of that key that goes by the fields, and what that was made from.
			uint64_t CrownFields = 0, CrownFrom = 0;
		};

		// One character's way through the plants.
		struct Tread {
			ecs::Entity Source;
			glm::vec3 Feet{0.0f};
			// Follows the feet, so what they left rises again in its own time.
			glm::vec3 End{0.0f};
			float Reach = 0.0f;
			// Runs to one while it is there and to zero after.
			float Force = 0.0f;
			bool Here = false;
			// Whether the feet moved at the trail's `Seconds`.
			bool Walks = false;
		};
		// Those of one world. It is the picture's alone: the world never hears of it.
		struct Trail {
			uint64_t World = 0;
			core::Name Name;
			std::vector<Tread> Treads;
			double Seconds = 0.0;
			world::WorldOrigin Origin;
			uint64_t Seen = 0;
			// Whether anything of them changed at `Seconds`.
			bool Moved = false;
		};

		struct Upload {
			SDL_GPUBuffer *To = nullptr;
			uint32_t Offset = 0;
			const void *From = nullptr;
			uint32_t Bytes = 0;
			// Whether the buffer is written whole and may be swapped for a free one.
			bool Whole = true;
		};

		// Follows a view's characters and picks the ones that bend its plants.
		//
		// @return Whether a plant may stand elsewhere than last frame for them.
		bool FollowCharacters(const View &view, const core::Vector3 &eye, double seconds);
		bool Load(RendererAccess::Impl &state);
		bool LoadCrowns(RendererAccess::Impl &state);
		bool LoadCrownMap(SDL_GPUDevice *device, CrownMap &map);
		void ReleaseCrowns(SDL_GPUDevice *device);
		// Tells the crowns of a view's plants from others, or zero when it has none.
		uint64_t CrownsOf(const View &view) const;
		static void ReleaseCrownMap(SDL_GPUDevice *device, CrownMap &map);
		bool Reserve(SDL_GPUDevice *device, Buffer &buffer, uint64_t bytes, SDL_GPUBufferUsageFlags usage);
		// Finds or makes the runs of a field's batches.
		Held &Hold(const FoliageFieldView &field, uint64_t world, const core::Name &name);
		Run *Take(const scene::FoliageBatch &batch);
		void Drop(uint64_t key);
		void DropField(const Held &held);
		bool Allocate(uint32_t count, uint32_t &first);
		void Free(uint32_t first, uint32_t count);
		bool LiesFlat(const MeshTable &meshes, const MeshEntry &mesh);
		// Completes the ladders `LadderOf` made, before anything is gathered with them.
		void ReadPlants(RendererAccess::Impl &state, const View &view, Tables &tables);
		uint32_t LadderOf(
			RendererAccess::Impl &state,
			const View &view,
			const scene::FoliageSpecies &species,
			uint64_t key,
			Tables &tables
		);
		// The one a view's plants are kept in, made when it has none.
		Scene &SceneOf(const View &view, uint64_t world, const core::Name &name);
		void Drop(SDL_GPUDevice *device, Scene &scene);
		// Brings the ladders of a view's species up to date.
		void ReadLadders(RendererAccess::Impl &state, const View &view, Tables &tables);
		// Lists the rows of a view's batches, when they are others or stand elsewhere.
		void ListBatches(const View &view);
		// Walks the batches for an eye: which are near enough, and the room their plants need at
		// each level.
		void Walk(const FoliageLook &look, bool picture, const Tables &tables, Eye &eye);
		// Whether what it found the last time still holds.
		bool Stands(const FoliageLook &look, bool picture, const Tables &tables, const Eye &eye) const;
		uint64_t WalkedFor(const FoliageLook &look, bool picture, const Tables &tables) const;
		// Finds the fields in sight, and what is drawn of them.
		void Sight(const FoliageLook &look, Eye &eye) const;
		// Lists a draw for each material run of the buckets in use.
		void ListDraws(
			RendererAccess::Impl &state,
			const View &view,
			const FoliageLook &look,
			const Tables &tables,
			Eye &eye
		);
		// Asks for the impostors the far plants of the camera, or of the pictures, would use.
		void WantImpostors(RendererAccess::Impl &state, const View &view, const Tables &tables);
		// Draws the calls `counts` picks of an eye. Meshes and impostors take turns,
		// and `turn` binds a pipeline and its buffers at each, told whether
		// impostors are next.
		//
		// @param viewProjection The matrix `clip` was made of.
		// @param picture Whether they are lit where they are drawn, so that the light has
		//                the first blocks, and seen past a near plane that stands anywhere.
		uint32_t DrawCalls(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const Eye &eye,
			const glm::mat4 &viewProjection,
			const PassClip &clip,
			const std::function<void(bool)> &turn,
			const std::function<bool(const DrawCall &)> &counts,
			bool picture = false
		);
		bool Send(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);
		// Files an eye's plants.
		bool Cull(SDL_GPUCommandBuffer *command, const FoliageLook &look, const Tables &tables, Eye &eye);
		// Everything after the ladders: the walks, the draws, the tables that changed and the
		// cull.
		//
		// @param pictures Whether the looks are of pictures inside the view.
		bool Finish(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			const View &view,
			std::span<const FoliageLook> looks,
			Tables &tables,
			bool pictures
		);
		// Binds what the vertex stage of every plant pass reads.
		void BindPlants(
			RendererAccess::Impl &state,
			SDL_GPUCommandBuffer *command,
			SDL_GPURenderPass *pass,
			const Tables &tables,
			const Eye &eye,
			const PassClip &clip,
			const PassAnchor &anchor,
			bool impostors,
			bool still = false
		);
		// Pipelines that are described first and then built side by side.
		struct Loading {
			std::vector<TargetPipelines::Wanted> Pipelines;
			// Released once they are built.
			std::vector<SDL_GPUShader *> Shaders;
		};
		// Describes what lights plants where they are drawn, from what draws their surface.
		void DescribePicture(
			RendererAccess::Impl &state, Loading &loading, SDL_GPUGraphicsPipelineCreateInfo surface
		);
		// Describes the impostors' pipelines from the meshes'.
		void DescribeImpostors(
			RendererAccess::Impl &state,
			Loading &loading,
			SDL_GPUGraphicsPipelineCreateInfo surface,
			SDL_GPUGraphicsPipelineCreateInfo shadow
		);

		bool Tried = false, MotionTried = false;
		bool Ready = false;
		SDL_GPUComputePipeline *CullPipeline = nullptr;
		SDL_GPUComputePipeline *ArgumentsPipeline = nullptr;
		SDL_GPUShader *Vertex = nullptr, *Fragment = nullptr, *ShadowVertex = nullptr,
					  *ShadowFragment = nullptr;
		TargetPipeline Surface, Shadow, Motion, Picture;
		TargetPipeline ImpostorSurface, ImpostorShadow, ImpostorMotion, ImpostorPicture, ImpostorBake;
		// The six vertices of an impostor's square, counted off.
		Buffer Square;
		bool SquareSent = false;

		Buffer Arena;
		uint32_t ArenaPlants = 0;
		// Free runs by where they start.
		std::map<uint32_t, uint32_t> Spare;
		std::unordered_map<uint64_t, Run> Runs;
		std::vector<Run *> Arriving;
		std::unordered_map<uint64_t, Held> Fields;
		// By mesh revision.
		std::unordered_map<uint64_t, glm::vec2> Sways;
		// `FoliageLiesFlat`, by the same.
		std::unordered_map<uint64_t, bool> Flats;
		// By mesh revision and what `Solid` held for it.
		std::unordered_map<uint64_t, FoliageCrown> Crowns;
		// `ReadPlants`'s own: the share of each run that is not a hole.
		std::vector<float> Solid;
		bool Full = false;

		// What the maps of crowns share.
		SDL_GPUTexture *Thick = nullptr;
		SDL_GPUSampler *CrownSampler = nullptr;
		SDL_GPUGraphicsPipeline *CrownCover = nullptr;
		TargetPipeline CrownClosed;
		SDL_GPUComputePipeline *CrownCopy = nullptr;
		bool CrownsTried = false, CrownsReady = false;

		std::vector<std::unique_ptr<Scene>> Scenes;
		// The last prepared view's, or null when it shows no plant.
		Scene *Now = nullptr;
		uint32_t RunsTaken = 0;
		// The last `Held::Version`, `Stock::Version` or content given out.
		uint64_t Versions = 0;
		std::vector<Upload> Uploads;
		SDL_GPUTransferBuffer *Staging = nullptr;
		uint32_t StagingBytes = 0;
		glm::vec4 Sun{0.0f, 1.0f, 0.0f, 0.0f};
		FoliageBreeze Bent;
		// What `FollowCharacters` answered.
		bool Trodden = false;
		std::vector<Trail> Trails;
		bool Impostors = false;
		float Detail = 1.0f;
		uint64_t Serial = 0;
		uint64_t MovedFrame = 0;
		FoliageCounts Last;
	};

	void ReleaseFoliage(RendererAccess::Impl &state);
	void ForgetFoliage(RendererAccess::Impl &state, uint64_t world, const core::Name &name);
	// Changes every frame while the wind moves a drawn plant, and zero otherwise.
	uint64_t FoliageMotionSignature(const RendererAccess::Impl &state, double seconds);
	// The box round a view's plants that cast, no further than `reach` metres from
	// the eye on each axis, or nothing.
	std::optional<core::AABB>
	FoliageCasterBounds(std::span<const FoliageFieldView> fields, const core::Vector3 &eye, float reach);
}
