// See `PlanetClimates.hpp`.

#include "PlanetClimates.hpp"

#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <bit>
#include <span>
#include <utility>

namespace engine::render {
	namespace {
		// Texels a face of the first picture is long: 15 ms of one worker.
		constexpr uint32_t FIRST_SIDE = 32;
		// Tasks at a time, and the texels of one of them, about 30 ms.
		constexpr size_t MOST_TASKS = 4;
		constexpr uint32_t TASK_TEXELS = 16'384;
		// The most texels of all pictures of a world together: three with faces of 1024.
		constexpr uint64_t MOST_TEXELS = 3ull * 6 * 1024 * 1024;

		SDL_GPUTexture *MakeCubes(SDL_GPUDevice *device, uint32_t side, uint32_t bodies) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_CUBE_ARRAY;
			info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			info.width = info.height = side;
			info.layer_count_or_depth = 6 * bodies;
			info.num_levels = uint32_t(std::bit_width(side));
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *const made = gpu::CreateTexture(device, &info);
			if (made == nullptr) ENGINE_WARN("terrain: no picture of a planet's climate: {}", SDL_GetError());
			return made;
		}

		// @param own How many texels a face of these is long. Where that is less than `side` each is
		//            several of the texture, whose smaller levels then are just these.
		bool SendFace(
			SDL_GPUDevice *device,
			SDL_GPUCommandBuffer *command,
			SDL_GPUTexture *to,
			uint32_t side,
			uint32_t layer,
			std::span<const scene::PlanetTexel> texels,
			uint32_t own
		) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size = side * side * uint32_t(sizeof(scene::PlanetTexel));
			SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(device, &info);
			if (staging == nullptr) return false;
			void *const mapped = SDL_MapGPUTransferBuffer(device, staging, false);
			SDL_GPUCopyPass *copy = nullptr;
			if (mapped != nullptr) {
				const std::span out(static_cast<scene::PlanetTexel *>(mapped), size_t(side) * side);
				const uint32_t wide = side / own;
				for (uint32_t row = 0; row < side; ++row) {
					const std::span line = out.subspan(size_t(row) * side, side);
					if (row % wide != 0)
						std::ranges::copy(out.subspan(size_t(row - 1) * side, side), line.begin());
					else
						for (uint32_t column = 0; column < side; ++column)
							line[column] = texels[size_t(row / wide) * own + column / wide];
				}
				SDL_UnmapGPUTransferBuffer(device, staging);
				copy = SDL_BeginGPUCopyPass(command);
			}
			if (copy != nullptr) {
				SDL_GPUTextureTransferInfo from{};
				from.transfer_buffer = staging;
				from.pixels_per_row = from.rows_per_layer = side;
				SDL_GPUTextureRegion region{};
				region.texture = to;
				region.layer = layer;
				region.w = region.h = side;
				region.d = 1;
				gpu::UploadTexture(copy, &from, &region, false, info.size, "planet climate");
				SDL_EndGPUCopyPass(copy);
			}
			gpu::ReleaseTransferBuffer(device, staging);
			return copy != nullptr;
		}

		std::vector<const scene::PlanetGround *> LandsOf(const scene::RoundGround &round) {
			std::vector<const scene::PlanetGround *> lands;
			for (const scene::RoundGround::Body &body : round.Bodies())
				if (scene::PlanetPictureSide(*body.Land) != 0) lands.push_back(body.Land.get());
			return lands;
		}

		uint32_t SideOf(const scene::RoundGround &round) {
			uint32_t side = FIRST_SIDE;
			const std::vector<const scene::PlanetGround *> lands = LandsOf(round);
			for (const scene::PlanetGround *const land : lands)
				side = std::max(side, scene::PlanetPictureSide(*land));
			while (side > FIRST_SIDE && uint64_t(side) * side * 6 * lands.size() > MOST_TEXELS)
				side /= 2;
			return side;
		}
	}

	uint32_t PlanetClimates::SideFor(const scene::PlanetGround &land, uint32_t side) {
		const uint32_t enough = scene::PlanetPictureSide(land);
		while (side > 1 && side % 2 == 0 && side / 2 >= enough)
			side /= 2;
		return side;
	}

	PlanetClimates::Work::Work(std::shared_ptr<const scene::RoundGround> of, uint32_t side)
		: Of(std::move(of)), Side(side),
		  Scope("planet climate", parallel::TaskLane::Background, core::ProfileCategory::Terrain) {
		size_t texels = 0;
		for (const scene::PlanetGround *const land : LandsOf(*Of)) {
			const uint32_t own = SideFor(*land, side);
			Lands.push_back({land, own, texels});
			texels += size_t(own) * own * 6;
		}
		Texels.resize(texels);
	}

	bool PlanetClimates::Step(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, Held &held) {
		Work &work = *held.Next;
		const uint32_t faces = uint32_t(work.Lands.size()) * 6;
		if (work.Scope.Outstanding() > 0) work.Scope.Poll();
		while (work.Land < work.Lands.size() && work.Scope.Outstanding() < MOST_TASKS) {
			const Work::Painted &land = work.Lands[work.Land];
			const uint32_t count = std::min(std::max(TASK_TEXELS / land.Side, 1u), 6 * land.Side - work.Rows);
			const std::span<scene::PlanetTexel> out =
				std::span(work.Texels)
					.subspan(land.First + size_t(work.Rows) * land.Side, size_t(count) * land.Side);
			work.Scope.Start("paint planet climate", [land, first = work.Rows, out] {
				scene::PaintPlanetPicture(*land.Ground, land.Side, first, out);
			});
			work.Rows += count;
			if (work.Rows == 6 * land.Side) work.Rows = 0, ++work.Land;
		}
		if (work.Land < work.Lands.size() || work.Scope.Outstanding() > 0) return false;
		if (work.Cubes == nullptr) {
			work.Cubes = MakeCubes(device, work.Side, faces / 6);
			held.Refused = work.Cubes == nullptr;
			if (held.Refused) return false;
		}
		// Four megabytes a frame at most.
		const size_t face = size_t(work.Side) * work.Side;
		for (size_t sent = 0; work.Faces < faces && (sent == 0 || sent + face <= (1u << 20));
			 sent += face, ++work.Faces) {
			const Work::Painted &land = work.Lands[work.Faces / 6];
			const size_t own = size_t(land.Side) * land.Side;
			const std::span<const scene::PlanetTexel> texels =
				std::span(work.Texels).subspan(land.First + work.Faces % 6 * own, own);
			if (!SendFace(device, command, work.Cubes, work.Side, work.Faces, texels, land.Side))
				return false;
		}
		if (work.Faces < faces) return false;
		SDL_GenerateMipmapsForGPUTexture(command, work.Cubes);
		return true;
	}

	PlanetClimates::Bound PlanetClimates::Get(
		SDL_GPUDevice *device,
		SDL_GPUCommandBuffer *command,
		const std::shared_ptr<const scene::RoundGround> &round,
		uint64_t frame
	) {
		if (None == nullptr) {
			None = MakeCubes(device, 1, 1);
			constexpr scene::PlanetTexel GREY{};
			for (uint32_t face = 0; None != nullptr && face < 6; ++face)
				SendFace(device, command, None, 1, face, {&GREY, 1}, 1);
		}
		if (round == nullptr || LandsOf(*round).empty()) return {None, 0, false};
		ENGINE_PROFILE_CAT("planet climates", core::ProfileCategory::Render);
		auto held = std::ranges::find(Pictures, round->Signature(), &Held::Signature);
		if (held == Pictures.end()) {
			held = Pictures.emplace(held);
			held->Signature = round->Signature();
		}
		held->Seen = frame;
		if (held->Next == nullptr && held->Cubes == nullptr && !held->Refused)
			held->Next = std::make_unique<Work>(round, FIRST_SIDE);
		if (held->Next != nullptr && !held->Refused && Step(device, command, *held)) {
			if (held->Cubes != nullptr) gpu::ReleaseTexture(device, held->Cubes);
			held->Cubes = std::exchange(held->Next->Cubes, nullptr);
			held->Side = held->Next->Side;
			const uint32_t whole = SideOf(*round);
			held->Next = held->Side < whole ? std::make_unique<Work>(round, whole) : nullptr;
		}
		const bool arriving = held->Next != nullptr && !held->Refused;
		if (held->Cubes == nullptr) return {None, 0, arriving};
		return {held->Cubes, held->Side, arriving};
	}

	void PlanetClimates::Drop(SDL_GPUDevice *device, Held &held) {
		if (held.Next != nullptr && held.Next->Cubes != nullptr)
			gpu::ReleaseTexture(device, std::exchange(held.Next->Cubes, nullptr));
		held.Next.reset();
		if (held.Cubes != nullptr) gpu::ReleaseTexture(device, std::exchange(held.Cubes, nullptr));
	}

	void PlanetClimates::Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept) {
		std::erase_if(Pictures, [&](Held &held) {
			if (held.Seen + kept >= frame) return false;
			Drop(device, held);
			return true;
		});
	}

	void PlanetClimates::Release(SDL_GPUDevice *device) {
		for (Held &held : Pictures)
			Drop(device, held);
		Pictures.clear();
		if (None != nullptr) gpu::ReleaseTexture(device, std::exchange(None, nullptr));
	}
}
