#pragma once

// One view's world as the device traces it (R08): a `GeometryScene` kept in step
// with the view's draw rows, the materials and textures those rows wear, the
// lights, and the buffers `ray-scene.glsl` reads.
//
//     RayScene &scene = RaySceneFor(state, view);
//     scene.Sync(state, view);                 // rows, poses, trees, in budget
//     if (scene.Upload(state, command)) scene.Bind(pass, ...);
//
// Private to the renderer. `GeometryRays` and `PathTracer` are its two users.

#include "RendererAccess.hpp"
#include "raytrace/GeometryScene.hpp"
#include "raytrace/RayDoors.hpp"
#include "raytrace/RayGround.hpp"
#include "raytrace/RayHaze.hpp"
#include "raytrace/RayPoints.hpp"
#include "raytrace/RayPoses.hpp"
#include "raytrace/RowMatcher.hpp"
#include "raytrace/SentRows.hpp"
#include "raytrace/SurfaceMeans.hpp"

#include <engine/parallel/Tasks.hpp>
#include <engine/render/SceneLight.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/foliage/FoliageField.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace engine::render {
	struct MeshEntry;
	struct View;

	// Bits of `RayMaterial::Flags`, matched by `ray-scene.glsl`. The low two hold
	// the `scene::AlphaMode`.
	namespace ray_material {
		inline constexpr uint32_t MIRROR = 4;
		inline constexpr uint32_t CUTOUT = 8;
		inline constexpr uint32_t PIXELATED = 16;
		inline constexpr uint32_t LISTED = 32;
		// A box of plants, with leaf a cubic metre in place of a cutoff.
		inline constexpr uint32_t HAZE = 64;
		// Smooth ground, whose layers have the rows after this one.
		inline constexpr uint32_t LAYERS = 128;
		// A plant's mesh, whose corners have a colour and whose instances have a tint. Its
		// transmission is what a leaf scatters out of its far side, not what goes straight on.
		inline constexpr uint32_t PLANT = 256;
		// The skin of something clear all the way through, which bends rays. The next bit is
		// `RAY_LEAVING` in path-common.glsl.
		inline constexpr uint32_t SOLID = 512;
	}

	// One material run of one look, as `ray-scene.glsl` reads it.
	struct RayMaterial {
		glm::vec3 Tint{1.0f};
		uint32_t Flags = 0;
		glm::vec3 Surface{1.0f};
		float Opacity = 1.0f;
		glm::vec3 Emission{0.0f};
		// A cutout's, or the index of refraction of anything else.
		float Cutoff = 0.0f;
		glm::vec4 Base{1.0f};
		// The image's cell in its sheet, and how much of a mirror shows its image, or the
		// metres of a solid that give light its colour.
		glm::vec4 Cell{1.0f, 0.0f, 0.0f, 1.0f};
		// Texture layers here, and `RayLayers::MapOf` them on the device; -1 for none.
		int32_t Colour = -1, Normal = -1, Roughness = -1, Metalness = -1;
		int32_t EmissiveMap = -1, Packed = -1;
		// Channels of the packed map, 4 or more for none.
		uint32_t RoughnessChannel = 255, MetalnessChannel = 255;
		// For haze, the part of a plant that is behind more of it, and what a leaf lets through.
		float Specular = 1.0f, Transmission = 0.0f;
		// A set of tiles: how many rows of ten, and the first one's material row. Of a solid that
		// is no such set the second is the mean of its image, as `packUnorm4x8` has the roots of
		// its colours, or 0 where that is not known.
		uint32_t TileRows = 0, FirstTile = 0;
	};
	static_assert(sizeof(RayMaterial) == 128);

	// One local light, then emissive triangles, in one buffer of rows this size.
	struct RayLight {
		glm::vec3 Position{0.0f};
		float Range = 0.0f;
		glm::vec3 Colour{0.0f};
		float Near = 0.0f;
		glm::vec3 Direction{0.0f, -1.0f, 0.0f};
		float ConeCosine = -1.0f;
	};
	static_assert(sizeof(RayLight) == 48);

	// One emissive triangle. `Power` runs up to one over the list.
	struct RayEmitter {
		uint32_t Instance = 0;
		uint32_t Triangle = 0;
		float Power = 0.0f;
		uint32_t Reserved = 0;
	};
	static_assert(sizeof(RayEmitter) == 16);

	// A device buffer that grows to hold rows and takes the ones that changed.
	struct RayBuffer {
		SDL_GPUBuffer *Handle = nullptr;
		uint32_t Capacity = 0;
	};

	// Textures of one colour space as layers of one array, each texel for texel in
	// its layer's corner, or scaled to the layer when it is larger. A layer nothing
	// uses any more is given to the next texture.
	class RayLayers {
	  public:
		// A texture as a draw row names it: its content owner, the row's world and
		// the view's. No name is the default sheet.
		struct Wanted {
			core::Name Name, Owner, World, ViewWorld;
		};

		explicit RayLayers(SDL_GPUTextureFormat format) : Format(format) {}

		// Takes a use of the layer showing a texture, which may arrive later, or -1
		// when there is no room for more. `Drop` gives the use back.
		int32_t LayerOf(const Wanted &wanted);
		void Drop(int32_t layer);
		// Blits what arrived or changed. True when a ray could read anything new.
		bool Refresh(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);
		// A layer and the size of the image in it, as `ray-scene.glsl` unpacks them:
		// nine bits, then eleven and eleven of the sizes less one.
		int32_t MapOf(int32_t layer) const;
		void Release(SDL_GPUDevice *device);

		SDL_GPUTexture *Texture = nullptr;

	  private:
		struct Layer {
			Wanted Shows;
			SDL_GPUTexture *Shown = nullptr;
			uint64_t Revision = 0;
			uint32_t Width = 1, Height = 1;
			uint32_t Uses = 0;
		};
		std::vector<Layer> Layers;
		std::vector<int32_t> Free;
		std::map<std::tuple<uint32_t, uint32_t, uint32_t>, int32_t> Index;
		SDL_GPUTextureFormat Format;
		uint32_t Side = 0, Capacity = 0;
	};

	// The images of a material, in the order a row's names are taken.
	enum class RayMap : uint8_t { Colour, Normal, Roughness, Metalness, Emissive, Packed, Within };

	// What a scene spends on things that look small. Sizes are in pixels of the eye
	// they look largest to.
	struct RayThinning {
		// A thing less across than this is left out, unless it shines.
		float LeastPixels = 1.0f;
		// How far a coarser mesh's surface may be from where it belongs.
		float SlipPixels = 1.0f;
		// A thing less across than this wears the average colour of its textures.
		float FlatPixels = 24.0f;
		// Triangles held, past which everything is taken for smaller than it is.
		size_t MostTriangles = size_t(1) << 20;
	};

	class RayScene {
	  public:
		// Lets the scene leave out and simplify what looks small, from now on. Called
		// before each `Sync` with the eye that is about to look.
		//
		// @param eye    Where the light of its picture arrives, `scene::Viewer::Position`.
		// @param pixels How many pixels a radian covers in the middle of its picture.
		void Thin(const RayThinning &thinning, size_t view, const glm::vec3 &eye, float pixels);

		// Has the scene hold the world's smooth ground, from now on. Called before each
		// `Sync` by whoever traces with `ray_mask::GROUND`.
		void MeetGround(const RayGroundRules &rules) {
			GroundRules = rules;
		}

		// Has the scene hold plants leaf by leaf as they stand without wind, whole batches
		// and the nearest first, from now on. Those past its room or `reach` are the haze a
		// thinned scene has. Called before each `Sync`.
		//
		// @param eye   Where nearest is counted from.
		// @param reach Metres from there within which plants are held.
		void GrowPlants(const glm::vec3 &eye, float reach = std::numeric_limits<float>::infinity()) {
			PlantEye = eye;
			PlantReach = reach;
		}

		// Brings the scene up to `view`'s rows and lights.
		void Sync(RendererAccess::Impl &state, const View &view, const GeometryBudget &budget);

		// Syncs until everything that can be placed is, however long that takes.
		void Settle(RendererAccess::Impl &state, const View &view);

		// Sends what changed. False when the device refused a buffer.
		bool Upload(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// Asks for the average colours of the surface shaders nobody has averaged yet,
		// from the rows of the frame being recorded. After `Upload`, outside any pass.
		void AskMeans(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// Binds the six storage buffers `ray-scene.glsl` declares.
		void Bind(SDL_GPUComputePass *pass) const;

		// The trees as `BvhNode`s, for passes that walk them their own way: the instances'
		// nodes and rows, the meshes' nodes and triangles. Only there from the first
		// `Upload` after `Lends` was set.
		std::array<SDL_GPUBuffer *, 4> TreeBuffers() const {
			return {InstanceNodes.Handle, Instances.Handle, PairNodes.Handle, Triangles.Handle};
		}
		bool Lends = false;

		void Release(SDL_GPUDevice *device);

		// What each geometry slot stands for now. The list is never written again,
		// so an answer that arrives later is read against the one it was asked with.
		struct Identity {
			uint64_t Source = 0, Variant = 0;
			core::Name World, Mesh;
			uint32_t FirstMaterial = 0;
		};
		std::shared_ptr<const std::vector<Identity>> Identities();

		// Gives CPU rays the holes of every cutout whose pixels the host kept.
		void ReadCutouts(RendererAccess::Impl &state);

		// Moves when a ray could see anything different: geometry, materials,
		// textures or lights.
		uint64_t Revision() const {
			return Version;
		}

		// Not the same for any two scenes a renderer ever held.
		uint64_t Serial = 0;

		GeometryScene Geometry;
		// What the last `Sync` did, and rows it could not place: a mesh still on its
		// way, or past the scene's limits.
		GeometryUpdate Progress;
		uint32_t MissingRows = 0;
		// Rows a thinned scene leaves out for now, and how many times smaller it takes
		// everything to be to stay in its triangles.
		uint32_t LeftOut = 0;
		float Coarseness = 1.0f;
		// Whether another `Sync` would get further.
		bool Working() const {
			return !Lost && (AwaitsMeans || Placing());
		}
		// The same but for the colours of surface shaders, which only a drawn frame brings.
		bool Placing() const {
			return !Lost &&
				   (Behind || Regrading || Turns.Waiting() > 0 || Ground.Working() || !Progress.Complete());
		}
		bool Complete() const {
			return !Working() && MissingRows == 0;
		}
		// Whether rays meet everything where it is, whatever colour it has.
		bool Placed() const {
			return !Placing() && MissingRows == 0;
		}

		RayLayers Colours{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB};
		RayLayers Data{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM};
		RayBuffer LightRows;
		uint32_t LightCount = 0, EmitterCount = 0;
		// Bodies of water the rays of the last traced picture could meet, see `RayWater.hpp`.
		uint32_t WaterBodies = 0;
		// Mouths of wormholes they could go through, two a pair; see `RayDoors.hpp`.
		uint32_t Doors = 0;
		// The emitters' area times radiance, summed.
		float EmitterPower = 0.0f;
		// Goes up when a lamp, the list of emitters or where one of them is is not what the device had.
		uint64_t LightChanges = 0;

		// Plants held leaf by leaf, and those `GrowPlants` asked for that had no room.
		size_t PlantsGrown = 0, PlantsRefused = 0;

		// The world's smooth ground, and the material row that heads those of its layers,
		// or nothing in a world without.
		RayGround Ground;
		std::optional<uint32_t> GroundHead;

		// How often what a change may call for was done over, for tests and profiling.
		struct Tally {
			uint64_t Rows = 0;		// `Sync`s that looked at every row.
			uint64_t Means = 0;		// Images averaged for flat materials.
			uint64_t Asked = 0;		// Parts drawn from six sides for their shader's colour.
			uint64_t Plants = 0;	// Walks over every batch of plants.
			uint64_t Emitters = 0;	// Lists of emissive triangles.
			uint64_t Materials = 0; // Looks for changed material rows.
			uint64_t Poses = 0;	 // Bodies that moved enough to see, and whose corners were worked out again.
			uint64_t Refits = 0; // Meshes that took a new pose.
			uint64_t Refitted = 0; // The triangles of those.
			uint64_t Bytes = 0;	   // Sent to the device's buffers.
		};
		Tally Done;

		// The device refused a buffer. The scene does nothing until `RaySceneFor` lets
		// it try again.
		bool Lost = false;
		// It was refused before and says so only once.
		bool Refused = false;

	  private:
		struct HeldMesh {
			uint64_t Revision = 0;
			uint32_t Slot = NO_GEOMETRY;
			uint32_t Users = 0;
			// Triangles the scene held when it had no room for this, or zero.
			size_t RefusedAt = 0;
			// It waits for a `Sync` with room to read it, or for a coarser copy that is
			// being made.
			bool Late = false;
			// Nearly as many triangles as the finer one, which stands in for it.
			bool Pointless = false;
			// The coarser copy on its way, and the revision of the mesh it is of.
			std::optional<parallel::Arrival<GeometryMesh>> Making;
			uint64_t MakingOf = 0;
			// Emissive triangles are listed by run: how many each has, of which tree.
			std::vector<uint32_t> RunTriangles;
			uint64_t RunsOf = ~0ull;
			// What each joint of a skinned mesh moves, and the revision of the mesh it is of.
			std::vector<JointReach> Reaches;
			uint64_t ReachesOf = ~0ull;
		};
		// The material rows of one look on one mesh, shared by every part with both.
		struct HeldLook {
			std::string Key;
			uint32_t First = 0, Count = 0, Users = 0;
			std::vector<int32_t> ColourLayers, DataLayers;
			// Nobody wears it, and how many moves `Geometry` must have made before its
			// rows are free.
			bool Retires = false;
			uint64_t Stamp = 0;
		};
		struct Source;
		// One draw row and what stands for it here.
		struct Part {
			// A byte copy of the row, so an unchanged one is skipped at a glance.
			scene::DrawInstance Row;
			bool Hidden = false, Settled = false, Emits = false, LeftOut = false;
			// It is in `Unplaced`.
			bool Listed = false;
			glm::vec3 Scale{1.0f};
			uint32_t Slot = NO_GEOMETRY;
			// What it is made of, as it was when last synced.
			const Source *Made = nullptr;
			uint32_t MadeRevision = 0;
			// The mesh on show, and a coarser or finer one on its way in to take over.
			HeldMesh *Wears = nullptr, *Awaits = nullptr;
			HeldLook *Look = nullptr;
			// A skinned part's own mesh and what it was copied from.
			uint32_t Posed = NO_GEOMETRY, PosedFrom = NO_GEOMETRY;
			uint64_t PosedRevision = 0;
			// The joints of its last pose, the `Sync` that took it or zero, and the one since
			// which it is due again or zero.
			std::vector<core::CFrame> PosedWith;
			uint64_t LastPosed = 0, PoseDue = 0;
			// Some row has it.
			bool Used = false;
		};
		// A mesh as the mesh table has it for the rows of one world.
		struct Source {
			core::Name Content, World, Mesh, Owner;
			uint64_t MeshRevision = 0;
			uint32_t Triangles = 0;
			bool Resident = false;
			// Goes up when anything above changed.
			uint32_t Revision = 1;
		};
		struct Grade {
			// Into `COARSE_CELLS`.
			uint32_t Level = 0;
			bool Flat = false, LeftOut = false;
		};
		// Between which distances a part keeps its grade, divided by the pixels a
		// radian covers there. Beside `Parts`, and read whole whenever an eye moves.
		struct Band {
			glm::vec3 At{0.0f};
			float Radius = 0.0f;
			float Near = 0.0f, Far = std::numeric_limits<float>::infinity();
			// It should wear an average that is not known yet.
			bool Owes = false;
		};
		struct Eye {
			size_t View = 0;
			glm::vec3 At{0.0f};
			float Pixels = 1.0f;
			uint64_t LastSeen = 0;
		};

		// Finds or makes the part of every row, and drops those of rows that are gone.
		void MatchRows(std::span<const scene::DrawInstance> rows);
		// `SyncPart`, and a note of whether it is to be tried again.
		void PlacePart(RendererAccess::Impl &state, const View &view, uint32_t part, size_t &read);
		// Brings one part up to its row. False when it has to be tried again.
		bool SyncPart(RendererAccess::Impl &state, const View &view, uint32_t part, size_t &read);
		// The scene's copy of a mesh, read and coarsened if there is room for it in this
		// `Sync`. A finer one where coarsening would save little.
		HeldMesh *HoldMesh(
			RendererAccess::Impl &state,
			const MeshEntry &entry,
			const Source &source,
			uint32_t level,
			size_t &read
		);
		// Poses the bodies that moved enough to see, as `PoseTurns` chooses. All that moved at all
		// without an eye or a budget.
		void PoseParts(RendererAccess::Impl &state, const View &view, uint64_t budget);
		void DropPart(uint32_t part);
		// Gives back a skinned part's own mesh.
		void Unpose(Part &part);
		// Takes off all a part wears.
		void Bare(Part &part);
		// Reads the mesh and texture tables again after a change to either. False when
		// some row's meshes are not what they were.
		bool RefreshResources(RendererAccess::Impl &state);
		// Syncs the parts that look larger or smaller than what stands for them.
		void Regrade(RendererAccess::Impl &state, const View &view, size_t &read);
		const Source &SourceOf(RendererAccess::Impl &state, const View &view, const scene::DrawInstance &row);
		// Fills in what the mesh table says.
		static void Resolve(RendererAccess::Impl &state, Source &source);
		// How a part looks from the nearest eye, and until when it does.
		Grade GradeOf(uint32_t levels, bool shines, Band &band) const;
		// How far the nearest eye is, as `Band` has it. None is taken to be nearer than `least`.
		float ReachOf(const Band &band, float least = 0.0f) const;
		// Drops meshes nothing wears, and takes everything coarser or finer when the
		// triangles call for it.
		void KeepInBudget();
		void Wear(HeldMesh *&held, HeldMesh *mesh);
		// The rows for a look, made if need be. Null for a flat one whose averages are
		// not to be had.
		HeldLook *LookFor(
			RendererAccess::Impl &state,
			const View &view,
			const scene::DrawInstance &row,
			const MeshEntry &mesh,
			bool flat
		);
		void WearLook(Part &part, HeldLook *look);
		// Frees the rows and layers of looks no placed instance still names.
		void RetireLooks();
		// The lights of the view.
		void GatherLamps(const View &view);
		// The emissive triangles, when anything about them changed. False when not.
		bool GatherEmitters();
		// What the list of emissive triangles was, or would be, made of.
		uint64_t EmitterSignature() const;

		// RayPlants.cpp: plants as boxes of haze and leaf by leaf.
		//@{
		// One plant of scale one: its box, its colour, and the shadow it casts in
		// square metres, on average over directions.
		struct PlantLook {
			// The mesh's, and `PlantStamp` when it was made.
			uint64_t Revision = 0, Stamp = 0;
			// The walk that last asked.
			uint64_t Walk = 0;
			// Its crown: how far out from the stem and between which heights, what it hides of
			// a plane behind it in square metres, and the part of its surface that is leaf.
			float Reach = 0.0f, Bottom = 0.0f, Top = 0.0f, Shade = 0.0f, Leaf = 1.0f;
			// The part of it that is behind more of it, from any one side.
			float Hides = 0.0f;
			glm::vec3 Colour{0.0f}, StemColour{0.0f};
			// And from `Foot` up to the crown.
			float Foot = 0.0f, StemShade = 0.0f, StemLeaf = 0.0f;
		};
		// One batch: an instance for each plant, or what its haze is made of.
		struct HeldPlants {
			std::vector<uint32_t> Grown;
			// What `Grown` was made of.
			uint64_t Stamp = 0;
			// Averages over the plants of the batch with the key `Asked`: how far leaf strays
			// at their scales, the square of a scale, and the tint.
			uint64_t Asked = 0;
			float Scale = 0.0f, Squares = 0.0f;
			glm::vec3 Tint{1.0f};
			uint64_t LastSeen = 0;
		};
		// A box of haze: its instance and its material row, and what that holds.
		struct HeldHaze {
			uint32_t Slot = NO_GEOMETRY, Row = 0;
			RayMaterial Material;
			uint64_t LastSeen = 0;
		};
		// The finest mesh of a species with its materials.
		struct PlantModel {
			uint64_t Revision = 0;
			uint32_t Mesh = NO_GEOMETRY;
			uint32_t First = 0, Count = 0;
			std::vector<int32_t> Layers;
			// Differs from that of every other model made.
			uint64_t Serial = 0;
			uint64_t LastSeen = 0;
		};
		// Material rows and layers to give back once `Geometry` has made so many moves.
		struct FreedPlants {
			uint32_t First = 0, Count = 0;
			std::vector<int32_t> Layers;
			uint64_t Moves = 0;
		};
		void SyncPlants(RendererAccess::Impl &state, const View &view);
		// Changes with a species' mesh and the images on it, and with nothing else.
		uint64_t
		PlantStamp(RendererAccess::Impl &state, const View &view, const scene::FoliageSpecies &species) const;
		// Null for a species whose mesh is not here.
		const PlantLook *
		PlantOf(RendererAccess::Impl &state, const View &view, const scene::FoliageSpecies &species);
		// Null for a species whose mesh is not here or found no room.
		const PlantModel *
		ModelOf(RendererAccess::Impl &state, const View &view, const scene::FoliageSpecies &species);
		// Stands every plant of a batch where it is.
		void Grow(
			HeldPlants &held,
			const core::CFrame &field,
			const scene::FoliageBatch &batch,
			const PlantModel &model,
			bool casts
		);
		void Fell(HeldPlants &held);
		// Averages a batch's plants, if they are not the ones it was asked for last.
		static void AskPlants(HeldPlants &held, const scene::FoliageBatch &batch);
		// Brings a box to what `plants` says, making it if there is none.
		void FillHaze(HeldHaze &box, const core::CFrame &field, const PlantHaze &plants);
		void DropHaze(HeldHaze &box);
		// By mesh and owner.
		std::map<std::pair<uint32_t, uint32_t>, PlantLook> PlantLooks;
		// By mesh, owner, cutoff, translucency and roughness.
		std::map<std::array<uint32_t, 5>, PlantModel> PlantModels;
		// By field and batch.
		std::map<std::pair<uint64_t, uint64_t>, HeldPlants> Plants;
		// By `PlantHaze::Key`.
		std::map<std::array<uint64_t, 4>, HeldHaze> Hazes;
		std::vector<FreedPlants> PlantsFreed;
		// `GrowPlants`' eye, where it was when batches were last chosen, and how often
		// that was.
		std::optional<glm::vec3> PlantEye, PlantsChosenFrom;
		float PlantReach = 0.0f;
		uint64_t PlantChoices = 0, PlantSerial = 0;
		uint32_t PlantBox = NO_GEOMETRY;
		uint64_t PlantSignature = 1, PlantCount = 0;
		// What the fields were and the resource epoch when the stamps of their species
		// were last mixed, and the mix.
		uint64_t PlantFields = 0, PlantEpoch = ~0ull, PlantStamps = 0;
		//@}

		// RayGround.cpp: the ground's place, and its layers as material rows.
		void SyncGround(RendererAccess::Impl &state, const View &view);
		void CoverRayGround(RendererAccess::Impl &state, const View &view, uint32_t head);
		std::optional<RayGroundRules> GroundRules;
		// Kept for the next ground once claimed.
		std::optional<uint32_t> GroundRows;
		uint64_t GroundCovered = 0, GroundEpoch = ~0ull;

		std::vector<Part> Parts;
		std::vector<Band> Bands;
		// Numbers the parts by row.
		RowMatcher Matcher;
		std::span<const uint32_t> RowParts;
		// By row: unchanged, changed, or changed and hidden from this eye.
		std::vector<uint8_t> RowStates;
		// The rows of a view with the points of its groups.
		RayPoints Points;
		const scene::DrawInstance *RowData = nullptr;
		uint64_t InstanceRevision = 0, EyeRig = 0, ResourceEpoch = ~0ull;
		size_t HiddenRows = 0;
		// `Read`: every row has been looked at since the tables last changed.
		// `Behind`: some meshes wait to be read or made coarser.
		bool Read = false, Behind = false;
		// Parts that are not where they belong yet, and what they wait for besides a
		// mesh to arrive: the least triangles the scene held when it refused one, or
		// zero, and a slot.
		std::vector<uint32_t> Unplaced;
		size_t RefusedAt = 0;
		bool Crowded = false;
		std::shared_ptr<const std::vector<Identity>> Named;
		PoseTurns Turns;
		// Parts with a mesh of their own, in the order of their rows, and how far each is from
		// its last pose. `PosedDirty` when some part got such a mesh or lost it.
		std::vector<uint32_t> PosedParts;
		std::vector<PoseWait> PoseWaits;
		bool PosedDirty = false;
		// By owner and name, and how coarse.
		std::map<std::pair<uint64_t, uint32_t>, HeldMesh> Meshes;
		// Some mesh is worn by nobody.
		bool Unworn = false;
		// Triangles of the skinned parts' own meshes.
		size_t PosedTriangles = 0;

		// Whether `Thin` was ever called, what it asked, and who is looking.
		bool Thins = false;
		RayThinning Thinning;
		std::vector<Eye> Eyes;
		std::map<std::array<uint32_t, 3>, Source> Sources;
		// Whether a part may have left its band, and whether the last `Sync` did not
		// get round to all that had. The next one starts at `RegradeFrom`.
		bool Regrades = false, Regrading = false;
		size_t RegradeFrom = 0;
		uint64_t CoarsenedAt = 0;
		// The last change of `Coarseness` was to a finer one, and how many `Sync`s to
		// wait before the next of those: longer each time the scene had no room for it.
		bool Refined = false;
		uint32_t RefineWait = 30;

		std::vector<RayMaterial> Materials;
		RowRanges MaterialRanges;
		std::unordered_map<std::string, HeldLook> Looks;
		std::vector<HeldLook *> Retired;
		// Material rows with an image of their own, which may be a sheet that plays
		// or a cutout's holes.
		struct Sheet {
			uint32_t Row = 0;
			RayLayers::Wanted Shows;
		};
		std::vector<Sheet> Sheets;
		// Material rows that stand for an image by its average, and what they would
		// be multiplied by.
		struct Average {
			uint32_t Row = 0;
			RayMap Map = RayMap::Colour;
			RayLayers::Wanted Shows;
			// Of the image averaged; the default sheet's is zero.
			uint64_t Revision = ~0ull;
			glm::vec4 Base{1.0f};
			uint32_t RoughnessChannel = 255, MetalnessChannel = 255;
		};
		std::vector<Average> Averages;
		// A look whose colour comes from a surface shader, which a ray cannot run.
		struct Painted {
			HeldLook *Look = nullptr;
			// The look, and the look but for its values.
			uint64_t Key = 0, Kind = 0;
			core::Name Shader, ShaderOwner, Owner, World, ViewWorld;
			// The images the shader may read.
			std::array<core::Name, 3> Reads;
			// Of the shader and its images, or zero while they are not here.
			uint64_t Stamp = 0;
			bool Settled = false;
			// Whether the look wears a guess until its average is here.
			bool Guessed = false;

			uint64_t Asks() const {
				return Key ^ Stamp * 0x9E3779B97F4A7C15ull;
			}
		};
		std::vector<Painted> Paints;
		// An average is on its way, and the `Sync` before which none is looked for
		// after a search that found nothing to draw.
		bool AwaitsMeans = false;
		uint64_t AskAgain = 0;
		// The kinds whose values changed lately, by `Painted::Kind`.
		struct Restless {
			// The `Sync` of the last new value, how many followed one another closely,
			// and the `Sync` that last asked for the kind.
			uint64_t Changed = 0, InARow = 0, Asked = 0;
		};
		std::unordered_map<uint64_t, Restless> Changing;
		// Whether a kind keeps changing and was asked for a moment ago.
		bool Rests(uint64_t kind) const;
		static uint64_t StampOf(RendererAccess::Impl &state, const Painted &paint);
		void Paint(HeldLook &look, const glm::vec3 &colour);
		// Puts on the guess, or with its inverse takes it off again.
		void Shade(HeldLook &look, float by);
		// Puts on the averages that arrived.
		void WearMeans(RendererAccess::Impl &state);
		// Material rows whose colour found no layer free.
		struct Lack {
			uint32_t Row = 0;
			HeldLook *Look = nullptr;
			RayLayers::Wanted Shows;
			glm::vec4 Base{1.0f};
		};
		std::vector<Lack> Lacks;
		std::optional<glm::vec4> MeanOf(RendererAccess::Impl &state, const RayLayers::Wanted &wanted) const;
		// Writes an average into its row. False when the image is as it was.
		bool Averaged(RendererAccess::Impl &state, Average &average, RayMaterial &material);
		std::vector<SceneLight> GatheredLights;
		std::vector<RayLight> Lights;
		std::vector<RayEmitter> Emitters;
		// Parts that emit, in the order of their rows once sorted out.
		std::vector<uint32_t> Emitting;
		uint64_t EmittersOf = 0;
		bool EmittingDirty = true;
		bool MaterialsDirty = true, LightsDirty = true, CutoutsDirty = true;

		RayBuffer InstanceNodes, Instances, MeshNodes, PairNodes, Triangles, Corners, MaterialRows;
		// What `MaterialRows` and `LightRows` have.
		SentRows<RayMaterial> SentMaterials;
		SentRows<RayEmitter> SentLights;
		// What uploads of an ordinary size go through, made once.
		SDL_GPUTransferBuffer *Staging = nullptr;
		uint32_t StagingBytes = 0;
		// Whether an upload was lately larger than ordinary, and at which use the last one was.
		bool Large = false;
		uint64_t LargeAt = 0;
		uint64_t Count = 0, Version = 1, GeometryVersion = 0;

		// Makes coarser copies of meshes. Last, so it is gone before what it writes.
		parallel::TaskScope Coarsening{
			"ray scene", parallel::TaskLane::Background, core::ProfileCategory::Render
		};
	};

	// A picture `PathTracer` is adding to; see ReferencePicture.hpp.
	struct ReferencePicture;

	// One batch of rays on its way through the device.
	struct RayBatch {
		uint64_t Ticket = 0;
		uint32_t Count = 0;
		bool Complete = false;
		std::vector<Ray> Asked;
		std::shared_ptr<const std::vector<RayScene::Identity>> Rows;
		SDL_GPUBuffer *Requests = nullptr, *Answers = nullptr;
		SDL_GPUTransferBuffer *Readback = nullptr;
		SDL_GPUFence *Fence = nullptr;
	};

	// What a scene is for. Each has its own, as each holds other things.
	enum class RayUse : uint8_t {
		// Rays that measure and pick: everything as it is, and neither ground nor plants.
		Measure,
		// The traced presets: thinned.
		Light,
		// The reference picture: everything as it is, with ground and plants.
		Reference,
	};

	// Everything rays keep on a renderer.
	struct RayTraceState {
		struct World {
			uint64_t Id = 0, Eye = 0, LastUsed = 0;
			// The frame it was last asked for in.
			uint64_t LastFrame = 0;
			core::Name Name;
			RayUse Use = RayUse::Measure;
			std::unique_ptr<RayScene> Scene;
			// The use at which a scene the device refused may try again.
			uint64_t RetryAt = 0;
		};
		std::vector<World> Worlds;
		SurfaceMeans Means;
		RayBends Bends;
		uint64_t Uses = 0;
		// The log has said that some plants of a reference picture are haze.
		bool ToldOfHaze = false;
		// Repeats and blends, for every layer and the sky.
		SDL_GPUSampler *Sampler = nullptr;

		SDL_GPUComputePipeline *RayPipeline = nullptr;
		std::vector<RayBatch> Batches;
		uint64_t LastTicket = 0;

		SDL_GPUComputePipeline *TracePipeline = nullptr, *ResolvePipeline = nullptr,
							   *SharesPipeline = nullptr;
		// `RayLighting`'s.
		SDL_GPUComputePipeline *GuidePipeline = nullptr, *AccumulatePipeline = nullptr,
							   *FilterPipeline = nullptr, *AccumulateShadowPipeline = nullptr,
							   *FilterShadowPipeline = nullptr, *AnswerPipeline = nullptr,
							   *ComposePipeline = nullptr, *GlassPipeline = nullptr,
							   *GlassDepthPipeline = nullptr;
		// `RayCache`'s.
		SDL_GPUComputePipeline *CacheFillPipeline = nullptr, *CacheSettlePipeline = nullptr;
		// By what is traced, each made when a frame first asks for it.
		std::array<SDL_GPUComputePipeline *, 6> LightingPipelines{};
		// By view slot and node; `TraceReference`'s own have no node.
		std::map<std::pair<size_t, uint32_t>, std::shared_ptr<ReferencePicture>> Pictures;
		std::pair<size_t, uint32_t> LastPicture;
		// Where scenes go that are over: what their tasks are at is waited for there, and
		// what they held is given back there.
		parallel::TaskScope Ends{
			"ray scene end", parallel::TaskLane::Background, core::ProfileCategory::Render
		};
	};

	// The renderer's rays, made on first use.
	RayTraceState &RaysOf(RendererAccess::Impl &state);

	// The scene of a view's world, made on first use. An eye that hides its own
	// body has one of its own. Worlds seen longest ago give theirs up when there
	// are more than a few.
	RayScene &RaySceneFor(RendererAccess::Impl &state, const View &view, RayUse use = RayUse::Measure);
	// The scene of a world as an eye that hides nothing sees it.
	RayScene &RaySceneFor(RendererAccess::Impl &state, uint64_t world, core::Name name);

	// Called once a frame. Lets go of the scenes that light pictures once no view has traced
	// them for a few seconds.
	void RestRays(RendererAccess::Impl &state);

	// Gives back what rays hold of one world, and everything before the device goes.
	void ForgetRays(RendererAccess::Impl &state, uint64_t world, core::Name name);
	void ReleaseRays(RendererAccess::Impl &state);
	void ReleaseBatch(SDL_GPUDevice *device, RayBatch &batch);
}
