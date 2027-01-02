#pragma once

// One `GpuBodyField` on the device: its buffers and the passes of a step.
//
// A step is a chain of compute passes, each one the next one's input:
//
//   mark, gather   choose the bodies to simulate and unpack them
//   sort           file every body in a hashed grid of cells
//   pairs, narrow  find what may touch and where, with last step's impulses
//   colour         part the bodies into sets that touch nothing of their own
//   solve          augmented vertex block descent, a colour at a time
//   finish         move, sleep, wake and pack
//
// Counts the device finds drive the later passes through indirect dispatches, so
// nothing is read back to run a step.

#include "BodyShapes.hpp"
#include "BodyWorld.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "capture/CarriedRows.hpp"

#include <engine/core/Name.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/render/bodies/GpuCasts.hpp>
#include <engine/scene/DrawInstance.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace engine::render {
	// The compute pipelines, in the order of `KERNELS` in `BodyField.cpp`.
	enum class BodyKernel : uint8_t {
		Clear,
		Begin,
		Spawn,
		Mark,
		Scan,
		Gather,
		Sort,
		Pairs,
		Arguments,
		NarrowRound,
		NarrowHull,
		NarrowBounds,
		WorldPairs,
		NarrowWorld,
		Adjacency,
		Colour,
		Order,
		Start,
		Solve,
		Dual,
		Keep,
		Finish,
		Touch,
		Part,
		File,
		Cast,
		Pose,
		Cull,
		DrawArguments,
		Count,
	};

	// `BodyUniforms` in `body-common.glsl`.
	struct BodyUniforms {
		std::array<uint32_t, 4> Limits{};
		std::array<uint32_t, 4> Step{};
		glm::vec4 Half{0.0f};
		glm::vec4 Gravity{0.0f};
		glm::vec4 Tuning{0.0f};
		std::array<uint32_t, 4> Levels{};
		glm::vec4 Origin{0.0f};
		glm::vec4 Turn{0.0f, 0.0f, 0.0f, 1.0f};
		std::array<glm::vec4, 8> Extra{};
	};
	static_assert(sizeof(BodyUniforms) == 256);

	// Counters of `body-common.glsl` from `TOTAL_ALIVE`, in its order.
	struct BodyTotals {
		uint32_t Alive, Awake, Pairs, Contacts, LostPairs, LostContacts, Left, Uncoloured, Waiting, LostCells,
			LostWorld, WorldPairs, Events, LostEvents;
	};
	// The bits of `Step.w` in `body-common.glsl`.
	inline constexpr uint32_t BODY_SOLID_BOUNDS = 1;
	inline constexpr uint32_t BODY_CAN_SLEEP = 2;
	inline constexpr uint32_t BODY_FULL_STATE = 4;
	inline constexpr uint32_t BODY_SETTLING = 8;
	inline constexpr uint32_t BODY_CLEAR_ALL = 16;
	inline constexpr uint32_t BODY_WAKE_ALL = 32;
	inline constexpr uint32_t BODY_EVENTS_TAKEN = 64;

	// Ranges of new bodies one run of `body-pose.comp` takes.
	inline constexpr size_t BODY_ARRIVAL_RANGES = 14;

	inline constexpr uint32_t BODY_COUNTERS = 80;
	inline constexpr uint32_t BODY_TOTALS_AT = 48;
	inline constexpr uint32_t BODY_BOUNDS_AT = 64;

	// `BodyEvent` in `body-event.glsl`.
	struct BodyEventRow {
		std::array<uint32_t, 4> Info{};
		glm::vec4 Point{0.0f};
		glm::vec4 Normal{0.0f};
	};
	static_assert(sizeof(BodyEventRow) == 48);

	// `BodyDrawUniforms` in `body-cull.glsl`.
	struct BodyDrawUniforms {
		std::array<glm::vec4, 6> Planes{};
		glm::vec4 Eye{0.0f};
		std::array<uint32_t, 4> Counts{};
		std::array<glm::vec4, 2> Radii{};
		std::array<std::array<uint32_t, 4>, 16> Meshes{};
	};

	// Levels of detail a shape is drawn at, and the sets of bodies drawn: all of
	// them, and the ones the camera sees.
	inline constexpr uint32_t BODY_DRAW_LEVELS = 2;
	inline constexpr uint32_t BODY_DRAW_SETS = 2;

	// A step's passes are in `BodyField.cpp`, drawing's in `BodyDraw.cpp`.
	class BodyField {
	  public:
		BodyField() = default;
		BodyField(const BodyField &) = delete;
		BodyField &operator=(const BodyField &) = delete;

		// Takes the steps `seconds` is worth. False when the device refused.
		bool Advance(
			RendererAccess::Impl &state,
			std::span<SDL_GPUComputePipeline *const> kernels,
			const GpuBodyFieldView &view,
			float seconds,
			const BodyWorld *world = nullptr
		);

		// Takes in what has come back, without waiting.
		void Harvest(SDL_GPUDevice *device);
		std::vector<GpuBodyPose> Read(SDL_GPUDevice *device);
		void Release(RendererAccess::Impl &state);

		const GpuBodyReport &Report() const {
			return Last;
		}

		std::span<const GpuBodyEvent> Events() const {
			return Heard;
		}

		// Records a batch of casts at the bodies where they are now, and at `world`'s
		// colliders unless null: `count` rows of `requests` answered in `answers`.
		// `wanted` has the bits `body-cast.comp` names. False when the device
		// refused a buffer.
		bool Cast(
			RendererAccess::Impl &state,
			std::span<SDL_GPUComputePipeline *const> kernels,
			SDL_GPUCommandBuffer *command,
			const BodyWorld *world,
			SDL_GPUBuffer *requests,
			SDL_GPUBuffer *answers,
			uint32_t count,
			uint32_t layers,
			uint32_t wanted
		);

		uint64_t StepsTaken() const {
			return Steps;
		}

		// Whether nothing will move until something is asked of the field.
		bool AtRest() const;

		// Appends a row for each shape in use, standing for every body of that
		// shape: its box holds them all, and its source is the field's instance.
		void AppendCarriers(
			RendererAccess::Impl &state, ecs::Entity source, std::vector<scene::DrawInstance> &rows
		);
		// Writes the bodies' instance rows where they have moved since the last
		// time, in a command buffer of its own.
		bool Pose(RendererAccess::Impl &state, std::span<SDL_GPUComputePipeline *const> kernels);
		// Lists the bodies to draw for one camera.
		void Cull(
			RendererAccess::Impl &state,
			std::span<SDL_GPUComputePipeline *const> kernels,
			SDL_GPUCommandBuffer *command,
			const glm::mat4 &viewProjection,
			const scene::Viewer &viewer
		);

		// What a draw of shape `shape` binds. A list of the argument buffer is a
		// set, a shape and a level.
		//@{
		SDL_GPUBuffer *DrawRows() const {
			return Buffers[InstanceRows];
		}
		// The rows as `frame` drew them, a renderer's frame, for the motion of what
		// is drawn now. Null when nothing moved since or it is not known any more,
		// as it is the first time a field is asked.
		SDL_GPUBuffer *DrawRowsAt(uint64_t frame);
		SDL_GPUBuffer *DrawIndices() const {
			return Buffers[DrawSlots];
		}
		SDL_GPUBuffer *DrawArguments() const {
			return Buffers[DrawCommands];
		}
		// A word a body that names no skin.
		SDL_GPUBuffer *DrawSkins() const {
			return Buffers[Wakes];
		}
		static uint32_t DrawList(bool camera, uint32_t shape, uint32_t level) {
			return ((camera ? scene::MAX_GPU_BODY_SHAPES : 0) + shape) * BODY_DRAW_LEVELS + level;
		}
		const MeshEntry &DrawMesh(const RendererAccess::Impl &state, uint32_t shape, uint32_t level) const;
		//@}

	  private:
		// Buffers by what they hold; `BufferBytes` sizes them.
		enum Slot : uint8_t {
			Shapes,
			States,
			Wakes,
			Flags,
			SlotColours,
			Counters,
			Arguments,
			Bodies,
			Motions,
			Cells,
			CellsOf,
			Sorted,
			Blocks,
			Pairs,
			Order,
			// Boxes of the world where colliders changed this step.
			WakeBoxes,
			// Two of each, for this step and the one before.
			ActiveOf,
			ActiveOfOther,
			SlotsOf,
			SlotsOfOther,
			Adjacency,
			AdjacencyOther,
			Contacts,
			ContactsOther,
			Impulses,
			ImpulsesOther,
			Colours,
			ColoursOther,
			// Made when the field is first drawn.
			InstanceRows,
			DrawSlots,
			DrawLists,
			DrawCommands,
			// Made when a view first asks where the bodies were: `InstanceRows` as
			// written before.
			InstanceRowsBefore,
			// Made when a shape first asks for contact events.
			EventList,
			// Made when the field is first cast at: the box round its bodies, and
			// colliders' buffers of no collider for a field without any.
			CastBounds,
			NoWorld,
			// Made when the field first meets the world.
			WorldPairs,
			// The world's, from `BodyWorld`, borrowed for a step: its trees,
			// collider rows and shapes.
			WorldNodes,
			WorldInstances,
			WorldMeshNodes,
			WorldTriangles,
			WorldColliders,
			WorldShapes,
			// A batch of casts', borrowed while it is recorded.
			CastRequests,
			CastAnswers,
			BufferCount,
		};
		static constexpr uint32_t SIMULATION_BUFFERS = InstanceRows;
		static constexpr uint32_t DRAW_BUFFERS_END = InstanceRowsBefore;
		static constexpr uint32_t BORROWED_BUFFERS = WorldNodes;

		struct PendingReport {
			SDL_GPUFence *Fence = nullptr;
			SDL_GPUTransferBuffer *Readback = nullptr;
			uint64_t Steps = 0;
			// Whether the event list comes with it, and what turns its rows into
			// the world's.
			//@{
			bool Listed = false;
			core::CFrame Frame;
			std::shared_ptr<const std::vector<ecs::Entity>> Sources;
			//@}
		};

		// Bodies to make, once the ones they replace have gone.
		struct Burst {
			scene::GpuBodyCommand Command;
			uint32_t First = 0;
			bool Retired = false;
		};

		// Where a step is being recorded, and what its passes share.
		struct Recording {
			SDL_GPUCommandBuffer *Command = nullptr;
			std::span<SDL_GPUComputePipeline *const> Kernels;
			BodyUniforms Uniforms;
		};

		uint32_t BufferBytes(Slot slot) const;
		// Nothing awake or asked for, whatever may still expire.
		bool Quiet() const;
		bool Reserve(RendererAccess::Impl &state, const GpuBodyFieldView &view);
		bool CreateBuffers(RendererAccess::Impl &state, uint32_t first, uint32_t end);
		bool BuildMeshes(RendererAccess::Impl &state);
		void DropMeshes(RendererAccess::Impl &state);
		void UploadShapes(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);
		void TakeCommands();
		// Lends the world's buffers for the steps to come, or takes them back.
		bool Meet(RendererAccess::Impl &state, const BodyWorld *world);
		void UploadWakes(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command);
		void RecordStep(Recording &recording, float seconds);

		// One pass over `groups` work groups, or over the indirect row `row`.
		//@{
		void
		Run(Recording &recording,
			BodyKernel kernel,
			std::initializer_list<Slot> reads,
			std::initializer_list<Slot> writes,
			uint32_t groups);
		void RunIndirect(
			Recording &recording,
			BodyKernel kernel,
			std::initializer_list<Slot> reads,
			std::initializer_list<Slot> writes,
			uint32_t row
		);
		SDL_GPUComputePass *Open(
			Recording &recording,
			BodyKernel kernel,
			std::initializer_list<Slot> reads,
			std::initializer_list<Slot> writes
		);
		//@}
		void Clear(Recording &recording, Slot slot, uint32_t words, uint32_t value = 0);
		void Scan(Recording &recording, Slot slot, uint32_t words);
		void Spawn(Recording &recording, const Burst &burst);

		Slot Now(Slot first) const {
			return Slot(first + (Ran & 1));
		}
		Slot Then(Slot first) const {
			return Slot(first + (~Ran & 1));
		}

		std::array<SDL_GPUBuffer *, BufferCount> Buffers{};
		// arch-waiver ecs-copy: what the device was last given, kept to see the world move on.
		scene::GpuBodyField Definition;
		uint64_t DefinitionRevision = 0;
		std::array<BodyShapeRow, scene::MAX_GPU_BODY_SHAPES> Rows{};
		core::CFrame Frame;
		core::Vector3 Gravity;

		// What the buffers were sized for.
		//@{
		uint32_t Capacity = 0;
		uint32_t MostActive = 0;
		uint32_t MostContacts = 0;
		uint32_t MostPairs = 0;
		uint32_t TableSize = 0;
		bool Full = false;
		core::Vector3 HalfExtent;
		//@}
		float LargestCell = 1.0f;
		uint32_t LevelMask = 0;
		bool ShapesDirty = true;
		bool Fresh = true;

		// The step being or last taken; the first is 2, since an expiry of 1 is
		// "at once".
		uint64_t Steps = 1;
		// Steps recorded, which leaves out the ones nothing moved in. Says which
		// of the paired buffers are this step's.
		uint64_t Ran = 0;
		float Owed = 0.0f;
		// The last step something was asked for or could expire in. Once a report
		// from after it finds nothing awake, steps stop.
		uint64_t Disturbed = 0;
		uint64_t LastExpiry = 0;
		uint32_t LastCommand = 0;
		uint32_t ClearedBefore = 0;
		bool ClearDue = false;
		bool WakeDue = false;
		// The ring position the next body takes, counted without wrapping.
		uint64_t NextBody = 0;
		std::deque<Burst> Bursts;
		std::deque<scene::GpuBodyCommand> Pushes;

		// The step the bodies were last filed for casts after.
		uint64_t FiledSteps = 0;

		std::vector<PendingReport> Pending;
		GpuBodyReport Last;
		// The box round the bodies in the last report, as shares of the field's.
		std::array<uint32_t, 6> Bounds{};
		// Contact events: whether a shape asks for any, whether the list has been
		// copied since it was started, and the latest ones back.
		//@{
		bool Listening = false;
		bool EventsTaken = false;
		std::shared_ptr<const std::vector<ecs::Entity>> Sources;
		std::vector<GpuBodyEvent> Heard;
		void TakeEvents(const PendingReport &report, const BodyEventRow *rows, uint32_t count);
		//@}
		// What was lost by the last report, and when that was last logged.
		uint64_t CountedLost = 0;
		uint64_t WarnedLost = 0;

		// The world's colliders: whether this step meets them, how fast the
		// fastest moves, and the boxes where they changed still to wake bodies in.
		//@{
		bool Touching = false;
		float WorldFastest = 0.0f;
		std::vector<BodyWake> Waking;
		uint32_t WakeBoxCount = 0;
		//@}

		// Drawing.
		//@{
		std::array<std::array<core::Name, BODY_DRAW_LEVELS>, scene::MAX_GPU_BODY_SHAPES> Meshes{};
		bool MeshesDirty = true;
		// The step and the share of the next one the rows were last written for.
		uint64_t PosedSteps = 0;
		float PosedShare = 0.0f;
		core::CFrame PosedFrame;
		// The renderer's frames the rows and the ones before them were written in,
		// zero for never, and whether anything asks for the latter.
		uint64_t PosedAt = 0, PosedBefore = 0;
		bool KeepsBefore = false;
		// The ring's ranges that took new bodies since the rows were written: first
		// slot and count. More than the kernel takes become one of the whole ring.
		std::vector<std::pair<uint32_t, uint32_t>> Arrivals;
		//@}
	};

	// Every field the renderer simulates, made on first use.
	struct BodyDevice {
		// A carrier's `Variant` without its last byte, which names the shape.
		static constexpr uint64_t CARRIER = 0xB0D1E5;

		struct Held {
			GpuBodyWorld World;
			ecs::Entity Source = ecs::NULL_ENTITY;
			std::unique_ptr<BodyField> Field;
		};

		std::array<SDL_GPUComputePipeline *, size_t(BodyKernel::Count)> Kernels{};
		bool Tried = false;
		bool Ready = false;
		std::vector<Held> Fields;

		// The world's colliders, for each world with a field that meets them.
		struct HeldWorld {
			GpuBodyWorld World;
			std::unique_ptr<BodyWorld> Colliders;
		};
		std::vector<HeldWorld> Worlds;

		// Batches of casts on their way through the device.
		struct CastBatch {
			uint64_t Ticket = 0;
			std::vector<GpuCast> Asked;
			uint64_t Steps = 0;
			std::shared_ptr<const std::vector<ecs::Entity>> Sources;
			SDL_GPUBuffer *Requests = nullptr, *Answers = nullptr;
			SDL_GPUTransferBuffer *Readback = nullptr;
			SDL_GPUFence *Fence = nullptr;

			void Release(SDL_GPUDevice *device);
		};
		std::vector<CastBatch> Casts;
		uint64_t LastCast = 0;

		// The field, or null.
		Held *Find(const GpuBodyWorld &world, ecs::Entity field) {
			for (Held &held : Fields)
				if (held.World == world && held.Source == field) return &held;
			return nullptr;
		}

		// The renderer frame a world's fields were last stepped in.
		struct SteppedWorld {
			GpuBodyWorld World;
			uint64_t Frame = 0;
		};
		std::vector<SteppedWorld> Stepped;

		// The view being prepared: its carriers, and which field and shape each stands for.
		//@{
		struct Carrier {
			BodyField *Field = nullptr;
			uint32_t Shape = 0;
		};
		std::vector<scene::DrawInstance> Rows;
		std::vector<Carrier> Carriers;
		// For each target slot, the view's rows with the carriers after them, and a signature
		// of the carriers it had last.
		struct Target {
			CarriedRows Rows;
			uint64_t Carriers = 0;
		};
		std::vector<Target> Targets;
		// One more than a slot's carrier, or zero. Empty when there are none.
		std::vector<uint8_t> SlotCarriers;
		//@}

		const Carrier *CarrierAt(uint32_t slot) const {
			if (slot >= SlotCarriers.size() || SlotCarriers[slot] == 0) return nullptr;
			return &Carriers[SlotCarriers[slot] - 1];
		}
	};

	// `StepGpuBodies`, and nothing at all when `onceAFrame` and the renderer has
	// stepped that world this frame.
	bool StepBodies(
		RendererAccess::Impl &state,
		const GpuBodyWorld &world,
		std::span<const GpuBodyFieldView> fields,
		float seconds,
		bool onceAFrame,
		const GpuBodyObstacles *obstacles = nullptr
	);

	// Steps the fields of a view's world, once a renderer frame, and answers the
	// view's rows with a carrier after them for each shape to draw. `changed` is
	// set when the carriers are not the ones the slot had last. `revision` and
	// `written` are those of `rows`, and then those of the answer.
	std::span<const scene::DrawInstance> AddBodies(
		RendererAccess::Impl &state,
		const View &view,
		std::span<const scene::DrawInstance> rows,
		size_t targetSlot,
		bool &changed,
		uint64_t &revision,
		WrittenRows &written
	);

	// Gives each carrier's draw slots the mesh of its shape, once slots are known.
	void PlaceBodySlots(RendererAccess::Impl &state, uint32_t sceneCount, uint32_t slotCount);

	// Lists the bodies this view draws.
	void CullBodies(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const glm::mat4 &viewProjection,
		const scene::Viewer &viewer
	);

	// Changes while any body may be moving, so a retained picture is drawn again.
	uint64_t BodyMotionSignature(const RendererAccess::Impl &state, double seconds);

	// Every kernel, made on first use. False when the device refused one.
	bool LoadBodyKernels(RendererAccess::Impl &state, BodyDevice &device);

	// Drops a world's fields, and all of them.
	//@{
	void ForgetBodies(RendererAccess::Impl &state, uint64_t world, core::Name name);
	void ReleaseBodies(RendererAccess::Impl &state);
	//@}
}
