#include "impostor/ImpostorLibrary.hpp"

#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "presentation/GpuCommandIdentity.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>

#include <SDL3/SDL_timer.h>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

namespace engine::render {
	namespace {
		// Frames the working images outlive the last bake.
		constexpr uint64_t IMPOSTOR_WORK_FRAMES = 240;
		constexpr uint32_t IMPOSTOR_SIDE = IMPOSTOR_VIEWS * IMPOSTOR_TILE;
		// The level of a drawn row whose views are as large as the atlas's.
		constexpr uint32_t IMPOSTOR_SHRUNK = std::bit_width(IMPOSTOR_SAMPLES) - 1;
		// A row is drawn and shrunk by itself, and takes all its levels into the atlas.
		constexpr uint32_t IMPOSTOR_ROW_LEVELS = IMPOSTOR_SHRUNK + IMPOSTOR_LEVELS;
		// Blocks of 4 by 4 pixels are 16 bytes, and one image of an atlas has so many.
		constexpr uint32_t IMPOSTOR_BLOCK = 4, IMPOSTOR_BLOCK_BYTES = 16;
		constexpr uint32_t ImpostorBlocks() {
			uint32_t blocks = 0;
			for (uint32_t level = 0; level < IMPOSTOR_LEVELS; ++level) {
				const uint32_t across = (IMPOSTOR_SIDE >> level) / IMPOSTOR_BLOCK;
				blocks += across * across;
			}
			return blocks;
		}
		constexpr uint32_t IMPOSTOR_BLOCKS = ImpostorBlocks();
		constexpr uint32_t IMPOSTOR_PACKED_BYTES =
			IMPOSTOR_BLOCKS * IMPOSTOR_BLOCK_BYTES * uint32_t(IMPOSTOR_FORMATS.size());
		// The same for one row of views.
		constexpr uint32_t IMPOSTOR_ROW_BLOCKS = IMPOSTOR_BLOCKS / IMPOSTOR_VIEWS;
		constexpr uint32_t IMPOSTOR_ROW_BYTES = IMPOSTOR_PACKED_BYTES / IMPOSTOR_VIEWS;
		constexpr uint32_t IMPOSTOR_PACK_GROUP = 16;
		static_assert(IMPOSTOR_BLOCKS % (IMPOSTOR_VIEWS * IMPOSTOR_PACK_GROUP) == 0);
		// From here on a pixel of a check counts as covered: half of its 16 samples. Drivers
		// store that half as 127 or as 128, so the limit lies between it and 7 samples.
		constexpr uint8_t IMPOSTOR_COVERED = 120;
		// `IMPOSTOR_GAIN` of `impostor-common.glsl`.
		constexpr float IMPOSTOR_GAIN = 2.0f;
		// `IMPOSTOR_EDGE` of the same file, and how `impostor-look.glsl` packs `Thin`.
		constexpr float IMPOSTOR_EDGE = 0.5f;
		constexpr uint32_t IMPOSTOR_THIN_LEVELS = 4, IMPOSTOR_THIN_BITS = 6;
		constexpr uint32_t IMPOSTOR_THIN_MOST = (1u << IMPOSTOR_THIN_BITS) - 1;
		// The share of its area an impostor has to miss before any of it is drawn by lot.
		constexpr float IMPOSTOR_LEAST_MISSING = 0.04f;

		// `IMPOSTOR_FORMATS` in blocks.
		constexpr std::array<SDL_GPUTextureFormat, IMPOSTOR_FORMATS.size()> IMPOSTOR_PACKED_FORMATS{
			SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB,
			SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM,
			SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM,
		};

		constexpr SDL_GPUTextureUsageFlags IMPOSTOR_DRAWN =
			SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;

		// `Check` of `impostor-check.vert`.
		struct ImpostorCheckUniforms {
			glm::vec4 Columns{float(IMPOSTOR_VIEWS), 0.0f, 0.0f, 0.0f};
			std::array<glm::vec4, IMPOSTOR_VIEWS> Eyes{};
		};

		uint64_t ImpostorBytes(uint32_t width, uint32_t height, uint32_t levels) {
			uint64_t bytes = 0;
			for (uint32_t level = 0; level < levels; ++level)
				bytes += uint64_t(std::max(width >> level, 1u)) * std::max(height >> level, 1u) * 4;
			return bytes;
		}

		SDL_GPUTexture *ImpostorImage(
			SDL_GPUDevice *device,
			SDL_GPUTextureFormat format,
			SDL_GPUTextureUsageFlags usage,
			uint32_t width,
			uint32_t height,
			uint32_t levels
		) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = format;
			info.usage = usage;
			info.width = width;
			info.height = height;
			info.layer_count_or_depth = 1;
			info.num_levels = levels;
			return gpu::CreateTexture(device, &info);
		}

		// The blocks come row by row with all levels of all images in each, and an upload wants
		// every level of an image in one piece.
		void GatherRows(const std::byte *rows, std::byte *images) {
			for (size_t image = 0; image < IMPOSTOR_FORMATS.size(); ++image)
				for (uint32_t level = 0; level < IMPOSTOR_LEVELS; ++level) {
					const uint32_t across = (IMPOSTOR_SIDE >> level) / IMPOSTOR_BLOCK;
					const size_t bytes = size_t(across) * across / IMPOSTOR_VIEWS * IMPOSTOR_BLOCK_BYTES;
					for (uint32_t row = 0; row < IMPOSTOR_VIEWS; ++row, images += bytes)
						std::memcpy(images, rows + size_t(row) * IMPOSTOR_ROW_BYTES, bytes);
					rows += bytes;
				}
		}

		void DropImage(SDL_GPUDevice *device, SDL_GPUTexture *&image) {
			if (image != nullptr) gpu::ReleaseTexture(device, std::exchange(image, nullptr));
		}

