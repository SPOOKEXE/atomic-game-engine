#include "upscale/TemporalViews.hpp"

#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "compute/MeshDeformStage.hpp"
#include "raytrace/RayLighting.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// Past these a frame's change is a cut. A turn of 45 degrees or a jump of 10
		// metres in one frame leaves little of the last picture on the screen.
		constexpr float CUT_FACING = 0.7071f;
		constexpr float CUT_DISTANCE = 10.0f;
		// How many times larger or smaller a lens may show things than it did last frame.
		// An upscaled frame draws one pixel for 1.5 to 2 shown ones a side, so a picture
		// stretched by less than 1.5 still knows more than the new frame does alone. The
		// other way 1.5 leaves 4/9 of the new picture with a past, about what the largest
		// turn above leaves of a wide one.
		constexpr double CUT_ZOOM = 1.5;
		// How far the middle may slide, in halves of the picture.
		constexpr double CUT_SLIDE = 1.0;

		float Halton(uint32_t index, uint32_t base) {
			float fraction = 1.0f, result = 0.0f;
			for (; index > 0; index /= base) {
				fraction /= static_cast<float>(base);
				result += fraction * static_cast<float>(index % base);
			}
			return result;
		}

		// Three words a table, where the rows start and where the joints do.
		constexpr uint32_t HEADER_WORDS = 8;
		constexpr uint32_t ROW_WORDS = sizeof(MotionRow) / sizeof(uint32_t);
		constexpr uint32_t VALUE_WORDS = sizeof(VertexValues) / sizeof(uint32_t);
		constexpr uint32_t DEFORMED = 0x80000000u;
	}

	glm::vec2 JitterOf(uint32_t phase) {
		// Index 0 of a Halton sequence is the corner, which no other index balances.
		return {Halton(phase + 1, 2) - 0.5f, Halton(phase + 1, 3) - 0.5f};
	}

	uint32_t JitterPhases(float scale) {
		const float side = 1.0f / std::clamp(scale, 0.1f, 1.0f);
		return static_cast<uint32_t>(std::ceil(8.0f * side * side));
	}

	glm::mat4
	JitterProjection(const glm::mat4 &projection, glm::vec2 offset, uint32_t width, uint32_t height) {
		glm::mat4 jittered = projection;
		const float right = 2.0f * offset.x / static_cast<float>(std::max(width, 1u));
		const float up = -2.0f * offset.y / static_cast<float>(std::max(height, 1u));
		for (int column = 0; column < 4; ++column) {
			jittered[column][0] += right * projection[column][3];
			jittered[column][1] += up * projection[column][3];
		}
		return jittered;
	}

	bool IsCameraCut(const core::CFrame &before, const core::CFrame &after) {
		return (after.Position - before.Position).Magnitude() > CUT_DISTANCE ||
			   before.LookVector().Dot(after.LookVector()) < CUT_FACING ||
			   before.UpVector().Dot(after.UpVector()) < CUT_FACING;
	}

	bool IsLensCut(const glm::mat4 &before, const glm::mat4 &after) {
		if (before == after) return false;
		// Where the corners of the new picture lay in the last one. The middle is taken at the
		// nearest and at the farthest depth, because a leaning projection slides the one and not
		// the other, and what stays in the picture keeps its past.
		const glm::dmat4 back = glm::dmat4(before) * glm::inverse(glm::dmat4(after));
		double slide = std::numeric_limits<double>::infinity();
		for (const double depth : {0.0, 1.0}) {
			glm::dvec2 corners[4];
			for (int corner = 0; corner < 4; ++corner) {
				const glm::dvec4 at =
					back *
					glm::dvec4((corner & 1) != 0 ? 1.0 : -1.0, (corner & 2) != 0 ? 1.0 : -1.0, depth, 1.0);
				if (!(at.w > 0.0)) return true;
				corners[corner] = glm::dvec2(at) / at.w;
			}
			const glm::dvec2 spans{
				glm::length(corners[1] - corners[0]) * 0.5, glm::length(corners[2] - corners[0]) * 0.5
			};
			for (const double span : {spans.x, spans.y})
				if (!(span <= CUT_ZOOM && span * CUT_ZOOM >= 1.0)) return true;
			const glm::dvec2 middle = (corners[0] + corners[3]) * 0.5;
			slide = std::min(slide, std::max(std::abs(middle.x), std::abs(middle.y)));
		}
		return !(slide <= CUT_SLIDE);
	}

	glm::vec2 DepthUnder(const glm::mat4 &before, const glm::mat4 &now) {
		// With perspective a depth is a constant and a part of one over the distance, and
		// without it a constant and a part of the distance. The constant is divided by the
		// sign a camera's forward axis has, which is minus for one that looks along -Z.
		const bool perspective = now[2][3] != 0.0f;
		const int part = perspective ? 3 : 2, constant = perspective ? 2 : 3;
		if (before[part][2] == 0.0f || before[constant][3] == 0.0f) return {0.0f, 1.0f};
		const double scale = double(now[part][2]) / double(before[part][2]);
		const double is = double(now[constant][2]) / double(now[constant][3]);
		return {is - scale * double(before[constant][2]) / double(before[constant][3]), scale};
	}

	void RowMotion::Begin(bool keep, uint64_t table) {
		if (std::exchange(Table, table) != table)
			for (Mark &mark : Marks)
				mark.Writes = 0;
		Compare = keep;
		++Frame;
		Deformed = false;
		Rows.clear();
		RowSlots.clear();
		LevelRows.clear();
		LevelSlots.clear();
		Packed.clear();
		std::swap(Values, ValuesBefore);
		Values.clear();
	}

	bool RowMotion::Visit(
		uint32_t slot,
		const InstanceKey &key,
		const GpuInstance &row,
		uint32_t skin,
		uint32_t joints,
		std::span<const uint32_t> pose,
		const VertexValues *values,
		uint32_t writes
	) {
		if (slot >= Slots.size()) {
			Slots.resize(slot + 1);
			Marks.resize(slot + 1);
		}
		Held &held = Slots[slot];
		Mark &mark = Marks[slot];
		const bool deformed = skin != UINT32_MAX && (skin & DEFORMED) != 0;
		Deformed |= deformed;
		const bool known = Compare && mark.Frame + 1 == Frame && held.Key == key;
		const bool placed = held.Position == row.Position && held.Scale == row.Scale &&
							std::memcmp(&held.Rotation, &row.Rotation, sizeof(PackedRotation)) == 0;
		mark = {Frame, skin == UINT32_MAX && values == nullptr ? writes : 0};
		// Most rows of most frames end here, with nothing but the mark written.
		if (known && placed && skin == UINT32_MAX && held.Skin == UINT32_MAX && values == nullptr &&
			held.Values == MotionRow::NONE)
			return false;
		const Held before = held;
		held.Key = key;
		held.Position = row.Position;
		held.Scale = row.Scale;
		held.Rotation = row.Rotation;
		held.Skin = skin;
		held.Values = MotionRow::NONE;
		if (values != nullptr) {
			if (Values.empty() || Values.back() != *values) Values.push_back(*values);
			held.Values = static_cast<uint32_t>(Values.size() - 1);
		}
		if (!known) return false;

		MotionRow motion{
			.Position = before.Position,
			.Joints = MotionRow::NONE,
			.Scale = before.Scale,
			.Deformed = MotionRow::NONE,
			.Rotation = before.Rotation,
			.Values = values != nullptr ? before.Values : MotionRow::NONE,
		};
		bool moved = !placed || motion.Values != MotionRow::NONE;
		if (deformed) {
			// The stage writes a part's vertices only while it bends, so any
			// deformed part is taken to have changed shape.
			if (before.Skin != UINT32_MAX && (before.Skin & DEFORMED) != 0) {
				motion.Deformed = before.Skin & ~DEFORMED;
				moved = true;
			}
		} else if (skin != UINT32_MAX && joints != 0 && before.Skin != UINT32_MAX &&
				   (before.Skin & DEFORMED) == 0) {
			const size_t words = size_t(joints) * GPU_JOINT_WORDS;
			const size_t from = size_t(before.Skin) * GPU_JOINT_WORDS, to = size_t(skin) * GPU_JOINT_WORDS;
			if (from + words <= Pose.size() && to + words <= pose.size()) {
				motion.Joints = static_cast<uint32_t>(from);
				moved |= std::memcmp(Pose.data() + from, pose.data() + to, words * sizeof(uint32_t)) != 0;
			}
		}
		if (!moved) return false;
		Rows.push_back(motion);
		RowSlots.push_back(slot);
		return true;
	}

	void RowMotion::Follow(
		uint32_t at, const GpuInstance &base, const GpuInstance &level, bool skinned, bool billboard
	) {
		if (Rows.empty()) return;
		const MotionRow &was = Rows.back();
		// Without last frame's joints there is no telling where its vertices were.
		if (skinned && was.Joints == MotionRow::NONE) return;
		glm::vec3 grown{1.0f};
		for (int axis = 0; axis < 3; ++axis)
			if (base.Scale[axis] != 0.0f) grown[axis] = was.Scale[axis] / base.Scale[axis];
		// Both rows hang on one frame, so what lies between them turns and grows with it.
		const glm::quat now = UnpackRotation(base.Rotation), before = UnpackRotation(was.Rotation);
		const glm::vec3 apart = glm::conjugate(now) * (level.Position - base.Position);
		const glm::vec3 position = was.Position + before * (apart * grown);
		// A billboard stands on the part's height with the axis a mesh has its depth on.
		if (billboard) grown.z = grown.y;
		LevelRows.push_back({
			.Position = position,
			.Joints = skinned ? was.Joints : MotionRow::NONE,
			.Scale = level.Scale * grown,
			.Deformed = MotionRow::NONE,
			.Rotation = billboard
							? level.Rotation
							: PackRotation(before * (glm::conjugate(now) * UnpackRotation(level.Rotation))),
			.Values = was.Values,
		});
		LevelSlots.push_back(at);
	}

	void RowMotion::End(std::span<const uint32_t> pose) {
		if (!Rows.empty()) {
			const auto rows = static_cast<uint32_t>(Rows.size());
			const uint32_t all = rows + static_cast<uint32_t>(LevelRows.size());
			struct Range {
				uint32_t First = 0, Count = 0;
			};
			const auto rangeOf = [](const std::vector<uint32_t> &slots) {
				if (slots.empty()) return Range{};
				const auto [low, high] = std::minmax_element(slots.begin(), slots.end());
				return Range{*low, *high - *low + 1};
			};
			const Range slots = rangeOf(RowSlots), levels = rangeOf(LevelSlots);
			const uint32_t levelsAt = HEADER_WORDS + slots.Count;
			const uint32_t rowsAt = levelsAt + levels.Count;
			const uint32_t poseAt = rowsAt + all * ROW_WORDS;
			const bool posed = std::any_of(Rows.begin(), Rows.end(), [](const MotionRow &row) {
				return row.Joints != MotionRow::NONE;
			});
			const auto valuesAt = static_cast<uint32_t>(poseAt + (posed ? Pose.size() : 0));
			bool authored = false;
			for (std::vector<MotionRow> *const list : {&Rows, &LevelRows})
				for (MotionRow &row : *list) {
					if (row.Values == MotionRow::NONE) continue;
					row.Values = valuesAt + row.Values * VALUE_WORDS;
					authored = true;
				}
			Packed.assign(valuesAt + (authored ? ValuesBefore.size() * VALUE_WORDS : 0), MotionRow::NONE);
			const std::array<uint32_t, HEADER_WORDS> header{
				slots.First, slots.Count, HEADER_WORDS, levels.First, levels.Count, levelsAt, rowsAt, poseAt
			};
			std::copy(header.begin(), header.end(), Packed.begin());
			for (uint32_t index = 0; index < rows; ++index)
				Packed[HEADER_WORDS + RowSlots[index] - slots.First] = index;
			for (uint32_t index = rows; index < all; ++index)
				Packed[levelsAt + LevelSlots[index - rows] - levels.First] = index;
			std::memcpy(Packed.data() + rowsAt, Rows.data(), Rows.size() * sizeof(MotionRow));
			if (!LevelRows.empty())
				std::memcpy(
					Packed.data() + rowsAt + rows * ROW_WORDS,
					LevelRows.data(),
					LevelRows.size() * sizeof(MotionRow)
				);
			if (posed) std::copy(Pose.begin(), Pose.end(), Packed.begin() + poseAt);
			if (authored)
				std::memcpy(
					Packed.data() + valuesAt, ValuesBefore.data(), ValuesBefore.size() * sizeof(VertexValues)
				);
		}
		Pose.assign(pose.begin(), pose.end());
	}

	glm::mat4 TemporalView::Reprojection() const {
		// In doubles: a world kilometres across loses the small motion between two
		// frames when a float inverse is multiplied back.
		return glm::mat4(glm::dmat4(PreviousViewProjection) * PassUnclip::InDoubles(ViewProjection));
	}

	namespace {
		// A view not drawn for this many frames gives its images back.
		constexpr uint64_t IDLE_FRAMES = 240;

		void ReleaseImage(SDL_GPUDevice *device, TemporalImage &image) {
			if (image.Texture != nullptr) gpu::ReleaseTexture(device, image.Texture);
			image = {};
		}

		void ReleaseImages(SDL_GPUDevice *device, LatePassImages &late) {
			for (TemporalImage *image :
				 {&late.Colour, &late.Depth, &late.Normal, &late.Albedo, &late.Emissive})
				ReleaseImage(device, *image);
		}

		void ReleaseImages(SDL_GPUDevice *device, NeuralImages &network) {
			ReleaseImage(device, network.History);
			for (TemporalImage &image : network.Features)
				ReleaseImage(device, image);
			for (TemporalImage &image : network.Box)
				ReleaseImage(device, image);
			for (auto &layer : network.Layers)
				for (TemporalImage &image : layer)
					ReleaseImage(device, image);
		}

		void ReleaseView(SDL_GPUDevice *device, TemporalView &view) {
			ReleaseImages(device, view.Late);
			for (auto &state : view.NeuralState)
				for (TemporalImage &image : state)
					ReleaseImage(device, image);
			for (TemporalImage *image :
				 {&view.Colour[0],
				  &view.Colour[1],
				  &view.Surface[0],
				  &view.Surface[1],
				  &view.Range[0],
				  &view.Range[1],
				  &view.Hints[0],
				  &view.Hints[1]})
				ReleaseImage(device, *image);
			Fsr2Images &fsr = view.Fsr;
			for (auto *pair : {&fsr.Exposure, &fsr.Velocity, &fsr.LockStatus, &fsr.LumaHistory})
				for (TemporalImage &image : *pair)
					ReleaseImage(device, image);
			for (TemporalImage *image :
				 {&fsr.Luminance, &fsr.Depth, &fsr.LockLuma, &fsr.Locks, &fsr.Reactive, &fsr.Prepared})
				ReleaseImage(device, *image);
			if (fsr.PreviousDepth != nullptr) gpu::ReleaseBuffer(device, fsr.PreviousDepth);
			for (const auto &[node, images] : view.Rays)
				ReleaseRayLighting(device, *images);
			if (view.MotionRows != nullptr) gpu::ReleaseBuffer(device, view.MotionRows);
			if (view.DeformedVertices != nullptr) gpu::ReleaseBuffer(device, view.DeformedVertices);
		}
	}

	TemporalResources::~TemporalResources() {
		for (const auto &view : Views)
			if (view) ReleaseView(State.Device, *view);
		State.Graphics.ReleaseShader(RowsFragment);
		ReleaseImage(State.Device, Enlarged);
		ReleaseImage(State.Device, Built);
		ReleaseImages(State.Device, Network);
		if (Transfer != nullptr) gpu::ReleaseTransferBuffer(State.Device, Transfer);
		for (SDL_GPUComputePipeline *pipeline : {Hints, Accumulate})
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(State.Device, pipeline);
		for (SDL_GPUComputePipeline *pipeline : Fsr2)
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(State.Device, pipeline);
		for (SDL_GPUComputePipeline *pipeline : Neural)
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(State.Device, pipeline);
	}

	TemporalView &TemporalResources::At(size_t slot) {
		if (Views.size() <= slot) Views.resize(slot + 1);
		if (!Views[slot]) Views[slot] = std::make_unique<TemporalView>();
		return *Views[slot];
	}

	void TemporalResources::Release(size_t slot) {
		if (slot >= Views.size() || !Views[slot]) return;
		ReleaseView(State.Device, *Views[slot]);
		Views[slot].reset();
	}

	void TemporalResources::ReleaseIdle() {
		for (size_t slot = 0; slot < Views.size(); ++slot)
			if (Views[slot] && Views[slot]->LastFrame + IDLE_FRAMES < State.FrameCounter) Release(slot);
		if (Built.Texture != nullptr && BuiltFrame + IDLE_FRAMES < State.FrameCounter)
			ReleaseImage(State.Device, Built);
		if (Network.History.Texture != nullptr && NetworkFrame + IDLE_FRAMES < State.FrameCounter)
			ReleaseImages(State.Device, Network);
	}

	void TemporalResources::Submitted(SDL_GPUCommandBuffer *command, bool completed) {
		for (const auto &view : Views) {
			if (!view || !view->Recording || (command != nullptr && view->Command != command)) continue;
			view->Recording = false;
			view->Command = nullptr;
			view->Ready = completed;
		}
	}

	bool TemporalResources::Ensure(
		TemporalImage &image,
		uint32_t width,
		uint32_t height,
		SDL_GPUTextureFormat format,
		bool target,
		bool storage
	) {
		if (image.Texture != nullptr && image.Width == width && image.Height == height &&
			image.Format == format)
			return true;
		ReleaseImage(State.Device, image);
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = format;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		if (storage) info.usage |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
		if (target) info.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		image.Texture = gpu::CreateTexture(State.Device, &info);
		if (image.Texture == nullptr) {
			ENGINE_ERROR("temporal image {}x{}: {}", width, height, SDL_GetError());
			return false;
		}
		image.Width = width;
		image.Height = height;
		image.Format = format;
		return true;
	}

	void TemporalResources::ReleaseLate(TemporalView &view) {
		ReleaseImages(State.Device, view.Late);
	}

	bool TemporalResources::Reserve(
		SDL_GPUBuffer *&buffer, uint32_t &capacity, uint32_t bytes, SDL_GPUBufferUsageFlags usage
	) {
		if (buffer != nullptr && capacity >= bytes) return true;
		if (buffer != nullptr) gpu::ReleaseBuffer(State.Device, buffer);
		SDL_GPUBufferCreateInfo info{};
		info.usage = usage;
		info.size = std::bit_ceil(std::max(bytes, 4096u));
		buffer = gpu::CreateBuffer(State.Device, &info);
		capacity = buffer != nullptr ? info.size : 0;
		if (buffer == nullptr) ENGINE_ERROR("temporal buffer of {} bytes: {}", info.size, SDL_GetError());
		return buffer != nullptr;
	}

	bool TemporalResources::UploadMotion(SDL_GPUCommandBuffer *command, TemporalView &view) {
		const std::span<const uint32_t> words = view.Motion.Words();
		const uint32_t bytes = static_cast<uint32_t>(words.size_bytes());
		if (!Reserve(view.MotionRows, view.MotionCapacity, bytes, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ))
			return false;
		if (TransferCapacity < bytes) {
			if (Transfer != nullptr) gpu::ReleaseTransferBuffer(State.Device, Transfer);
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = std::bit_ceil(std::max(bytes, 4096u));
			Transfer = gpu::CreateTransferBuffer(State.Device, &info);
			TransferCapacity = Transfer != nullptr ? info.size : 0;
			if (Transfer == nullptr) return false;
		}
		void *mapped = SDL_MapGPUTransferBuffer(State.Device, Transfer, true);
		if (mapped == nullptr) return false;
		std::memcpy(mapped, words.data(), bytes);
		SDL_UnmapGPUTransferBuffer(State.Device, Transfer);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const SDL_GPUTransferBufferLocation source{Transfer, 0};
		const SDL_GPUBufferRegion destination{view.MotionRows, 0, bytes};
		gpu::UploadBuffer(copy, &source, &destination, true, "motion rows");
		SDL_EndGPUCopyPass(copy);
		return true;
	}

	bool TemporalResources::KeepDeformed(SDL_GPUCommandBuffer *command, TemporalView &view) {
		view.DeformedReady = false;
		SDL_GPUBuffer *const drawn = State.MeshDeform ? State.MeshDeform->DrawBuffer() : nullptr;
		const uint32_t bytes = State.MeshDeform ? State.MeshDeform->DrawBytes() : 0;
		if (drawn == nullptr || bytes == 0) return true;
		if (!Reserve(
				view.DeformedVertices, view.DeformedCapacity, bytes, SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ
			))
			return false;
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const SDL_GPUBufferLocation from{drawn, 0}, to{view.DeformedVertices, 0};
		SDL_CopyGPUBufferToBuffer(copy, &from, &to, bytes, true);
		SDL_EndGPUCopyPass(copy);
		view.DeformedReady = true;
		return true;
	}

	// The row pipelines take the opaque one's vertex layout and depth format. Their
	// depth is pulled toward the eye a touch, so a surface passes the test against
	// the depth the opaque pass wrote for it.
	const SDL_GPUGraphicsPipelineCreateInfo *TemporalResources::RowsInfo() {
		if (!RowsFragmentTried) {
			RowsFragmentTried = true;
			RowsFragment = State.LoadShader("velocity.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
			SDL_GPUGraphicsPipelineCreateInfo &info = RowsDescription;
			info = State.VariantOpaqueInfo;
			info.fragment_shader = RowsFragment;
			info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
			info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
			SceneDepth::PullNearer(info.rasterizer_state);
			info.depth_stencil_state.enable_depth_test = true;
			info.depth_stencil_state.enable_depth_write = false;
			info.depth_stencil_state.compare_op = SceneDepth::NEARER_OR_SAME;
			RowsTarget.format = SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
			info.target_info.color_target_descriptions = &RowsTarget;
			info.target_info.num_color_targets = 1;
		}
		return RowsFragment != nullptr ? &RowsDescription : nullptr;
	}

	bool TemporalResources::EnsureVelocity(SDL_GPUTextureFormat target) {
		if (!State.EnsureFullscreen(CameraVelocity, "velocity-camera.frag", 1, 1, std::array{target}))
			return false;
		if (RowsTried) return true;
		RowsTried = true;
		SDL_GPUShader *vertex = State.LoadShader("velocity.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 1, 8);
		SDL_GPUShader *packed = State.LoadShader("packed-velocity.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2, 8);
		if (const auto *const rows = RowsInfo(); vertex != nullptr && packed != nullptr && rows != nullptr) {
			RowsTarget.format = target;
			SDL_GPUGraphicsPipelineCreateInfo info = *rows;
			info.vertex_shader = vertex;
			std::vector<TargetPipelines::Wanted> wanted;
			wanted.emplace_back(Rows, info);
			info.vertex_shader = packed;
			info.vertex_input_state = SDL_GPUVertexInputState{};
			wanted.emplace_back(PackedRows, info);
			if (!State.Graphics.CreateAll(std::move(wanted), State.Binary.Form == resources::ShaderForm::Msl))
				ENGINE_ERROR("velocity pipeline: {}", SDL_GetError());
		}
		State.Graphics.ReleaseShader(vertex);
		State.Graphics.ReleaseShader(packed);
		State.VelocityPipeline = Rows;
		State.PackedVelocityPipeline = PackedRows;
		return true;
	}

	bool TemporalResources::EnsureUpscale() {
		if (!UpscaleTried) {
			UpscaleTried = true;
			Hints = State.LoadComputePipeline("temporal-hints.comp", 8, 0, 2, 0, 8, 8);
			Accumulate = State.LoadComputePipeline("temporal-upscale.comp", 4, 0, 2, 0, 8, 8);
		}
		return Hints != nullptr && Accumulate != nullptr;
	}
}
