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

#include <engine/render/SceneLight.hpp>
#include <engine/render/raytrace/GeometryScene.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <tuple>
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
	}

	// One material run of one look, as `ray-scene.glsl` reads it.
	struct RayMaterial {
		glm::vec3 Tint{1.0f};
		uint32_t Flags = 0;
		glm::vec3 Surface{1.0f};
		float Opacity = 1.0f;
		glm::vec3 Emission{0.0f};
		float Cutoff = 0.0f;
		glm::vec4 Base{1.0f};
		// The image's cell in its sheet, and how much of a mirror shows its image.
		glm::vec4 Cell{1.0f, 0.0f, 0.0f, 1.0f};
		// Texture layers here, and `RayLayers::MapOf` them on the device; -1 for none.
		int32_t Colour = -1, Normal = -1, Roughness = -1, Metalness = -1;
		int32_t EmissiveMap = -1, Packed = -1;
		// Channels of the packed map, 4 or more for none.
		uint32_t RoughnessChannel = 255, MetalnessChannel = 255;
		float Specular = 1.0f, Transmission = 0.0f;
		// A set of tiles: how many rows of ten, and the first one's material row.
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
	// its layer's corner, or scaled to the layer when it is larger. Layers are
	// kept until the materials are laid out afresh.
	class RayLayers {
	  public:
		// A texture as a draw row names it: its content owner, the row's world and
		// the view's. No name is the default sheet.
		struct Wanted {
			core::Name Name, Owner, World, ViewWorld;
		};

		explicit RayLayers(SDL_GPUTextureFormat format) : Format(format) {}

		// The layer showing a texture, which may arrive later, or -1 when there is
		// no room for more.
		int32_t LayerOf(const Wanted &wanted);
		// Blits what arrived or changed. True when a ray could read anything new.
		bool Refresh(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);
		// A layer and the size of the image in it, as `ray-scene.glsl` unpacks them:
		// nine bits, then eleven and eleven of the sizes less one.
		int32_t MapOf(int32_t layer) const;
		void Clear();
		void Release(SDL_GPUDevice *device);

		SDL_GPUTexture *Texture = nullptr;

	  private:
		struct Layer {
			Wanted Shows;
			SDL_GPUTexture *Shown = nullptr;
			uint64_t Revision = 0;
			uint32_t Width = 1, Height = 1;
		};
		std::vector<Layer> Layers;
		std::map<std::tuple<uint32_t, uint32_t, uint32_t>, int32_t> Index;
		SDL_GPUTextureFormat Format;
		uint32_t Side = 0, Capacity = 0;
	};

	class RayScene {
	  public:
		// Brings the scene up to `view`'s rows and lights.
		void Sync(RendererAccess::Impl &state, const View &view, const GeometryBudget &budget);

		// Syncs until everything that can be placed is, however long that takes.
		void Settle(RendererAccess::Impl &state, const View &view);

		// Sends what changed. False when the device refused a buffer.
		bool Upload(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);

		// Binds the six storage buffers `ray-scene.glsl` declares.
		void Bind(SDL_GPUComputePass *pass) const;

		// The trees' four buffers, in `Bind`'s order, for passes that lay out
		// their bindings their own way.
		std::array<SDL_GPUBuffer *, 4> TreeBuffers() const {
			return {InstanceNodes.Handle, Instances.Handle, MeshNodes.Handle, Triangles.Handle};
		}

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
		// Whether another `Sync` would get further.
		bool Working() const {
			return Behind || PosesWaiting > 0 || !Progress.Complete();
		}
		bool Complete() const {
			return !Working() && MissingRows == 0;
		}

		RayLayers Colours{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB};
		RayLayers Data{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM};
		RayBuffer LightRows;
		uint32_t LightCount = 0, EmitterCount = 0;
		// The emitters' area times radiance, summed.
		float EmitterPower = 0.0f;

		// The device refused a buffer, so what it holds is not to be trusted.
		bool Lost = false;

	  private:
		struct HeldMesh {
			uint64_t Revision = 0;
			uint32_t Slot = NO_GEOMETRY;
			uint32_t Users = 0;
			// Triangles the scene held when it had no room for this, or zero.
			size_t RefusedAt = 0;
		};
		struct PartKey {
			uint64_t Source = 0, Variant = 0;
			uint32_t World = 0, Occurrence = 0;
			auto operator<=>(const PartKey &) const = default;
		};
		// One draw row and what stands for it here.
		struct Part {
			PartKey Key;
			// A byte copy of the row, so an unchanged one is skipped at a glance.
			scene::DrawInstance Row;
			bool Hidden = false, Settled = false, Emits = false;
			uint32_t Slot = NO_GEOMETRY;
			HeldMesh *Wears = nullptr;
			// A skinned part's own mesh, what it was copied from, and its last pose.
			uint32_t Posed = NO_GEOMETRY, PosedFrom = NO_GEOMETRY;
			uint64_t PosedRevision = 0, PoseHash = 0, LastPosed = 0;
			uint32_t FirstMaterial = 0, Runs = 0;
			// The last `Sync` whose rows had it; zero for a free part.
			uint64_t LastSeen = 0;
		};

		// Finds or makes the part of every row.
		void MatchRows(std::span<const scene::DrawInstance> rows);
		// Brings one part up to its row. False when it has to be tried again.
		bool SyncPart(RendererAccess::Impl &state, const View &view, Part &part, size_t &read);
		void PoseParts(RendererAccess::Impl &state, const View &view, uint64_t budget);
		void DropPart(uint32_t part);
		// The first of the rows a look's runs take, shared by every equal look.
		uint32_t MaterialsFor(
			RendererAccess::Impl &state,
			const View &view,
			const scene::DrawInstance &row,
			const MeshEntry &mesh,
			uint64_t meshRevision
		);
		void LayOutMaterials(RendererAccess::Impl &state, const View &view);
		void GatherLights(const View &view);

		std::vector<Part> Parts;
		std::vector<uint32_t> FreeParts;
		std::map<PartKey, uint32_t> PartIndex;
		// What the last `Sync` read, to tell whether the next has anything to do.
		std::vector<PartKey> RowKeys;
		std::vector<uint32_t> RowParts;
		const scene::DrawInstance *RowData = nullptr;
		uint64_t InstanceRevision = 0, EyeRig = 0, ResourceEpoch = ~0ull;
		size_t HiddenRows = 0;
		// `Settled`: every row was placed. `Behind`: some meshes wait to be read.
		bool Settled = false, Behind = false;
		std::shared_ptr<const std::vector<Identity>> Named;
		uint32_t PosesWaiting = 0;
		std::map<uint64_t, HeldMesh> Meshes;

		std::vector<RayMaterial> Materials;
		std::map<std::string, uint32_t> MaterialIndex;
		size_t MaterialsWorn = 0;
		// Material rows with an image of their own, which may be a sheet that plays
		// or a cutout's holes.
		struct Sheet {
			uint32_t Row = 0;
			RayLayers::Wanted Shows;
		};
		std::vector<Sheet> Sheets;
		std::vector<SceneLight> GatheredLights;
		std::vector<RayLight> Lights;
		std::vector<RayEmitter> Emitters;
		// Parts that emit.
		size_t Emitting = 0;
		bool MaterialsDirty = true, LightsDirty = true, CutoutsDirty = true;

		RayBuffer InstanceNodes, Instances, MeshNodes, Triangles, Corners, MaterialRows;
		uint64_t Count = 0, Version = 1, GeometryVersion = 0;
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

	// Everything rays keep on a renderer.
	struct RayTraceState {
		struct World {
			uint64_t Id = 0, Eye = 0, LastUsed = 0;
			core::Name Name;
			std::unique_ptr<RayScene> Scene;
		};
		std::vector<World> Worlds;
		uint64_t Uses = 0;
		// Repeats and blends, for every layer and the sky.
		SDL_GPUSampler *Sampler = nullptr;

		SDL_GPUComputePipeline *RayPipeline = nullptr;
		std::vector<RayBatch> Batches;
		uint64_t LastTicket = 0;

		SDL_GPUComputePipeline *TracePipeline = nullptr, *ResolvePipeline = nullptr,
							   *SharesPipeline = nullptr;
		// By view slot and node; `TraceReference`'s own have no node.
		std::map<std::pair<size_t, uint32_t>, std::shared_ptr<ReferencePicture>> Pictures;
		std::pair<size_t, uint32_t> LastPicture;
	};

	// The renderer's rays, made on first use.
	RayTraceState &RaysOf(RendererAccess::Impl &state);

	// The scene of a view's world, made on first use. An eye that hides its own
	// body has one of its own. Worlds seen longest ago give theirs up when there
	// are more than a few.
	RayScene &RaySceneFor(RendererAccess::Impl &state, const View &view);
	// The scene of a world as an eye that hides nothing sees it.
	RayScene &RaySceneFor(RendererAccess::Impl &state, uint64_t world, core::Name name);

	// Gives back what rays hold of one world, and everything before the device goes.
	void ForgetRays(RendererAccess::Impl &state, uint64_t world, core::Name name);
	void ReleaseRays(RendererAccess::Impl &state);
	void ReleaseBatch(SDL_GPUDevice *device, RayBatch &batch);
}
