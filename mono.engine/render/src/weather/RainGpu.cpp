// See `RainGpu.hpp`.

#include "weather/RainGpu.hpp"

#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace engine::render {
	namespace {
		// A fully exposed surface with no `SurfaceWetness` of its own: a plain
		// dielectric that dries in two minutes, and level ground that drinks
		// its film into standing water slowly and keeps it for fifteen.
		constexpr scene::WetnessInputs EXPOSED_SURFACE{
			.Exposure = 1.0f,
			.Rate = 0.0f,
			.Absorb = 0.05f,
			.Bead = 0.0f,
			.DryTime = 120.0f,
			.SoakTime = 900.0f
		};
		// A frame longer than this is a pause, not rain falling.
		constexpr double LONGEST_STEP_SECONDS = 0.25;
	}

	RainResources::~RainResources() {
		Making.reset();
		if (Device == nullptr) return;
		for (auto &[key, world] : Worlds)
			if (world.Depth != nullptr) gpu::ReleaseTexture(Device, world.Depth);
		for (auto &[key, entry] : Wetness)
			Release(entry);
		for (auto &[size, texture] : Scratch)
			if (texture != nullptr) gpu::ReleaseTexture(Device, texture);
		if (Unwrap != nullptr) SDL_ReleaseGPUGraphicsPipeline(Device, Unwrap);
		if (Splashes != nullptr) gpu::ReleaseBuffer(Device, Splashes);
		if (Cells != nullptr) gpu::ReleaseBuffer(Device, Cells);
		if (Update != nullptr) SDL_ReleaseGPUComputePipeline(Device, Update);
		if (Resolve != nullptr) SDL_ReleaseGPUComputePipeline(Device, Resolve);
		if (Reduce != nullptr) SDL_ReleaseGPUComputePipeline(Device, Reduce);
	}

	const WetnessEntry *RainResources::Find(core::Name owner, uint64_t part) const {
		if (Wetness.empty() || part == 0) return nullptr;
		const auto found = Wetness.find(WetnessKey{owner.Id(), part});
		return found == Wetness.end() ? nullptr : &found->second;
	}

	SDL_GPUBuffer *RainResources::EnsureSplashes(SDL_GPUCommandBuffer *command) {
		if (Splashes != nullptr || Device == nullptr || command == nullptr) return Splashes;
		// A count row, then two rows a splash; all zero is an empty ring.
		const uint32_t bytes = 16u + RAIN_SPLASH_CAPACITY * 32u;
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
					 SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		info.size = bytes;
		SDL_GPUBuffer *made = gpu::CreateBuffer(Device, &info);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = bytes;
		SDL_GPUTransferBuffer *zeros = gpu::CreateTransferBuffer(Device, &transferInfo);
		void *mapped = zeros != nullptr ? SDL_MapGPUTransferBuffer(Device, zeros, false) : nullptr;
		if (made == nullptr || mapped == nullptr) {
			if (made != nullptr) gpu::ReleaseBuffer(Device, made);
			if (zeros != nullptr) gpu::ReleaseTransferBuffer(Device, zeros);
			return nullptr;
		}
		std::memset(mapped, 0, bytes);
		SDL_UnmapGPUTransferBuffer(Device, zeros);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUTransferBufferLocation source{zeros, 0};
		const SDL_GPUBufferRegion destination{made, 0, bytes};
		gpu::UploadBuffer(copy, &source, &destination, false, "rain zero fill");
		SDL_EndGPUCopyPass(copy);
		gpu::ReleaseTransferBuffer(Device, zeros);
		Splashes = made;
		return Splashes;
	}

	TargetPipeline MakeSplashPipeline(
		TargetPipelines &pipelines, SDL_GPUShader *vertex, SDL_GPUShader *fragment, TargetFormats formats
	) {
		if (vertex == nullptr || fragment == nullptr) return {};
		SDL_GPUColorTargetDescription colour{};
		colour.blend_state.enable_blend = true;
		colour.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
		colour.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
		colour.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		colour.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		colour.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
		colour.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
		SDL_GPUGraphicsPipelineCreateInfo info{};
		info.vertex_shader = vertex;
		info.fragment_shader = fragment;
		info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
		info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
		info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
		info.depth_stencil_state.enable_depth_test = true;
		info.depth_stencil_state.enable_depth_write = false;
		info.depth_stencil_state.compare_op = SceneDepth::NEARER;
		info.target_info.color_target_descriptions = &colour;
		info.target_info.num_color_targets = 1;
		info.target_info.has_depth_stencil_target = true;
		return pipelines.Create(info, formats);
	}

	void RainResources::Release(WetnessEntry &entry) {
		if (Device != nullptr) {
			if (entry.State != nullptr) gpu::ReleaseTexture(Device, entry.State);
			if (entry.DropRows != nullptr) gpu::ReleaseBuffer(Device, entry.DropRows);
			if (entry.DropBins != nullptr) gpu::ReleaseBuffer(Device, entry.DropBins);
			if (entry.Download != nullptr) gpu::ReleaseTransferBuffer(Device, entry.Download);
			if (entry.Fence != nullptr) SDL_ReleaseGPUFence(Device, entry.Fence);
		}
		Bytes -= std::min(Bytes, entry.Bytes);
		entry.State = nullptr;
		entry.DropRows = entry.DropBins = nullptr;
		entry.Download = nullptr;
		entry.DownloadBytes = 0;
		entry.Fence = nullptr;
		entry.Bytes = 0;
		entry.Layers = 0;
		entry.DropRowBytes = entry.DropBinBytes = 0;
		entry.Uploaded = UINT64_MAX;
		entry.Reset = true;
		entry.Dry = false;
	}

	RainMapPlacement
	PlaceRainMap(core::Vector3 eye, core::Vector3 direction, float extent, uint32_t resolution) {
		RainMapPlacement placement;
		const float length = direction.Magnitude();
		const core::Vector3 forward = length > 1e-6f ? direction / length : core::Vector3{0.0f, -1.0f, 0.0f};
		const core::Vector3 reference =
			std::abs(forward.Z) < 0.99f ? core::Vector3{0.0f, 0.0f, 1.0f} : core::Vector3{1.0f, 0.0f, 0.0f};
		const core::Vector3 right = forward.Cross(reference).Unit();
		const core::Vector3 up = right.Cross(forward);
		const float texel = extent / static_cast<float>(std::max(resolution, 1u));
		const float across = std::round(eye.Dot(right) / texel) * texel;
		const float along = std::round(eye.Dot(up) / texel) * texel;
		const float depth = eye.Dot(forward);
		placement.Centre = right * across + up * along + forward * depth;
		const float half = extent * 0.5f;
		// Depth runs `extent` up the rain and `extent` down it from the eye.
		const float near = depth - extent;
		placement.DepthUnitsPerMetre = 1.0f / (2.0f * extent);
		placement.Rows[0] = {right.X / half, right.Y / half, right.Z / half, -across / half};
		placement.Rows[1] = {up.X / half, up.Y / half, up.Z / half, -along / half};
		placement.Rows[2] = {
			forward.X * placement.DepthUnitsPerMetre,
			forward.Y * placement.DepthUnitsPerMetre,
			forward.Z * placement.DepthUnitsPerMetre,
			-near * placement.DepthUnitsPerMetre
		};
		glm::mat4 matrix(1.0f);
		for (int row = 0; row < 3; ++row)
			for (int column = 0; column < 4; ++column)
				matrix[column][row] = placement.Rows[size_t(row)][column];
		placement.ViewProjection = matrix;
		return placement;
	}

	void StepExposedSurface(RainWorld &world, float rate, double seconds, uint64_t frame) {
		if (world.SteppedFrame == frame && world.SteppedSeconds >= 0.0) return;
		const double elapsed = world.SteppedSeconds < 0.0 ? 0.0 : seconds - world.SteppedSeconds;
		scene::WetnessInputs inputs = EXPOSED_SURFACE;
		inputs.Rate = std::max(rate, 0.0f);
		world.Exposed = scene::StepWetness(
			world.Exposed, inputs, static_cast<float>(std::clamp(elapsed, 0.0, LONGEST_STEP_SECONDS))
		);
		world.SteppedSeconds = seconds;
		world.SteppedFrame = frame;
	}

	std::vector<uint32_t> BinWetnessDrops(
		std::span<const scene::WetnessDrop> drops,
		uint32_t tiles,
		uint32_t columns,
		uint32_t rows,
		float texelUv
	) {
		const size_t cells = size_t(columns) * rows;
		std::vector<std::vector<uint32_t>> members(cells);
		const float tileCount = static_cast<float>(std::max(tiles, 1u));
		for (size_t index = 0; index < drops.size(); ++index) {
			const scene::WetnessDrop &drop = drops[index];
			const float reach = drop.Radius + texelUv;
			// In image UV, where U spans every tile.
			const float left = (drop.UV.X - reach) / tileCount, right = (drop.UV.X + reach) / tileCount;
			const float top = drop.UV.Y - reach, bottom = drop.UV.Y + reach;
			const auto cellOf = [](float at, uint32_t count) {
				return static_cast<int64_t>(std::floor(at * static_cast<float>(count)));
			};
			const int64_t firstColumn = std::max<int64_t>(cellOf(left, columns), 0);
			const int64_t lastColumn = std::min<int64_t>(cellOf(right, columns), int64_t(columns) - 1);
			const int64_t firstRow = std::max<int64_t>(cellOf(top, rows), 0);
			const int64_t lastRow = std::min<int64_t>(cellOf(bottom, rows), int64_t(rows) - 1);
			for (int64_t row = firstRow; row <= lastRow; ++row)
				for (int64_t column = firstColumn; column <= lastColumn; ++column)
					members[size_t(row) * columns + size_t(column)].push_back(static_cast<uint32_t>(index));
		}
		std::vector<uint32_t> words(cells * 2);
		for (size_t cell = 0; cell < cells; ++cell) {
			words[cell * 2] = static_cast<uint32_t>(words.size());
			words[cell * 2 + 1] = static_cast<uint32_t>(members[cell].size());
			words.insert(words.end(), members[cell].begin(), members[cell].end());
		}
		return words;
	}

	scene::SurfaceWetnessReading
	WetnessReadingOf(std::span<const WetnessCell> cells, uint32_t width, uint32_t height, uint32_t tiles) {
		scene::SurfaceWetnessReading reading;
		const uint32_t columns = scene::WETNESS_READING_SIDE * std::max(tiles, 1u);
		const uint32_t rows = scene::WETNESS_READING_SIDE;
		if (width == 0 || height == 0 || cells.size() < size_t(columns) * rows) return reading;
		reading.Columns = columns;
		reading.Cells.resize(size_t(columns) * rows);
		std::array<double, 3> total{};
		double covered = 0.0;
		for (uint32_t row = 0; row < rows; ++row) {
			const uint32_t high =
				WetnessCellStart(row + 1, height, rows) - WetnessCellStart(row, height, rows);
			for (uint32_t column = 0; column < columns; ++column) {
				const uint32_t wide =
					WetnessCellStart(column + 1, width, columns) - WetnessCellStart(column, width, columns);
				const size_t index = size_t(row) * columns + column;
				const WetnessCell &cell = cells[index];
				if (!(cell.Covered > 0.0f) || wide * high == 0) continue;
				reading.Cells[index] = {
					cell.Film / cell.Covered,
					cell.Soak / cell.Covered,
					cell.Drops / cell.Covered,
					cell.Covered / static_cast<float>(wide * high)
				};
				total[0] += cell.Film;
				total[1] += cell.Soak;
				total[2] += cell.Drops;
				covered += cell.Covered;
			}
		}
		if (covered > 0.0) {
			reading.MeanFilm = static_cast<float>(total[0] / covered);
			reading.MeanSoak = static_cast<float>(total[1] / covered);
			reading.MeanDrops = static_cast<float>(total[2] / covered);
		}
		return reading;
	}

	namespace {
		bool AddsWater(const scene::WetnessStroke &stroke) {
			return stroke.Kind == scene::WetnessStrokeKind::Splash && stroke.Amount > 0.0f;
		}
	}

	bool WetnessSleeps(const WetnessEntry &entry, float rate, uint64_t mesh) {
		return entry.Dry && !entry.Reset && !(rate > 0.0f) && entry.Mesh == mesh &&
			   (entry.Layers < 3 || entry.Uploaded == entry.DropsRevision) &&
			   std::ranges::none_of(entry.Pending, AddsWater);
	}

	void NoteWetnessStep(WetnessEntry &entry, float rate, uint64_t mesh, uint32_t strokes) {
		const auto end = entry.Pending.begin() + std::min<size_t>(strokes, entry.Pending.size());
		const bool watered = rate > 0.0f || std::any_of(entry.Pending.begin(), end, AddsWater);
		entry.Pending.erase(entry.Pending.begin(), end);
		entry.Dry = !watered && (entry.Dry || entry.Reset);
		entry.Watered = entry.Watered || watered;
		entry.Reset = false;
		entry.Unread = true;
		entry.Mesh = mesh;
	}

	void NoteWetnessCells(WetnessEntry &entry, float rate, std::span<const WetnessCell> cells) {
		if (entry.Dry || entry.Watered || rate > 0.0f || cells.empty()) return;
		if (std::ranges::all_of(cells, [](const WetnessCell &cell) { return cell.Wettest < WETNESS_DRY; }))
			entry.Reset = true;
	}
}
