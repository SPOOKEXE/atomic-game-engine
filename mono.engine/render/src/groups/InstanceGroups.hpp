#pragma once

// The points of every `InstanceGroup` a renderer shows, on the device.
//
// Points go up in blocks and stay. A pass turns them into the instance rows ordinary
// parts are drawn from, once and again only where something changed. So each mesh of a
// group joins a view as one row, a carrier, which every pass that walks the draw list
// reaches: the geometry pass, shadows, mirrors, captures and authored shaders. Where a
// pass would draw the carrier, `DrawSlots` draws the points instead, by counts the
// device found:
//
//   rows   writes a point's instance row and which mesh it is
//   cull   files the points one eye sees by mesh and level of detail
//   args   gives each draw the count of its list
//
// Each eye has a list of its own; see `GroupEye`. Nothing is read back.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "capture/CarriedRows.hpp"

#include <engine/render/groups/InstanceGroupView.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::render {
	// Whose list of points a draw takes. `All` holds every one, for eyes nobody has listed
	// for: mirrors, doorways and captures.
	enum class GroupEye : uint8_t { All, Camera, SunNear, SunFar, SunMiddle, SunOuter, Lamp, Count };

	// One eye, as the cull asks after it.
	struct GroupSight {
		glm::mat4 ViewProjection{1.0f};
		// How many sides of its box hide what is past them: none, the four round it, or six.
		uint32_t Sides = 0;
		// Where levels and hide distances are measured from.
		glm::vec3 From{0.0f};
		float DistanceScale = 1.0f;
		// Pixels a metre covers at a distance of one, or everywhere with `Flat`.
		float Focal = 0.0f;
		bool Flat = false;
		// Pixels a point must span to be listed, and whether one that shows more than its box does is
		// at any size.
		float Least = 0.0f;
		bool KeepsGlow = false;
		// The light of a finer map of the sun that has the shadow of whatever stands well
		// inside it, which is then left out.
		std::optional<glm::mat4> Inside;
	};

	enum class GroupKernel : uint8_t { Rows, Cull, Arguments, Count };

	// Buffers every group has room in, so that a pass over all of them binds each once. SDL
	// makes the device wait wherever a compute pass binds another buffer. A thing has the
	// same place in each of them.
	class GroupRoom {
	  public:
		static constexpr uint32_t NOWHERE = UINT32_MAX;

		// The bytes of one thing in each buffer, and what they are for.
		GroupRoom(std::initializer_list<uint32_t> sizes, SDL_GPUBufferUsageFlags usage)
			: Sizes(sizes), Buffers(sizes.size()), Usage(usage) {}

		// Where `count` things have room, `NOWHERE` when the device has none. Buffers that
		// grow keep what is in them. Not while a pass is open.
		uint32_t Take(RendererAccess::Impl &state, uint32_t count);
		// Gives it back; the last to do so lets the buffers go.
		void Give(RendererAccess::Impl &state, uint32_t first, uint32_t count);

		SDL_GPUBuffer *operator[](size_t buffer) const {
			return Buffers[buffer];
		}
		uint32_t Capacity() const {
			return Held;
		}

	  private:
		bool Grow(RendererAccess::Impl &state, uint32_t capacity);

		struct Gap {
			uint32_t First = 0, Count = 0;
		};
		std::vector<uint32_t> Sizes;
		std::vector<SDL_GPUBuffer *> Buffers;
		SDL_GPUBufferUsageFlags Usage;
		uint32_t Held = 0;
		// In order, and no two of them touch.
		std::vector<Gap> Gaps;
	};

	// `Kind` in group-rows.comp.
	struct GroupKind {
		glm::vec3 Fit{1.0f};
		uint32_t Index = 0;
		glm::vec3 Centre{0.0f};
		float Ends = 0.0f;
		glm::vec4 Tint{1.0f};
		uint32_t Appearance = 0, SurfaceColour = 0, Emission = 0, FeatureEnable = 0;
		uint32_t FeatureDisable = 0, ObjectLabel = 0, SemanticLabel = 0, PartLabel = 0;
		float MinimumScale = 1.0f, MaximumScale = 1.0f, Shade = 0.0f, Unused = 0.0f;

		bool operator==(const GroupKind &) const = default;
	};
	static_assert(sizeof(GroupKind) == 96);

	// `GroupUniforms` there.
	struct GroupUniforms {
		glm::vec4 Origin{0.0f};
		glm::vec4 Turn{0.0f, 0.0f, 0.0f, 1.0f};
		std::array<uint32_t, 4> Counts{};
		std::array<uint32_t, 4> Place{};
		std::array<GroupKind, scene::MAX_INSTANCE_MESHES> Kinds{};
	};
	// A pushed uniform block has at most 4096 bytes.
	static_assert(sizeof(GroupUniforms) == 3136);

	// `CullKind` and `GroupCullUniforms` in group-cull.glsl.
	//@{
	struct GroupCullKind {
		glm::vec4 CentreReach{0.0f};
		glm::vec4 ExtentHide{0.0f};
		glm::vec4 DistancesTarget{0.0f};
		std::array<uint32_t, scene::LOD_LEVELS> Triangles{};
	};
	struct GroupCullUniforms {
		std::array<glm::vec4, 6> Planes{};
		glm::vec4 Eye{0.0f};
		glm::vec4 Sight{0.0f};
		std::array<uint32_t, 4> Counts{};
		std::array<uint32_t, 4> Draws{};
		std::array<uint32_t, 4> Lists{};
		glm::mat4 Inside{0.0f};
		std::array<GroupCullKind, scene::MAX_INSTANCE_MESHES> Kinds{};
	};
	static_assert(sizeof(GroupCullUniforms) == 2288);
	//@}

	// One group on the device.
	class InstanceGroupField {
	  public:
		InstanceGroupField() = default;
		InstanceGroupField(const InstanceGroupField &) = delete;
		InstanceGroupField &operator=(const InstanceGroupField &) = delete;

		// Notes in `GroupDevice::Next` what has to be sent and written for the points and their
		// rows to be what `view` shows of `group`. False when the device refused.
		bool Sync(RendererAccess::Impl &state, const View &view, const InstanceGroupView &group);
		// Has the next `Sync` send all of it, as what the last one noted never arrived.
		void Forget();
		// Writes the rows of `count` points from `first` on, in the pass of every group's.
		void
		WriteRows(SDL_GPUCommandBuffer *command, SDL_GPUComputePass *pass, uint32_t first, uint32_t count);
		void Release(RendererAccess::Impl &state);

		// One mesh as it is drawn, null for one that is not here yet.
		struct Level {
			const MeshEntry *Mesh = nullptr;
			// Its first draw in the table: the whole mesh, or one for each run.
			uint32_t FirstDraw = 0;
		};
		struct Kind {
			std::array<Level, scene::LOD_LEVELS> Levels{};
			uint32_t LevelCount = 0;
			// The longest side of the largest point, as its mesh stands without a shader.
			float Across = 0.0f;
		};

		// Appends a row for each mesh that is here, standing for all its points: its box
		// holds them, and its source is the group's instance. `kinds` gets which each is.
		void AppendCarriers(std::vector<scene::DrawInstance> &rows, std::vector<uint32_t> &kinds) const;

		// Where its part of the buffers is that all groups of a view share, in points of a
		// list and in draws of the arguments.
		struct Share {
			uint32_t Order = 0, Point = 0, Draw = 0;
		};
		Share Place;

		// The steps of listing the points `sight` sees, each in a pass of every group's that has
		// bound what they share: `Aim` first, then `Step` for each kernel and its pass.
		//@{
		void Aim(const GroupSight &sight, uint32_t firstArgument);
		void
		Step(SDL_GPUCommandBuffer *command, SDL_GPUComputePass *pass, GroupKernel kernel, uint32_t number);
		//@}

		// What a draw binds.
		//@{
		const Kind &KindAt(uint32_t kind) const {
			return Kinds[kind];
		}
		// Its first row in `GroupDevice::Rows`.
		uint32_t FirstRow() const {
			return RowsFrom[Now];
		}
		uint32_t Draws() const {
			return uint32_t(Table.size());
		}
		uint32_t Count() const {
			return Points;
		}
		//@}

		// The first of the rows `frame` drew, a renderer's frame, for the motion of what is
		// drawn now: those of now when nothing moved since, and `GroupRoom::NOWHERE` when it
		// is not known any more, as it is the first time a group is asked.
		uint32_t RowsAt(uint64_t frame);

		// What the `Vertex` of mesh `kind`'s surface read in `frame`, null when that is not
		// known. `now` is what it reads in the renderer's frame `drawn`, for later ones.
		const VertexValues *ValuesAt(uint32_t kind, uint64_t frame, const VertexValues &now, uint64_t drawn);

		// Tells what is drawn from others, for a picture that is kept.
		uint64_t Content() const {
			return Edition;
		}
		// Whether the points change again and again, as those of a herd do. One change does not
		// count, and nor does what happened longer ago than `MOVES_FRAMES`.
		bool Moves(uint64_t frame) const {
			return frame < MovesUntil;
		}
		// The world and the frame the group was last shown in.
		uint64_t World = 0;
		core::Name WorldName;
		ecs::Entity Source = ecs::NULL_ENTITY;
		uint64_t Shown = 0;

	  private:
		bool Reserve(RendererAccess::Impl &state, uint32_t points);
		bool ResolveMeshes(RendererAccess::Impl &state, const View &view, const InstanceGroupView &group);
		bool SendTable(RendererAccess::Impl &state);

		uint32_t PointsFrom = GroupRoom::NOWHERE;
		// Where the rows of now are and, once a view asks where they were, those before.
		std::array<uint32_t, 2> RowsFrom{GroupRoom::NOWHERE, GroupRoom::NOWHERE};
		// How far each was written, so that no row past the points says anything.
		std::array<uint32_t, 2> Written{};
		uint32_t Now = 0;
		uint32_t TableFrom = GroupRoom::NOWHERE;
		uint32_t Capacity = 0, TableCapacity = 0;

		uint32_t Points = 0;
		// The key of each block as it was sent.
		std::vector<uint64_t> Sent;
		GroupUniforms Uniforms;
		GroupCullUniforms Culling;
		std::array<Kind, scene::MAX_INSTANCE_MESHES> Kinds{};
		// A bit for each of them that `graph::ShowsWhenSmall`.
		uint32_t ShowsSmall = 0;
		// Each draw's list, index count, first index and vertex offset.
		std::vector<std::array<uint32_t, 4>> Table;
		std::vector<scene::DrawInstance> Carriers;
		std::vector<uint32_t> CarrierKinds;
		uint64_t Edition = 0;
		// What `QualityScales::Detail` was the last time.
		float Detail = 1.0f;
		// The renderer's frames the rows and those before them were written in, or zero.
		uint64_t WrittenAt = 0, WrittenBefore = 0;
		// The frame of the last change, and until when it counts as moving. See `Moves`.
		uint64_t ChangedAt = 0, MovesUntil = 0;
		// Whether somebody asks where the points were.
		bool Asked = false;
		// The same of the values of each mesh, the later ones first.
		struct Read {
			VertexValues Values;
			uint64_t Frame = 0;
		};
		std::vector<std::array<Read, 2>> Reads;
		// Whether a mesh or its look is not what the rows were written with.
		bool Stale = true;
	};

	// What changed in the groups of a view. It goes to the device in one command buffer, as
	// each one costs the thread more than all that small groups have to send.
	struct GroupChanges {
		// Bytes that stay where they are until they are sent, and where in the room they go.
		struct Piece {
			const void *From = nullptr;
			GroupRoom *To = nullptr;
			uint32_t At = 0, Bytes = 0;
		};
		struct Run {
			InstanceGroupField *Field = nullptr;
			uint32_t First = 0, Count = 0;
		};
		std::vector<Piece> Pieces;
		std::vector<Run> Runs;
	};

	// Every group a renderer holds, and the view being prepared.
	struct GroupDevice {
		// The upper half of a carrier's `Variant`.
		static constexpr uint64_t CARRIER = 0x6120;

		std::array<SDL_GPUComputePipeline *, size_t(GroupKernel::Count)> Kernels{};
		bool Tried = false;
		bool Ready = false;
		// The instance rows of every group and beside them which mesh each is, the draws of
		// every group's meshes, and the points as they were handed over.
		//@{
		GroupRoom Rows{
			{uint32_t(sizeof(GpuInstance)), 4},
			SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
				SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ
		};
		GroupRoom Tables{{16}, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ};
		GroupRoom Points{{uint32_t(scene::INSTANCE_POINT_BYTES)}, SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ};
		//@}
		GroupChanges Next;
		// Kept from frame to frame, for changes that are not too big for that.
		SDL_GPUTransferBuffer *Staging = nullptr;
		uint32_t StagingBytes = 0;
		// Command buffers that carried changes, ever.
		uint64_t Sends = 0;
		// No point has a skin: a word of ~0 for each row.
		SDL_GPUBuffer *Skins = nullptr;
		uint32_t SkinCapacity = 0;
		std::vector<std::unique_ptr<InstanceGroupField>> Fields;

		// What the groups of a view share, so that listing for an eye is a few passes however
		// many they are: the points of each eye's lists, how many each list has, and the draws.
		//@{
		struct Shared {
			SDL_GPUBuffer *Buffer = nullptr;
			uint32_t Capacity = 0;
		};
		std::array<Shared, size_t(GroupEye::Count)> Lists;
		Shared Counts, Arguments;
		// Points and draws of the view's groups.
		uint32_t Listing = 0, Draws = 0;
		// A bit for each `GroupEye` that was listed for in this view.
		uint32_t Listed = 0;
		bool Has(GroupEye eye) const {
			return (Listed >> uint32_t(eye) & 1) != 0;
		}
		// Which of the arguments draw `draw` of a group's table takes for `eye`.
		uint32_t ArgumentAt(GroupEye eye, const InstanceGroupField &field, uint32_t draw) const {
			return uint32_t(eye) * Draws + field.Place.Draw + draw;
		}
		//@}

		// What each carrier of the view stands for.
		struct Carrier {
			InstanceGroupField *Field = nullptr;
			uint32_t Kind = 0;
		};
		std::vector<Carrier> Carriers;
		// The view's groups, each once.
		std::vector<InstanceGroupField *> Shown;
		// The scene row of the first carrier.
		uint32_t FirstRow = 0;
		// The view's rows with the carriers after them, kept for each target.
		struct Joined {
			CarriedRows Rows;
			// Of the carriers it had last and all they stand for.
			uint64_t Signature = 0;
		};
		std::vector<Joined> Targets;
		// One more than a slot's carrier, or zero. Empty when there are none.
		std::vector<uint32_t> SlotCarriers;

		// What the camera's points were listed by.
		GroupSight Camera;
		// Whose list scene slots draw where nothing picked their rows.
		GroupEye SceneEye = GroupEye::All;

		// Whether any of these slots stands for a group's points.
		bool AnyIn(uint32_t first, uint32_t count) const {
			for (uint32_t slot = first; slot < first + count; ++slot)
				if (CarrierAt(slot) != nullptr) return true;
			return false;
		}
		const Carrier *CarrierAt(uint32_t slot) const {
			if (slot >= SlotCarriers.size() || SlotCarriers[slot] == 0) return nullptr;
			return &Carriers[SlotCarriers[slot] - 1];
		}
	};

	// Brings a view's groups up to date and answers its rows with a carrier after them for
	// each mesh. `changed` is set when the slot shows other ones than it did last. `revision`
	// and `written` are those of `rows`, and then those of the answer.
	std::span<const scene::DrawInstance> AddGroups(
		RendererAccess::Impl &state,
		const View &view,
		std::span<const scene::DrawInstance> rows,
		size_t targetSlot,
		bool &changed,
		uint64_t &revision,
		WrittenRows &written
	);

	// Finds each carrier's draw slots, once slots are known.
	void PlaceGroupSlots(RendererAccess::Impl &state, uint32_t sceneCount, uint32_t slotCount);

	// Lists the points of every group of the view: for the camera and for eyes without a
	// list of their own, for a map of the sun some texels wide, and for one face of a lamp's.
	// All choose levels and hide by how far the camera is. `least` and `inside` are as in
	// `SunCasters::Map`. Outside any pass.
	//@{
	void CullGroupsForCamera(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const glm::mat4 &viewProjection,
		const scene::Viewer &viewer
	);
	void CullGroupsForMap(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		GroupEye eye,
		const glm::mat4 &light,
		uint32_t texels,
		float least = 0.0f,
		const std::optional<glm::mat4> &inside = std::nullopt
	);
	void CullGroupsForLamp(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, const glm::mat4 &face);
	//@}

	// Whether the points or the bodies a slot stands for lie where its row does not say.
	bool StandsForMany(const RendererAccess::Impl &state, uint32_t slot);

	// Drops a world's groups, and all of them.
	//@{
	void ForgetGroups(RendererAccess::Impl &state, uint64_t world, core::Name name);
	void ReleaseGroups(RendererAccess::Impl &state);
	//@}
}