		// Directions between the baked ones, spread over the whole sphere: each is
		// near the middle of the three views that are mixed for it, which is where
		// an impostor is at its worst.
		std::array<ImpostorAxes, IMPOSTOR_VIEWS> ImpostorProbes() {
			std::array<ImpostorAxes, IMPOSTOR_VIEWS> probes;
			for (uint32_t probe = 0; probe < probes.size(); ++probe) {
				const uint32_t column = probe % 4, row = probe / 4;
				const glm::vec2 tile(column * 4 + 1 + row % 2, row * 4 + 1 + probe % 3);
				probes[probe] =
					ImpostorAxesAt(tile + glm::vec2(1.0f + float(probe % 2), 2.0f - float(probe % 2)) / 3.0f);
			}
			return probes;
		}

		// Of every value an image can store, because a check asks for hundreds of thousands.
		std::array<float, 256> ImpostorLinear() {
			std::array<float, 256> linear;
			for (size_t stored = 0; stored < linear.size(); ++stored) {
				const float value = float(stored) / 255.0f;
				linear[stored] =
					value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
			}
			return linear;
		}
		float ImpostorShown(float linear) {
			linear = std::clamp(linear, 0.0f, 1.0f);
			return linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
		}
	}

	// --- Shapes and measures --------------------------------------------------

	glm::vec4 ImpostorEye(const glm::mat4 &viewProjection) {
		// The point whose clip place is nowhere but in depth, which is what the
		// three rows without depth have in common.
		const glm::dmat4 rows = glm::transpose(glm::dmat4(viewProjection));
		const glm::dvec3 x(rows[0]), y(rows[1]), w(rows[3]);
		const glm::dvec3 at =
			-(rows[0].w * glm::cross(y, w) + rows[1].w * glm::cross(w, x) + rows[3].w * glm::cross(x, y));
		const double flat = glm::dot(x, glm::cross(y, w));
		const double length = glm::length(at);
		if (std::abs(flat) > length * 1e-9) return glm::vec4(at / flat, 1.0);
		const glm::dvec3 way = at / std::max(length, 1e-300);
		return glm::vec4(glm::dot(way, glm::dvec3(rows[2])) > 0.0 ? -way : way, 0.0);
	}

	ImpostorAxes ImpostorAxesAt(glm::vec2 place) {
		glm::vec2 square = place / float(IMPOSTOR_VIEWS - 1) * 2.0f - 1.0f;
		const float height = 1.0f - std::abs(square.x) - std::abs(square.y);
		// The corners fold under to the nadir.
		if (height < 0.0f)
			square = {
				(1.0f - std::abs(square.y)) * (square.x < 0.0f ? -1.0f : 1.0f),
				(1.0f - std::abs(square.x)) * (square.y < 0.0f ? -1.0f : 1.0f)
			};
		ImpostorAxes axes;
		axes.Direction = glm::normalize(glm::vec3(square.x, height, square.y));
		const glm::vec3 pole =
			std::abs(axes.Direction.y) > 0.999f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
		axes.Right = glm::normalize(glm::cross(pole, axes.Direction));
		axes.Up = glm::cross(axes.Direction, axes.Right);
		return axes;
	}

	glm::mat4 ImpostorClip(const ImpostorBox &box, const ImpostorAxes &axes) {
		glm::mat4 view(1.0f);
		for (int column = 0; column < 3; ++column)
			view[column] = {axes.Right[column], axes.Up[column], -0.5f * axes.Direction[column], 0.0f};
		view[3] = {0.0f, 0.0f, 0.5f, 1.0f};
		return glm::translate(glm::scale(view, 1.0f / box.Half), -box.Centre);
	}

	ImpostorMatch CompareImpostor(
		std::span<const uint8_t> mesh, std::span<const uint8_t> impostor, uint32_t width, uint32_t height
	) {
		constexpr uint32_t BLOCK = 4;
		static const std::array<float, 256> LINEAR = ImpostorLinear();
		size_t shared = 0, joined = 0, covered = 0, misplaced = 0;
		// What is between the leaves of a pixel counts here, which the outlines leave out.
		std::array<uint64_t, 2> area{};
		double difference = 0.0;
		float worst = 1.0f, worstShade = 0.0f;
		const std::array<std::span<const uint8_t>, 2> pictures{mesh, impostor};
		for (uint32_t view = 0; view + height <= width; view += height) {
			size_t sharedHere = 0, joinedHere = 0, coveredHere = 0, misplacedHere = 0;
			for (uint32_t block = 0; block < (height / BLOCK) * (height / BLOCK); ++block) {
				const uint32_t left = view + block % (height / BLOCK) * BLOCK;
				const uint32_t top = block / (height / BLOCK) * BLOCK;
				std::array<glm::vec3, 2> sum{};
				size_t solid = 0, drawn = 0;
				for (uint32_t pixel = 0; pixel < BLOCK * BLOCK; ++pixel) {
					const size_t at = (size_t(top + pixel / BLOCK) * width + left + pixel % BLOCK) * 4;
					const bool there = mesh[at + 3] >= IMPOSTOR_COVERED,
							   shown = impostor[at + 3] >= IMPOSTOR_COVERED;
					area[0] += mesh[at + 3], area[1] += impostor[at + 3];
					joinedHere += there || shown ? 1 : 0;
					solid += there ? 1 : 0, drawn += shown ? 1 : 0;
					if (!there || !shown) continue;
					++sharedHere;
					for (size_t side = 0; side < 2; ++side) {
						const uint8_t *const stored = &pictures[side][at];
						const float share = IMPOSTOR_GAIN * 255.0f / float(stored[3]);
						for (int channel = 0; channel < 3; ++channel)
							sum[side][channel] += ImpostorShown(LINEAR[stored[channel]] * share);
					}
				}
				coveredHere += solid;
				misplacedHere += solid > drawn ? solid - drawn : drawn - solid;
				const glm::vec3 apart = glm::abs(sum[0] - sum[1]);
				difference += (apart.x + apart.y + apart.z) / 3.0f;
			}
			if (joinedHere == 0) continue;
			worst = std::min(worst, float(double(sharedHere) / double(joinedHere)));
			worstShade =
				std::max(worstShade, float(double(misplacedHere) / double(std::max<size_t>(coveredHere, 1))));
			shared += sharedHere;
			joined += joinedHere;
			covered += coveredHere;
			misplaced += misplacedHere;
		}
		if (shared == 0) return {};
		return {
			float(double(shared) / double(joined)),
			worst,
			float(difference / double(shared)),
			float(double(misplaced) / double(covered)),
			worstShade,
			float(double(area[1]) / double(area[0]))
		};
	}

	float ImpostorThin(
		std::span<const uint8_t> mesh, std::span<const uint8_t> impostor, uint32_t width, uint32_t height
	) {
		std::array<std::vector<float>, 2> covered;
		float area = 0.0f;
		for (size_t at = 3; at < mesh.size(); at += 4) {
			covered[0].push_back(float(mesh[at]) / 255.0f);
			covered[1].push_back(float(impostor[at]) / 255.0f);
			area += covered[0].back();
		}
		uint32_t packed = 0;
		for (uint32_t level = 0; level < IMPOSTOR_THIN_LEVELS; ++level) {
			// Views are mixed at the first two levels, and one is read by itself at the others.
			float drawn = 0.0f, below = 0.0f;
			for (const float share : covered[level < 2 ? 1 : 0])
				if (share >= IMPOSTOR_EDGE) {
					++drawn;
				} else {
					below += share;
				}
			const float missing = area - drawn;
			// Less than that is chance, as in the edges of a solid thing.
			if (missing > area * IMPOSTOR_LEAST_MISSING)
				packed |=
					uint32_t(std::lround(missing / std::max(below, missing) * float(IMPOSTOR_THIN_MOST)))
					<< level * IMPOSTOR_THIN_BITS;
			// The next level as a mip has it.
			width /= 2, height /= 2, area /= 4.0f;
			for (std::vector<float> &picture : covered) {
				std::vector<float> half(size_t(width) * height);
				for (size_t at = 0; at < half.size(); ++at) {
					const size_t from = (at / width * width * 2 + at % width) * 2;
					half[at] = (picture[from] + picture[from + 1] + picture[from + width * 2] +
								picture[from + width * 2 + 1]) /
							   4.0f;
				}
				picture = std::move(half);
			}
		}
		return float(packed);
	}

	void CutImpostor(std::span<uint8_t> impostor, uint32_t width, float thin) {
		const float finest = float(uint32_t(thin) & IMPOSTOR_THIN_MOST) / float(IMPOSTOR_THIN_MOST);
		const auto fraction = [](float value) { return value - std::floor(value); };
		for (size_t pixel = 0; pixel < impostor.size() / 4; ++pixel) {
			uint8_t &alpha = impostor[pixel * 4 + 3];
			const float x = float(pixel % width) + 0.5f, y = float(pixel / width) + 0.5f;
			const float lot = fraction(52.9829189f * fraction(y * 0.06711056f + x * 0.00583715f));
			const float covered = float(alpha) / 255.0f;
			alpha = covered >= IMPOSTOR_EDGE || covered * finest > lot ? 255 : 0;
		}
	}

	uint32_t ImpostorViewsAFrame(uint64_t triangles, uint32_t left, uint64_t draws) {
		const uint64_t fit = std::min(
			IMPOSTOR_FRAME_TRIANGLES / std::max<uint64_t>(triangles, 1),
			IMPOSTOR_FRAME_DRAWS / std::max<uint64_t>(draws, 1)
		);
		return std::min(uint32_t(std::clamp<uint64_t>(fit, 1, IMPOSTOR_VIEWS)), left);
	}

	bool BlursImpostor(const TextureTable &textures, core::Name name, core::Name owner) {
		const TextureTable::StreamState stream = textures.StreamingState(name, owner);
		uint32_t width = 0, height = 0;
		if (!stream.Streamed || !textures.SizeOf(name, width, height, owner)) return false;
		const uint32_t side = std::max(width, height);
		return assets::MipExtent(side, stream.Resident) < std::min(side, IMPOSTOR_TILE * IMPOSTOR_SAMPLES);
	}

	void ImpostorColumn(SDL_GPURenderPass *pass, uint32_t column) {
		constexpr uint32_t WIDE = IMPOSTOR_TILE * IMPOSTOR_SAMPLES;
		const SDL_GPUViewport viewport{float(column * WIDE), 0.0f, float(WIDE), float(WIDE), 0.0f, 1.0f};
		const SDL_Rect scissor{int(column * WIDE), 0, int(WIDE), int(WIDE)};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
	}

	uint64_t ImpostorAtlasBytes(bool packed) {
		return packed
				   ? IMPOSTOR_PACKED_BYTES
				   : IMPOSTOR_FORMATS.size() * ImpostorBytes(IMPOSTOR_SIDE, IMPOSTOR_SIDE, IMPOSTOR_LEVELS);
	}

	// --- What is asked for ----------------------------------------------------

	void ImpostorLibrary::Begin(SDL_GPUDevice *device, uint64_t frame) {
		Frame = frame;
		Ledger.Begin(frame);
		Collect(device);
	}

	const ImpostorAtlas *ImpostorLibrary::Find(uint64_t key, const MeshEntry &mesh) {
		return Ledger.Find(key, mesh.Revision);
	}

	const ImpostorAtlas *ImpostorLibrary::FindShade(uint64_t key, const MeshEntry &mesh) {
		return Ledger.FindShade(key, mesh.Revision);
	}

	uint64_t ImpostorLibrary::Bytes() const {
		return (Ledger.Held() + (Spare.Colour != nullptr ? 1 : 0)) * ImpostorAtlasBytes(Packs());
	}

	uint64_t ImpostorLibrary::WorkBytes() const {
		if (RowDepth == nullptr) return 0;
		constexpr uint32_t WIDE = IMPOSTOR_SIDE * IMPOSTOR_SAMPLES, HIGH = IMPOSTOR_TILE * IMPOSTOR_SAMPLES;
		return 3 * ImpostorBytes(WIDE, HIGH, IMPOSTOR_ROW_LEVELS) + ImpostorBytes(WIDE, HIGH, 1) +
			   6 * ImpostorBytes(IMPOSTOR_SIDE, IMPOSTOR_TILE, 1) +
			   (Blocks != nullptr ? IMPOSTOR_ROW_BYTES + 2 * uint64_t(IMPOSTOR_PACKED_BYTES) : 0);
	}

	void ImpostorLibrary::Bind(SDL_GPURenderPass *pass, const ImpostorAtlas &atlas) const {
		const std::array<SDL_GPUTextureSamplerBinding, 3> images{
			{{atlas.Colour, Clamp}, {atlas.Surface, Clamp}, {atlas.Traits, Clamp}}
		};
		SDL_BindGPUFragmentSamplers(pass, 0, images.data(), Uint32(images.size()));
	}

	// --- Resources ------------------------------------------------------------

	bool ImpostorLibrary::Load(RendererAccess::Impl &state) {
		if (Tried) return Arriving.has_value() || CheckPipeline != nullptr;
		Tried = true;
		SDL_GPUSamplerCreateInfo sampler{};
		sampler.min_filter = sampler.mag_filter = SDL_GPU_FILTER_LINEAR;
		sampler.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
		sampler.address_mode_u = sampler.address_mode_v = sampler.address_mode_w =
			SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
		sampler.max_lod = float(IMPOSTOR_LEVELS);
		Clamp = SDL_CreateGPUSampler(state.Device, &sampler);

		if (Clamp == nullptr) {
			ENGINE_WARN("impostors: far meshes keep their coarsest level: {}", SDL_GetError());
			return false;
		}
		const bool packs = std::ranges::all_of(IMPOSTOR_PACKED_FORMATS, [&](SDL_GPUTextureFormat format) {
			return SDL_GPUTextureSupportsFormat(
				state.Device, format, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_SAMPLER
			);
		});
		// A driver that has not seen them takes seconds for them, so no frame waits.
		Arriving = Comparisons.Start("impostor pipelines", [&state, packs] {
			Pipelines made;
			SDL_GPUShader *const vertex =
				state.LoadShader("impostor-check.vert", SDL_GPU_SHADERSTAGE_VERTEX, 0, 2);
			SDL_GPUShader *const fragment =
				state.LoadShader("impostor-check.frag", SDL_GPU_SHADERSTAGE_FRAGMENT, 3, 0);
			if (vertex != nullptr && fragment != nullptr) {
				SDL_GPUColorTargetDescription colour{};
				colour.format = IMPOSTOR_FORMATS[0];
				SDL_GPUGraphicsPipelineCreateInfo info{};
				info.vertex_shader = vertex;
				info.fragment_shader = fragment;
				info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
				info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
				info.target_info.color_target_descriptions = &colour;
				info.target_info.num_color_targets = 1;
				made.Check = SDL_CreateGPUGraphicsPipeline(state.Device, &info);
			}
			if (made.Check == nullptr)
				ENGINE_WARN("impostors: far meshes keep their coarsest level: {}", SDL_GetError());
			for (SDL_GPUShader *const shader : {vertex, fragment})
				if (shader != nullptr) SDL_ReleaseGPUShader(state.Device, shader);
			if (packs && made.Check != nullptr)
				made.Pack =
					state.MakeComputePipeline({"impostor-pack.comp", 3, 0, 0, 1, IMPOSTOR_PACK_GROUP, 1});
			return made;
		});
		return true;
	}

	bool ImpostorLibrary::PipelinesThere() {
		if (!Arriving) return true;
		Comparisons.Poll();
		if (!Arriving->Ready()) return false;
		const parallel::Arrival<Pipelines> arrived = *std::exchange(Arriving, std::nullopt);
		if (!arrived.Failed()) {
			const Pipelines made = arrived.Take();
			CheckPipeline = made.Check;
			PackPipeline = made.Pack;
		}
		Offer();
		return CheckPipeline != nullptr;
	}

	void ImpostorLibrary::Offer() {
		Ledger.Offer(std::min(Most, size_t(IMPOSTOR_BUDGET / ImpostorAtlasBytes(Packs()))));
	}

	bool ImpostorLibrary::LoadWork(RendererAccess::Impl &state) {
		if (RowDepth != nullptr) return true;
		constexpr uint32_t WIDE = IMPOSTOR_SIDE * IMPOSTOR_SAMPLES, HIGH = IMPOSTOR_TILE * IMPOSTOR_SAMPLES;
		bool made = true;
		for (size_t image = 0; image < RowImages.size(); ++image) {
			RowImages[image] = ImpostorImage(
				state.Device, IMPOSTOR_FORMATS[image], IMPOSTOR_DRAWN, WIDE, HIGH, IMPOSTOR_ROW_LEVELS
			);
			made = made && RowImages[image] != nullptr;
		}
		for (SDL_GPUTexture **picture : {&MeshPicture, &ImpostorPicture, &CoarsePicture}) {
			*picture = ImpostorImage(
				state.Device, IMPOSTOR_FORMATS[0], IMPOSTOR_DRAWN, IMPOSTOR_SIDE, IMPOSTOR_TILE, 1
			);
			made = made && *picture != nullptr;
		}
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = 3 * IMPOSTOR_SIDE * IMPOSTOR_TILE * 4;
		Readback = gpu::CreateTransferBuffer(state.Device, &info);
		if (Packs()) {
			const SDL_GPUBufferCreateInfo blocks{
				SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE, IMPOSTOR_ROW_BYTES, 0
			};
			Blocks = gpu::CreateBuffer(state.Device, &blocks);
			info.size = IMPOSTOR_PACKED_BYTES;
			BlocksDown = gpu::CreateTransferBuffer(state.Device, &info);
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			BlocksUp = gpu::CreateTransferBuffer(state.Device, &info);
			made = made && Blocks != nullptr && BlocksDown != nullptr && BlocksUp != nullptr;
		}
		RowDepth = ImpostorImage(
			state.Device, state.DepthFormat, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, WIDE, HIGH, 1
		);
		if (made && Readback != nullptr && RowDepth != nullptr) return true;
		ENGINE_WARN("impostors: no room to bake in: {}", SDL_GetError());
		ReleaseWork(state.Device);
		return false;
	}

	void ImpostorLibrary::ReleaseWork(SDL_GPUDevice *device) {
		for (SDL_GPUTexture *&image : RowImages)
			DropImage(device, image);
		DropImage(device, RowDepth);
		DropImage(device, MeshPicture);
		DropImage(device, ImpostorPicture);
		DropImage(device, CoarsePicture);
		for (SDL_GPUFence **const fence : {&Fence, &CheckFence})
			if (*fence != nullptr) SDL_ReleaseGPUFence(device, std::exchange(*fence, nullptr));
		for (SDL_GPUTransferBuffer **const buffer : {&Readback, &BlocksDown, &BlocksUp})
			if (*buffer != nullptr) gpu::ReleaseTransferBuffer(device, std::exchange(*buffer, nullptr));
		if (Blocks != nullptr) gpu::ReleaseBuffer(device, std::exchange(Blocks, nullptr));
	}

	void ImpostorLibrary::DropAtlas(SDL_GPUDevice *device, ImpostorAtlas &atlas) {
		for (SDL_GPUTexture **image : {&atlas.Colour, &atlas.Surface, &atlas.Traits})
			DropImage(device, *image);
	}

	void ImpostorLibrary::Collect(SDL_GPUDevice *device) {
		for (ImpostorAtlas &atlas : Ledger.TakeDropped()) {
			// Without the working images no bake is near.
			if (RowDepth != nullptr) std::swap(Spare, atlas);
			DropAtlas(device, atlas);
		}
	}

	// --- Baking ---------------------------------------------------------------

	bool ImpostorLibrary::DrawRow(
		SDL_GPUCommandBuffer *command,
		const ImpostorSubject &subject,
		const ImpostorSubject::Drawer &draw,
		const ImpostorBox &box,
		std::span<const ImpostorAxes> axes
	) {
		const uint64_t triangles = subject.Mesh->Whole.IndexCount / 3;
		const uint32_t views =
			ImpostorViewsAFrame(triangles, uint32_t(axes.size()) - Column, subject.Mesh->Runs.size());
		std::array<SDL_GPUColorTargetInfo, 3> targets{};
		for (size_t image = 0; image < targets.size(); ++image) {
			targets[image].texture = RowImages[image];
			targets[image].load_op = Column == 0 ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
			targets[image].store_op = SDL_GPU_STOREOP_STORE;
		}
		SDL_GPUDepthStencilTargetInfo depth{};
		depth.texture = RowDepth;
		depth.clear_depth = OwnDepth::EMPTY;
		depth.load_op = SDL_GPU_LOADOP_CLEAR;
		depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
		depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_GPURenderPass *const pass =
			SDL_BeginGPURenderPass(command, targets.data(), Uint32(targets.size()), &depth);
		if (pass == nullptr) return false;
		const bool drawn = draw(command, pass, box, axes.subspan(Column, views), Column);
		SDL_EndGPURenderPass(pass);
		if (!drawn) return false;
		Drawn += triangles * views;
		Column += views;
		if (Column < axes.size()) return true;
		for (SDL_GPUTexture *const image : RowImages)
			SDL_GenerateMipmapsForGPUTexture(command, image);
		return true;
	}

	bool ImpostorLibrary::Bake(
		RendererAccess::Impl &state,
		SDL_GPUCommandBuffer *command,
		const ImpostorSubject &subject,
		ImpostorLedger::Entry &entry
	) {
		ImpostorAtlas &atlas = entry.Atlas;
		if (atlas.Colour == nullptr) {
			ImpostorAtlas images = std::exchange(Spare, {});
			const std::array<SDL_GPUTexture **, 3> made{&images.Colour, &images.Surface, &images.Traits};
			const bool given = images.Colour != nullptr;
			for (size_t image = 0; image < made.size() && !given; ++image)
				*made[image] = ImpostorImage(
					state.Device,
					Packs() ? IMPOSTOR_PACKED_FORMATS[image] : IMPOSTOR_FORMATS[image],
					SDL_GPU_TEXTUREUSAGE_SAMPLER,
					IMPOSTOR_SIDE,
					IMPOSTOR_SIDE,
					IMPOSTOR_LEVELS
				);
			if (images.Colour == nullptr || images.Surface == nullptr || images.Traits == nullptr) {
				ENGINE_WARN("impostors: no room for an atlas: {}", SDL_GetError());
				DropAtlas(state.Device, images);
				return false;
			}
			atlas.Colour = images.Colour;
			atlas.Surface = images.Surface;
			atlas.Traits = images.Traits;
			// A frame that asks the device for memory draws nothing yet.
			if (!given) return true;
		}
		std::array<ImpostorAxes, IMPOSTOR_VIEWS> axes;
		for (uint32_t column = 0; column < IMPOSTOR_VIEWS; ++column)
			axes[column] = ImpostorAxesAt({float(column), float(Row)});
		if (!DrawRow(command, subject, subject.Draw, atlas.Box, axes)) return false;
		if (Column < IMPOSTOR_VIEWS) return true;
		Column = 0;
		if (Packs()) {
			if (!Pack(command)) return false;
			++Row;
			return true;
		}
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		atlas.Revision = Frame;
		const std::array<SDL_GPUTexture *, 3> into{atlas.Colour, atlas.Surface, atlas.Traits};
		for (size_t image = 0; image < into.size(); ++image)
			for (uint32_t level = 0; level < IMPOSTOR_LEVELS; ++level) {
				SDL_GPUTextureLocation from{}, to{};
				from.texture = RowImages[image];
				from.mip_level = IMPOSTOR_SHRUNK + level;
				to.texture = into[image];
				to.mip_level = level;
				to.y = Row * (IMPOSTOR_TILE >> level);
				SDL_CopyGPUTextureToTexture(
					copy, &from, &to, IMPOSTOR_SIDE >> level, IMPOSTOR_TILE >> level, 1, false
				);
			}
		SDL_EndGPUCopyPass(copy);
		if (++Row == IMPOSTOR_VIEWS) Finish(entry);
		return true;
	}

	bool ImpostorLibrary::Fetch(SDL_GPUCommandBuffer *command, uint32_t row) {
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		const SDL_GPUBufferRegion from{Blocks, 0, IMPOSTOR_ROW_BYTES};
		const SDL_GPUTransferBufferLocation to{BlocksDown, row * IMPOSTOR_ROW_BYTES};
		gpu::DownloadBuffer(copy, &from, &to, "impostor blocks");
		SDL_EndGPUCopyPass(copy);
		return true;
	}

	bool ImpostorLibrary::Pack(SDL_GPUCommandBuffer *command) {
		if (Row > 0 && !Fetch(command, Row - 1)) return false;
		const SDL_GPUStorageBufferReadWriteBinding into{Blocks, false, 0, 0, 0};
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, &into, 1);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, PackPipeline);
		std::array<SDL_GPUTextureSamplerBinding, 3> rows;
		for (size_t image = 0; image < rows.size(); ++image)
			rows[image] = {RowImages[image], Clamp};
		SDL_BindGPUComputeSamplers(pass, 0, rows.data(), Uint32(rows.size()));
		// `Pack` of `impostor-pack.comp`.
		const std::array<uint32_t, 4> row{IMPOSTOR_SHRUNK, IMPOSTOR_LEVELS, IMPOSTOR_ROW_BLOCKS};
		SDL_PushGPUComputeUniformData(command, 0, row.data(), sizeof(row));
		SDL_DispatchGPUCompute(pass, IMPOSTOR_ROW_BLOCKS / IMPOSTOR_PACK_GROUP, Uint32(rows.size()), 1);
		SDL_EndGPUComputePass(pass);
		return true;
	}

	void ImpostorLibrary::Carry(
		RendererAccess::Impl &state, SDL_GPUCommandBuffer *command, ImpostorLedger::Entry &entry
	) {
		if (Fence == nullptr) {
			// All rows were submitted with earlier frames, and only the last is still to fetch.
			SDL_GPUCommandBuffer *const own = SDL_AcquireGPUCommandBuffer(state.Device);
			if (own == nullptr) return;
			SubmissionRange timing(state.Device, own, "gpu impostor readback");
			if (!Fetch(own, IMPOSTOR_VIEWS - 1)) {
				SDL_CancelGPUCommandBuffer(own);
				return;
			}
			timing.End();
			Fence = SDL_SubmitGPUCommandBufferAndAcquireFence(own);
			if (Fence == nullptr) Abandon();
			return;
		}
		if (!SDL_QueryGPUFence(state.Device, Fence)) return;
		SDL_ReleaseGPUFence(state.Device, std::exchange(Fence, nullptr));
		const void *const from = SDL_MapGPUTransferBuffer(state.Device, BlocksDown, false);
		void *const to = from == nullptr ? nullptr : SDL_MapGPUTransferBuffer(state.Device, BlocksUp, true);
		if (to != nullptr) {
			GatherRows(static_cast<const std::byte *>(from), static_cast<std::byte *>(to));
			SDL_UnmapGPUTransferBuffer(state.Device, BlocksUp);
		}
		if (from != nullptr) SDL_UnmapGPUTransferBuffer(state.Device, BlocksDown);
		SDL_GPUCopyPass *const copy = to == nullptr ? nullptr : SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) {
			Abandon();
			return;
		}
		uint32_t offset = 0;
		for (SDL_GPUTexture *const image : {entry.Atlas.Colour, entry.Atlas.Surface, entry.Atlas.Traits})
			for (uint32_t level = 0; level < IMPOSTOR_LEVELS; ++level) {
				const uint32_t side = IMPOSTOR_SIDE >> level;
				const uint32_t bytes = side * side / (IMPOSTOR_BLOCK * IMPOSTOR_BLOCK) * IMPOSTOR_BLOCK_BYTES;
				SDL_GPUTextureTransferInfo blocks{};
				blocks.transfer_buffer = BlocksUp;
				blocks.offset = offset;
				SDL_GPUTextureRegion region{};
				region.texture = image;
				region.mip_level = level;
				region.w = region.h = side;
				region.d = 1;
				gpu::UploadTexture(copy, &blocks, &region, false, bytes, "impostor blocks");
				offset += bytes;
			}
		SDL_EndGPUCopyPass(copy);
		Recorded = GpuCommandIdentity(command);
		entry.Atlas.Revision = Frame;
		Finish(entry);
	}

	void ImpostorLibrary::Finish(ImpostorLedger::Entry &entry) {
		entry.State = ImpostorLedger::Stage::Checking;
		// What is known already is not compared again.
		Checked = entry.Judged;
		Count(RenderCounter::ImpostorBakes, 1);
		++Baked;
	}

	bool ImpostorLibrary::Check(
		SDL_GPUCommandBuffer *command, const ImpostorSubject &subject, const ImpostorAtlas &atlas
	) {
		static const std::array<ImpostorAxes, IMPOSTOR_VIEWS> PROBES = ImpostorProbes();
		// The row of the mesh, then the row of the coarser one.
		const bool coarse = Row > IMPOSTOR_VIEWS;
		if (coarse && !subject.DrawCoarse) {
			// It went away meanwhile.
			Checked = true;
			return true;
		}
		if (!DrawRow(command, subject, coarse ? subject.DrawCoarse : subject.Draw, atlas.Box, PROBES))
			return false;
		if (Column < IMPOSTOR_VIEWS) return true;
		Column = 0;
		++Row;
		Beside = coarse;
		Checked = coarse || !subject.DrawCoarse;
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) return false;
		SDL_GPUTextureLocation from{}, to{};
		from.texture = RowImages[0];
		from.mip_level = IMPOSTOR_SHRUNK;
		to.texture = coarse ? CoarsePicture : MeshPicture;
		SDL_CopyGPUTextureToTexture(copy, &from, &to, IMPOSTOR_SIDE, IMPOSTOR_TILE, 1, false);
		SDL_EndGPUCopyPass(copy);
		if (coarse) return true;

		SDL_GPUColorTargetInfo target{};
		target.texture = ImpostorPicture;
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		if (pass == nullptr) return false;
		SDL_BindGPUGraphicsPipeline(pass, CheckPipeline);
		Bind(pass, atlas);
		ImpostorCheckUniforms uniforms;
		for (size_t probe = 0; probe < PROBES.size(); ++probe)
			uniforms.Eyes[probe] = glm::vec4(PROBES[probe].Direction, 0.0f);
		SDL_PushGPUVertexUniformData(command, 0, &uniforms, sizeof(uniforms));
		const ImpostorLookUniforms look;
		SDL_PushGPUVertexUniformData(command, 1, &look, sizeof(look));
		SDL_DrawGPUPrimitives(pass, 6, IMPOSTOR_VIEWS, 0, 0);
		SDL_EndGPURenderPass(pass);
		return true;
	}

	bool ImpostorLibrary::Recall(RendererAccess::Impl &state) {
		constexpr uint32_t PICTURE = IMPOSTOR_SIDE * IMPOSTOR_TILE * 4;
		// The check was submitted with an earlier frame, so a command of its own reads what
		// that one drew.
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state.Device);
		if (command == nullptr) return false;
		SubmissionRange timing(state.Device, command, "gpu impostor check readback");
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		if (copy == nullptr) {
			SDL_CancelGPUCommandBuffer(command);
			return false;
		}
		const std::array pictures{MeshPicture, ImpostorPicture, CoarsePicture};
		for (uint32_t at = 0; at < (Beside ? 3u : 2u); ++at) {
			SDL_GPUTextureRegion region{};
			region.texture = pictures[at];
			region.w = IMPOSTOR_SIDE;
			region.h = IMPOSTOR_TILE;
			region.d = 1;
			SDL_GPUTextureTransferInfo into{};
			into.transfer_buffer = Readback;
			into.offset = at * PICTURE;
			gpu::DownloadTexture(copy, &region, &into, PICTURE, "impostor check");
		}
		SDL_EndGPUCopyPass(copy);
		timing.End();
		CheckFence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		ReadBeside = Beside;
		return CheckFence != nullptr;
	}

	void ImpostorLibrary::Settle(RendererAccess::Impl &state) {
		constexpr uint32_t PICTURE = IMPOSTOR_SIDE * IMPOSTOR_TILE * 4;
		if (Comparing) {
			Comparisons.Poll();
			if (!Comparing->Ready()) return;
			const parallel::Arrival<Verdict> compared = *std::exchange(Comparing, std::nullopt);
			if (compared.Failed()) {
				Ledger.Forget();
				return;
			}
			const auto [match, coarse] = compared.Take();
			const ImpostorLedger::Entry *const entry = Ledger.Judging();
			Ledger.Answer(match, coarse);
			if (entry == nullptr) return;
			ENGINE_DEBUG(
				"impostors: {} a mesh: outline {:.3f}, worst {:.3f}, colour {:.4f}, shade {:.3f}, worst "
				"{:.3f}, "
				"cover {:.3f}; its coarser mesh: outline {:.3f}, worst {:.3f}, colour {:.4f}, shade {:.3f}, "
				"cover {:.3f}",
				entry->Shown ? "accepted" : (entry->Shades ? "only shades with" : "refused"),
				match.Outline,
				match.Worst,
				match.Colour,
				match.Shade,
				match.WorstShade,
				match.Cover,
				coarse.Outline,
				coarse.Worst,
				coarse.Colour,
				coarse.Shade,
				coarse.Cover
			);
			return;
		}
		if (CheckFence == nullptr || !SDL_QueryGPUFence(state.Device, CheckFence)) return;
		SDL_ReleaseGPUFence(state.Device, std::exchange(CheckFence, nullptr));
		const auto *const bytes =
			static_cast<const uint8_t *>(SDL_MapGPUTransferBuffer(state.Device, Readback, false));
		if (bytes == nullptr) {
			Ledger.Forget();
			return;
		}
		std::vector<uint8_t> pictures(bytes, bytes + (ReadBeside ? 3 : 2) * size_t(PICTURE));
		SDL_UnmapGPUTransferBuffer(state.Device, Readback);
		Comparing =
			Comparisons.Start("compare impostor", [pictures = std::move(pictures)]() mutable -> Verdict {
				const std::span<uint8_t> all(pictures), impostor = all.subspan(PICTURE, PICTURE);
				const float thin = ImpostorThin(all.first(PICTURE), impostor, IMPOSTOR_SIDE, IMPOSTOR_TILE);
				CutImpostor(impostor, IMPOSTOR_SIDE, thin);
				Verdict verdict;
				for (size_t other = 1; other < all.size() / PICTURE; ++other)
					verdict[other - 1] = CompareImpostor(
						all.first(PICTURE),
						all.subspan(other * PICTURE, PICTURE),
						IMPOSTOR_SIDE,
						IMPOSTOR_TILE
					);
				verdict[0].Thin = thin;
				return verdict;
			});
	}

	void ImpostorLibrary::Rewind() {
		Row = Column = 0;
		Beside = Checked = false;
	}

	void ImpostorLibrary::Abandon() {
		Ledger.Abandon();
		Rewind();
	}

	void ImpostorLibrary::Submitted(const void *command, bool reached) {
		if (Recorded == nullptr || (command != nullptr && command != Recorded)) return;
		Recorded = nullptr;
		// What was drawn never arrived, so it is drawn again from the first row.
		if (!reached) Abandon();
	}

	void ImpostorLibrary::Time() {
		const uint64_t now = SDL_GetTicksNS();
		// Only frames in a row say how long one lasts.
		if (TimedFrame + 1 == Frame) Pace.Note(double(now - TimedAt));
		TimedAt = now;
		TimedFrame = Frame;
	}

	bool ImpostorLibrary::MayGoOn(const ImpostorSubject &subject, uint32_t rows) const {
		const uint64_t triangles = subject.Mesh->Whole.IndexCount / 3, draws = subject.Mesh->Runs.size();
		return Column == 0 && rows < Pace.Rows() &&
			   Drawn + triangles * IMPOSTOR_VIEWS <= IMPOSTOR_FRAME_TRIANGLES &&
			   (rows + 1) * IMPOSTOR_VIEWS * std::max<uint64_t>(draws, 1) <= IMPOSTOR_PACED_DRAWS;
	}

	void ImpostorLibrary::Step(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		if (Worked == Frame) return;
		ENGINE_PROFILE_CAT("bake impostors", core::ProfileCategory::Render);
		// One that waits while the camera rests found all places taken.
		core::Metrics::SetGauge("render.impostors.shown", double(Ledger.Showing()));
		core::Metrics::SetGauge("render.impostors.waiting", double(Ledger.Without()));
		core::Metrics::SetGauge("render.impostors.held", double(Ledger.Held()));
		Ledger.Read(state.Meshes);
		if (Ledger.Judging() != nullptr) {
			MadeAt = Frame;
			Settle(state);
		}
		// A drawn atlas and a drawn check are finished whether their mesh is still in view or
		// not.
		if (ImpostorLedger::Entry *const making = Ledger.Making(); making != nullptr) {
			const bool checking = making->State == ImpostorLedger::Stage::Checking;
			if (checking && Checked) {
				MadeAt = Frame;
				if (Recorded != nullptr) return;
				if (making->Judged) {
					Ledger.Answer();
				} else {
					// The one before it has the pictures until it is compared.
					if (Ledger.Judging() != nullptr) return;
					if (Recall(state))
						Ledger.Judge();
					else
						Ledger.Abandon();
				}
				Rewind();
			} else if (!checking && Packs() && Row == IMPOSTOR_VIEWS) {
				Worked = MadeAt = Frame;
				Time();
				if (Recorded == nullptr) Carry(state, command, *making);
				// The atlas is there for whatever comes after it in the command, so its check
				// is drawn in the same frame.
				if (making->State != ImpostorLedger::Stage::Checking || Checked) return;
			}
		}
		if (Ledger.Sift() && !Load(state)) {
			Ledger.Stick();
			return;
		}
		if (!PipelinesThere()) return;
		const ImpostorLedger::Turn turn = Ledger.Next();
		Collect(state.Device);
		if (turn.Subject == nullptr) {
			if (RowDepth != nullptr && Frame > MadeAt + IMPOSTOR_WORK_FRAMES) {
				Abandon();
				ReleaseWork(state.Device);
				DropAtlas(state.Device, Spare);
			}
			return;
		}
		if (turn.Fresh) Rewind();
		const bool whole = turn.Of->State == ImpostorLedger::Stage::Checking;
		if (whole && Ledger.Judging() != nullptr) return;
		if (Worked != Frame) Time();
		Worked = MadeAt = Frame;
		if (RowDepth == nullptr) {
			// A frame that asks the device for this much memory draws nothing yet.
			if (LoadWork(state)) return;
			Abandon();
			Ledger.Stick();
			return;
		}
		ENGINE_DELTA("render.impostors.atlas.draw");
		Recorded = GpuCommandIdentity(command);
		Drawn = 0;
		bool done = true;
		uint32_t rows = 0;
		do {
			const uint32_t row = Row;
			done = whole ? Check(command, *turn.Subject, turn.Of->Atlas)
						 : Bake(state, command, *turn.Subject, *turn.Of);
			// Memory was asked for, or a row is not done.
			if (!done || Row == row) break;
			++rows;
		} while ((whole ? !Checked : Row < IMPOSTOR_VIEWS) && MayGoOn(*turn.Subject, rows));
		if (done) return;
		Ledger.Fail();
		Rewind();
	}

	void ImpostorLibrary::Release(SDL_GPUDevice *device) {
		Ledger.Clear();
		Collect(device);
		DropAtlas(device, Spare);
		Rewind();
		Comparing.reset();
		Recorded = nullptr;
		ReleaseWork(device);
		if (Arriving) {
			Comparisons.Join();
			(void)PipelinesThere();
		}
		if (CheckPipeline != nullptr)
			SDL_ReleaseGPUGraphicsPipeline(device, std::exchange(CheckPipeline, nullptr));
		if (PackPipeline != nullptr)
			SDL_ReleaseGPUComputePipeline(device, std::exchange(PackPipeline, nullptr));
		if (Clamp != nullptr) SDL_ReleaseGPUSampler(device, std::exchange(Clamp, nullptr));
		Tried = false;
	}

	void ReleaseImpostors(RendererAccess::Impl &state) {
		if (state.Impostors == nullptr) return;
		state.Impostors->Release(state.Device);
		state.Impostors.reset();
	}

	uint64_t ImpostorWorkSignature(const RendererAccess::Impl &state) {
		return state.Impostors == nullptr ? 0 : state.Impostors->WorkSignature();
	}
}
