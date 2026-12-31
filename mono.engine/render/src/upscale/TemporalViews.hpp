#pragma once

// What one view remembers from the frame before: where its camera was, where its
// moving rows were, and the images a temporal pass builds up.
//
// A view keeps one only while its pipeline asks for it (`UpscalePlan::History`),
// so portals, viewports and render cameras each have their own and an ordinary
// frame has none. A camera cut, a teleport, another world, another pipeline or
// another size starts it over.
//
// @tier L12 · client

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "SceneDepth.hpp"
#include "foliage/FoliageDevice.hpp"
#include "pipeline/TargetPipelines.hpp"
#include "presentation/InstancePacking.hpp"
#include "resources/InstanceResidency.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::render {
	// The offset of frame `phase` inside a pixel, each axis in [-0.5, 0.5): the
	// Halton sequence in bases 2 and 3.
	glm::vec2 JitterOf(uint32_t phase);

	// How many jittered frames cover every output pixel about eight times when each
	// side is drawn at `scale`.
	uint32_t JitterPhases(float scale);

	// A projection that moves the whole picture by `offset` pixels, right and down.
	glm::mat4
	JitterProjection(const glm::mat4 &projection, glm::vec2 offset, uint32_t width, uint32_t height);

	// Whether a camera moved further in one frame than play does, so what the frame
	// before showed says nothing about this one.
	bool IsCameraCut(const core::CFrame &before, const core::CFrame &after);

	// Whether a lens changed further in one frame than its last picture carries: a scope
	// put to the eye, and not a zoom, a lens that widens with speed or a script's own
	// projection that creeps. Those are reprojected with last frame's matrix.
	//
	// @param before Last frame's projection, unjittered, and `after` this frame's.
	bool IsLensCut(const glm::mat4 &before, const glm::mat4 &after);

	// What a depth that one projection wrote is under another: x plus y times it. Both have
	// to be of one kind. It is 0 and 1 while the near and far planes stay.
	glm::vec2 DepthUnder(const glm::mat4 &before, const glm::mat4 &now);

	// What a history belongs to. Any difference starts it over.
	struct TemporalIdentity {
		uint64_t World = 0;
		core::Name WorldName;
		core::Name Pipeline;
		uint64_t PipelineRevision = 0;
		std::string Camera;
		scene::CameraProjection Projection = scene::CameraProjection::Perspective;
		uint32_t SceneWidth = 0, SceneHeight = 0;
		uint32_t OutputWidth = 0, OutputHeight = 0;

		bool operator==(const TemporalIdentity &) const = default;
	};

	// One row that moved, bent or deformed, as `motion-rows.glsl` reads it: where it
	// was. Words, because the buffer holds the lookup table and joints beside it.
	struct MotionRow {
		glm::vec3 Position{0.0f};
		// The first word of its joints from last frame, or `NONE`.
		uint32_t Joints = NONE;
		glm::vec3 Scale{1.0f};
		// Its record in last frame's deformed vertices, or `NONE`.
		uint32_t Deformed = NONE;
		PackedRotation Rotation;
		// What its surface's own `Vertex` read last frame, or `NONE`: one of the values
		// `RowMotion` kept, and in its words the word they start at.
		uint32_t Values = NONE;

		static constexpr uint32_t NONE = UINT32_MAX;
	};
	static_assert(sizeof(MotionRow) == 52, "thirteen words a row in motion-rows.glsl");

	// Which of a motion buffer's two tables a draw looks its rows up in: the one of
	// the slots `InstanceSlot` gives it. The first word of the table's header.
	enum class MotionTable : uint32_t {
		Resident = 0,
		LevelPlan = 3,
		// No table: the buffer is the rows a field's bodies or a group's points were last
		// drawn from.
		Bodies = UINT32_MAX,
	};

	// The views of a motion pass, as `motion-rows.glsl` reads them.
	struct MotionViews {
		PassClip Drawn;
		glm::mat4 Current{1.0f}, Previous{1.0f};
		glm::uvec4 Table{static_cast<uint32_t>(MotionTable::Resident), 0, 0, 0};
		PassAnchor DrawnAnchor, CurrentAnchor, PreviousAnchor;
		// What the surface of a group's mesh read last frame, where `Table.y` is set.
		VertexValues Before;

		MotionViews(const glm::mat4 &drawn, const glm::mat4 &current, const glm::mat4 &previous)
			: Drawn(PassClip::OfScene(drawn)), Current(current), Previous(previous),
			  DrawnAnchor(PassAnchor::OfScene(drawn)), CurrentAnchor(PassAnchor::OfMatrix(current)),
			  PreviousAnchor(PassAnchor::OfMatrix(previous)) {}
	};
	static_assert(
		sizeof(MotionViews) == 400,
		"three matrices, a table, three anchors and six rows of values in motion-rows.glsl"
	);

	// Finds the rows of a view that are not where they were last frame.
	class RowMotion {
	  public:
		// Starts a frame.
		//
		// @param keep  Whether last frame's rows are worth comparing with.
		// @param table What promises that the write counts `Rests` is given go on from those
		//              of the last frame, or zero. See `InstanceResidency::Generation`.
		void Begin(bool keep, uint64_t table = 0);

		// Whether a drawn row without joints or authored values is the one last visited in
		// its slot, by how often that was written. It then has not moved and is remembered
		// for the next frame, and `Visit` is not needed.
		bool Rests(uint32_t slot, uint32_t writes) {
			if (slot >= Marks.size() || Marks[slot].Writes != writes || writes == 0) return false;
			Marks[slot].Frame = Frame;
			return true;
		}

		// Compares one drawn row with last frame's and remembers it for the next.
		//
		// @param slot      Its resident slot.
		// @param key       What the slot holds, so a reused slot is not a move.
		// @param skin      Its skin word; see `InstanceSkinWord` in instance.glsl.
		// @param joints    How many joints it poses, 0 for none.
		// @param pose      This frame's joint words.
		// @param values    What the `Vertex` of its surface reads this frame, or null
		//                  for one that leaves the vertices where they are. It may do
		//                  anything with the clock, so a row with one always moves.
		// @param writes    How often its slot was written, for `Rests`, or zero.
		// @return Whether it moved.
		bool Visit(
			uint32_t slot,
			const InstanceKey &key,
			const GpuInstance &row,
			uint32_t skin,
			uint32_t joints,
			std::span<const uint32_t> pose,
			const VertexValues *values = nullptr,
			uint32_t writes = 0
		);

		// Gives a level of the row `Visit` just said has moved the same motion. A
		// level is drawn from its own row of the level plan, fitted to its own mesh.
		//
		// @param at        The level's row in the plan.
		// @param base      The row that was visited.
		// @param level     The level's row.
		// @param skinned   Whether the level poses the part's joints.
		// @param billboard Whether it turns to the eye and not with the part.
		void
		Follow(uint32_t at, const GpuInstance &base, const GpuInstance &level, bool skinned, bool billboard);

		// Ends the frame, keeping this frame's joints for the next. The words of
		// this frame's motion buffer stay readable until the next `Begin`.
		void End(std::span<const uint32_t> pose);

		// The motion buffer: a header, a row index for each resident slot, one for
		// each row of the level plan, the rows, last frame's joints and what the
		// authored `Vertex` of the rows read. Empty when nothing moved.
		std::span<const uint32_t> Words() const {
			return Packed;
		}
		uint32_t Moved() const {
			return static_cast<uint32_t>(Rows.size());
		}
		// Whether a row's shape came from the deform stage this frame, so its
		// vertices are worth keeping for the next.
		bool DrewDeformed() const {
			return Deformed;
		}

	  private:
		struct Held {
			InstanceKey Key;
			glm::vec3 Position{0.0f};
			glm::vec3 Scale{1.0f};
			PackedRotation Rotation;
			uint32_t Skin = UINT32_MAX;
			// Its place in `Values`, or `MotionRow::NONE`.
			uint32_t Values = MotionRow::NONE;
		};
		// What is asked of every drawn row, apart from what is held of it.
		struct Mark {
			// The last frame it was drawn in.
			uint32_t Frame = 0;
			// `Rests` for these, or zero for a row that has to be visited.
			uint32_t Writes = 0;
		};
		std::vector<Held> Slots;
		std::vector<Mark> Marks;
		uint64_t Table = 0;
		std::vector<MotionRow> Rows;
		// The resident slot of each of `Rows`.
		std::vector<uint32_t> RowSlots;
		// The levels that follow one of them: rows of the level plan and their motion.
		std::vector<uint32_t> LevelSlots;
		std::vector<MotionRow> LevelRows;
		std::vector<uint32_t> Pose;
		// What the `Vertex` of this frame's rows reads and of last frame's read. Rows
		// that follow each other with the same share one.
		std::vector<VertexValues> Values, ValuesBefore;
		std::vector<uint32_t> Packed;
		uint32_t Frame = 1;
		bool Compare = false;
		bool Deformed = false;
	};

	// One image a view keeps between frames.
	struct TemporalImage {
		SDL_GPUTexture *Texture = nullptr;
		uint32_t Width = 0, Height = 0;
		SDL_GPUTextureFormat Format = SDL_GPU_TEXTUREFORMAT_INVALID;
	};

	// What `upscale/Fsr2.cpp` keeps beside `TemporalView::Colour`. The pairs hold
	// the frame before in the other half.
	struct Fsr2Images {
		std::array<TemporalImage, 2> Exposure, Velocity, LockStatus, LumaHistory;
		TemporalImage Luminance, Depth, LockLuma, Locks, Reactive, Prepared;
		// A word a drawn pixel: the nearest depth thrown back onto it.
		SDL_GPUBuffer *PreviousDepth = nullptr;
		uint32_t PreviousDepthCapacity = 0;
	};

	// What the passes of `upscale/Neural.cpp` hand each other. No frame needs the last one's.
	struct NeuralImages {
		// A pass writes one image for each four channels of a layer. As many as the shaders
		// of the network have, which `scripts/neural-upscaler` writes.
		static constexpr uint32_t LAYERS = 6;

		TemporalImage History;
		std::array<TemporalImage, 5> Features;
		std::array<TemporalImage, 2> Box;
		std::array<std::array<TemporalImage, LAYERS>, 2> Layers;
	};

	// What passes drawn over the upscaled picture read: a copy of that picture, and the
	// small one's surfaces. Made only while a pass asks for it; see `scene::RenderPass`.
	struct LatePassImages {
		TemporalImage Colour, Depth, Normal, Albedo, Emissive;
	};

	// What `raytrace/RayLighting` keeps for one node.
	struct RayLightingImages;
	// What `upscale/Dlss` keeps.
	struct DlssView;

	struct TemporalView {
		TemporalIdentity Identity;
		// Whether the frame before was drawn to the end, so its images and rows hold.
		bool Ready = false;
		// Whether a frame is being recorded that has not been submitted yet, and into what.
		bool Recording = false;
		SDL_GPUCommandBuffer *Command = nullptr;
		// Frames drawn since the history started, which is also the jitter's phase.
		uint32_t Phase = 0;
		// The phase an upscaler last kept its images in, which says whether they
		// hold the frame before.
		uint32_t KeptPhase = 0;
		// How many more frames to draw after the scene last changed.
		uint32_t Settle = 0;
		// `Renderer::Impl::FrameCounter` when the view last opened.
		uint64_t LastFrame = 0;

		// Seconds since the frame before.
		float SinceLast = 0.0f;
		// `Renderer::Impl::AnimationSeconds` when it was drawn.
		double Seconds = 0.0;

		// This frame's camera, and the one before it. Neither is jittered.
		glm::mat4 ViewProjection{1.0f}, PreviousViewProjection{1.0f};
		glm::mat4 Projection{1.0f}, PreviousProjection{1.0f};
		core::CFrame Camera, PreviousCamera;
		// In drawn pixels, right and down.
		glm::vec2 Jitter{0.0f}, PreviousJitter{0.0f};

		// The wind the last frame's plants stood in and who walked through them. No
		// clock runs below zero, so that is a frame without plants.
		FoliageBreeze Breeze{.Clock = glm::vec4(-1.0f)};

		RowMotion Motion;
		// `Renderer::Impl::FrameCounter` of the frame its images hold, once one had motion.
		uint64_t MotionFrame = 0;
		SDL_GPUBuffer *MotionRows = nullptr;
		uint32_t MotionCapacity = 0;
		SDL_GPUBuffer *DeformedVertices = nullptr;
		uint32_t DeformedCapacity = 0;
		// Whether `DeformedVertices` holds the frame before.
		bool DeformedReady = false;

		// The built-in upscaler: colour with its weight in alpha; distance from the
		// eye, each surface's own motion and the nearest depth around it; and the
		// colours each pixel took lately.
		// Which of each pair holds the frame before is `Phase & 1`.
		std::array<TemporalImage, 2> Colour, Surface, Range;
		// What `temporal-hints.comp` says of each pixel. The frame before's tells where
		// something translucent stood, which is still in the history.
		std::array<TemporalImage, 2> Hints;
		Fsr2Images Fsr;
		LatePassImages Late;
		// By the name of the node that traces them.
		std::map<uint32_t, std::shared_ptr<RayLightingImages>> Rays;
		// Whether rays saw the sun for the whole of the last picture, so the next
		// one's shadow map need not hold what is far off.
		bool SunTraced = false;
		// What rays leave for the mouths of wormholes, drawn after them. How far off the nearest
		// thing is, glass included, or null without glass or mouths.
		SDL_GPUTexture *GlassDepth = nullptr;
		// The pairs whose light rays have brought to what the eye sees, a bit each in the order of
		// `WorldLighting::Wormholes`.
		uint32_t DoorsLit = 0;
		// What rays saw through the flat doorways of this view, for `wormhole-doorway.frag` to show.
		struct TracedDoorways {
			SDL_GPUTexture *Light = nullptr, *Guide = nullptr, *Plain = nullptr, *Moments = nullptr;
			// Scene pixels a traced side, or 0 for nothing traced.
			uint32_t Scale = 0;
			// The pairs they went through, a bit each as in `DoorsLit`.
			uint32_t Pairs = 0;
		} Doorways;
		// What the engine's own network leaves itself for the next frame, as `Colour` is paired.
		std::array<std::array<TemporalImage, 3>, 2> NeuralState;
		// NVIDIA's network for this view, once a frame asked for it.
		std::shared_ptr<DlssView> Dlss;

		// Maps this frame's clip space to last frame's.
		glm::mat4 Reprojection() const;
	};

	// Every view's history and the pipelines they share.
	struct TemporalResources {
		explicit TemporalResources(RendererAccess::Impl &state) : State(state) {}
		TemporalResources(const TemporalResources &) = delete;
		TemporalResources &operator=(const TemporalResources &) = delete;
		~TemporalResources();

		// The history of the view drawing into a target slot, made on first use.
		TemporalView &At(size_t slot);

		// Whether a slot has a history at all.
		bool Holds(size_t slot) const {
			return slot < Views.size() && Views[slot] != nullptr;
		}

		// Forgets a slot's history and gives its images back.
		void Release(size_t slot);

		// Gives back what views that stopped being drawn, or stopped being fitted, hold. Called as
		// a view opens.
		void ReleaseIdle();

		// Marks the views recorded into `command` finished, or forgets them.
		void Submitted(SDL_GPUCommandBuffer *command, bool completed);

		// Makes `image` this size and format, storage and sampled.
		// @param target  Also a render target.
		// @param storage Whether compute writes it, which not every format allows.
		// @return False when the device refuses; a changed image holds nothing.
		bool Ensure(
			TemporalImage &image,
			uint32_t width,
			uint32_t height,
			SDL_GPUTextureFormat format,
			bool target = false,
			bool storage = true
		);

		// Gives back a view's images for late passes.
		void ReleaseLate(TemporalView &view);

		// Makes a storage buffer hold at least `bytes`, doubling so growth settles.
		bool
		Reserve(SDL_GPUBuffer *&buffer, uint32_t &capacity, uint32_t bytes, SDL_GPUBufferUsageFlags usage);

		// Copies words into a view's motion buffer.
		bool UploadMotion(SDL_GPUCommandBuffer *command, TemporalView &view);

		// Keeps this frame's deformed vertices for the next one's motion.
		bool KeepDeformed(SDL_GPUCommandBuffer *command, TemporalView &view);

		// The pipelines, each built when a frame first needs it.
		bool EnsureVelocity(SDL_GPUTextureFormat target);
		// What the pipelines that draw moved rows are made from, a surface's own with
		// them. Valid while this lives; null when its fragment stage does not load.
		const SDL_GPUGraphicsPipelineCreateInfo *RowsInfo();
		bool EnsureUpscale();
		bool EnsureFsr2();
		bool EnsureNeural();

		// The one-frame upscaler's image before it is sharpened. Every view draws
		// it afresh, so they share one as big as the biggest.
		TemporalImage Enlarged;
		// A finished picture before it is fitted to its view, shared for the same reason, and
		// `Renderer::Impl::FrameCounter` when a view last needed it.
		TemporalImage Built;
		uint64_t BuiltFrame = 0;
		// Shared too, and when a view last needed them.
		NeuralImages Network;
		uint64_t NetworkFrame = 0;

		TargetPipeline Rows, PackedRows, CameraVelocity, Sharpen, Enlarge, Fit;
		SDL_GPUComputePipeline *Hints = nullptr;
		SDL_GPUComputePipeline *Accumulate = nullptr;
		// The passes of FSR 2, in the order they run.
		std::array<SDL_GPUComputePipeline *, 6> Fsr2{};
		// The passes of the engine's own network, in the order they run.
		std::array<SDL_GPUComputePipeline *, 4> Neural{};
		bool RowsTried = false, UpscaleTried = false, Fsr2Tried = false, NeuralTried = false;

	  private:
		RendererAccess::Impl &State;
		std::vector<std::unique_ptr<TemporalView>> Views;
		SDL_GPUTransferBuffer *Transfer = nullptr;
		uint32_t TransferCapacity = 0;
		SDL_GPUShader *RowsFragment = nullptr;
		SDL_GPUColorTargetDescription RowsTarget{};
		SDL_GPUGraphicsPipelineCreateInfo RowsDescription{};
		bool RowsFragmentTried = false;
	};
}
