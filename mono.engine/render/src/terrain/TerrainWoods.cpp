#include "TerrainWoods.hpp"

#include "SceneDepth.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/scene/planets/PlanetGround.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		using scene::FarWoods;

		// `WOOD_GROWS` of `terrain-woods.glsl`.
		constexpr float GROWS = 0.55f;

		// Writes which cells around the eye wait for plants. A square counts for as much of a cell as it
		// covers, turned to lie along it, which is off by less than a cell.
		void LayBare(
			TerrainWoodsUniforms &out,
			std::span<const scene::BareSquare> bare,
			const scene::PlanetPlace &above,
			const scene::PlanetPlace &eye
		) {
			static constexpr int SIDE = TerrainWoodsUniforms::BARE_SIDE;
			const glm::vec3 up(above[0], above[1], above[2]);
			const glm::vec3 beside =
				std::abs(up.x) < 0.6f ? glm::vec3(1.0f, 0.0f, 0.0f) : glm::vec3(0.0f, 0.0f, 1.0f);
			const glm::vec3 across = glm::normalize(glm::cross(up, beside)), down = glm::cross(up, across);
			// The outermost cells lie past the last plant.
			const float cell = std::max(out.Low.x, out.Low.y) / (float(SIDE) * 0.5f - 1.0f);
			if (cell <= 0.0f) return;
			std::array<glm::vec2, size_t(SIDE) * SIDE> cells{};
			for (const scene::BareSquare &square : bare) {
				const glm::vec3 from(
					square.Middle[0] - eye[0], square.Middle[1] - eye[1], square.Middle[2] - eye[2]
				);
				const glm::vec2 middle =
					glm::vec2(glm::dot(from, across), glm::dot(from, down)) / cell + float(SIDE) * 0.5f;
				const glm::vec2 low = middle - square.Half / cell, high = middle + square.Half / cell;
				const auto first = [](float at) { return std::clamp(int(std::floor(at)), 0, SIDE); };
				const auto last = [](float at) { return std::clamp(int(std::ceil(at)), 0, SIDE); };
				const auto part = [](int at, float from, float to) {
					return std::min(float(at) + 1.0f, to) - std::max(float(at), from);
				};
				for (int y = first(low.y); y < last(high.y); ++y)
					for (int x = first(low.x); x < last(high.x); ++x)
						cells[size_t(y) * SIDE + x] += glm::vec2(square.Grass, square.Shrubs) *
													   part(x, low.x, high.x) * part(y, low.y, high.y);
			}
			for (size_t at = 0; at < cells.size(); ++at) {
				const glm::uvec2 kept(glm::clamp(cells[at], 0.0f, 1.0f) * 15.0f + 0.5f);
				out.Bare[at / 16][glm::length_t(at / 4 % 4)] |= (kept.x | kept.y << 4) << (at % 4 * 8);
			}
			out.Low.z = 1.0f;
			out.Across = glm::vec4(across, 1.0f / cell);
			out.Down = glm::vec4(down, 0.0f);
		}

		SDL_GPUTexture *
		MakePages(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, const FarWoods &woods) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_3D;
			info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = FarWoods::WARMTHS;
			info.height = FarWoods::DAMPS;
			info.layer_count_or_depth = FarWoods::WATERS * FarWoods::PAGES * woods.Planets;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *const made = gpu::CreateTexture(device, &info);
			SDL_GPUTransferBufferCreateInfo room{};
			room.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			room.size = uint32_t(woods.Pages->size() * sizeof((*woods.Pages)[0]));
			SDL_GPUTransferBuffer *const staging = gpu::CreateTransferBuffer(device, &room);
			void *const mapped = made != nullptr && staging != nullptr
									 ? SDL_MapGPUTransferBuffer(device, staging, false)
									 : nullptr;
			SDL_GPUCopyPass *copy = nullptr;
			if (mapped != nullptr) {
				std::memcpy(mapped, woods.Pages->data(), room.size);
				SDL_UnmapGPUTransferBuffer(device, staging);
				copy = SDL_BeginGPUCopyPass(command);
			}
			if (copy != nullptr) {
				SDL_GPUTextureTransferInfo from{};
				from.transfer_buffer = staging;
				from.pixels_per_row = info.width;
				from.rows_per_layer = info.height;
				SDL_GPUTextureRegion region{};
				region.texture = made;
				region.w = info.width;
				region.h = info.height;
				region.d = info.layer_count_or_depth;
				gpu::UploadTexture(copy, &from, &region, false, room.size, "far woods");
				SDL_EndGPUCopyPass(copy);
			}
			if (staging != nullptr) gpu::ReleaseTransferBuffer(device, staging);
			if (copy != nullptr) return made;
			ENGINE_WARN("terrain: no table of the woods far off: {}", SDL_GetError());
			if (made != nullptr) gpu::ReleaseTexture(device, made);
			return nullptr;
		}
	}

	TerrainWoodsUniforms TerrainWoodsFor(
		const FarWoods *woods,
		std::span<const scene::BareSquare> bare,
		std::span<const scene::ClearedPlace> cleared,
		const scene::RoundGround *round,
		const scene::PlanetPlace &eye,
		float focalPixels,
		const glm::vec3 &sun
	) {
		TerrainWoodsUniforms out;
		if (woods == nullptr || woods->From <= 0.0f || round == nullptr || round->Bodies().empty())
			return out;
		const float to = std::max(WOODS_CROWNED_TO, woods->From * 2.0f);
		out.Eye = {focalPixels, woods->From, to, WOODS_SHELL};
		out.Shift = {
			float(woods->Shift[0]),
			float(woods->Shift[1]),
			float(woods->Shift[2]),
			1.0f / float(FarWoods::PAGES * woods->Planets)
		};
		const std::span<const scene::RoundGround::Body> bodies = round->Bodies();
		const scene::RoundGround::Body *const nearest = &round->Nearest(eye);
		for (size_t index = 0, next = 1; index < bodies.size(); ++index) {
			const size_t row = &bodies[index] == nearest ? 0 : next++;
			// A table of other bodies than these is nobody's.
			const bool own = woods->Planets == bodies.size();
			const float table = own ? float(index) : woods->Planets == 1 ? 0.0f : -1.0f;
			out.Of[row / 4][glm::length_t(row % 4)] =
				table < 0.0f ? -1.0f : 2.0f * table + (bodies[index].Land->Planet().HasSea ? 1.0f : 0.0f);
		}
		out.Table = {
			FarWoods::COLDEST,
			1.0f / (FarWoods::WARMEST - FarWoods::COLDEST),
			1.0f / FarWoods::HIGHEST,
			1.0f / std::max(woods->Stands, 0.01f)
		};
		out.Sun = glm::vec4(sun, woods->Shade);
		out.Low = {woods->GrassTo, woods->ShrubsTo, 0.0f, 0.0f};
		if (!bare.empty()) LayBare(out, bare, round->UpAt(eye), eye);
		out.Low.w = float(PickCleared(cleared, eye, {}, focalPixels, woods->From * GROWS, out.Cleared));
		return out;
	}

	size_t PickCleared(
		std::span<const scene::ClearedPlace> cleared,
		const scene::PlanetPlace &anchor,
		const glm::vec3 &eye,
		float focalPixels,
		float nearest,
		std::span<glm::vec4> out
	) {
		size_t count = 0;
		const auto wideness = [&](const glm::vec4 &place) {
			return place.w / std::max(glm::length(glm::vec3(place) - eye), 1.0f);
		};
		for (const scene::ClearedPlace &place : cleared) {
			const glm::vec4 here(
				float(place.Middle[0] - anchor[0]),
				float(place.Middle[1] - anchor[1]),
				float(place.Middle[2] - anchor[2]),
				place.Radius
			);
			const float wide = wideness(here);
			// Narrower than a pixel, or among the real trees.
			if (wide * focalPixels < 0.5f || glm::length(glm::vec3(here) - eye) + here.w < nearest) continue;
			size_t at = count;
			while (at > 0 && wideness(out[at - 1]) < wide)
				--at;
			if (at == out.size()) continue;
			count = std::min(count + 1, out.size());
			std::move_backward(
				out.begin() + ptrdiff_t(at),
				out.begin() + ptrdiff_t(count) - 1,
				out.begin() + ptrdiff_t(count)
			);
			out[at] = here;
		}
		return count;
	}

	TerrainPictureWoods::TerrainPictureWoods(
		const TerrainWoodsUniforms &woods, float focalPixels, const glm::mat4 &clip
	)
		: Eye(focalPixels, woods.Eye.y, woods.Eye.z, woods.Eye.w), Shift(woods.Shift), Table(woods.Table),
		  Sun(woods.Sun), Low(woods.Low.x, woods.Low.y, 0.0f, 0.0f), Of(woods.Of) {
		const glm::dmat4 turned = SceneDepth::Turned(clip);
		const auto row = [&](int which) {
			return glm::dvec3(turned[0][which], turned[1][which], turned[2][which]);
		};
		// A camera has its right, its up and its way ahead turned one way round, and a mirror the other.
		const bool swapped = glm::dot(glm::cross(row(0), row(1)), row(3)) > 0.0;
		Deep = glm::vec4(glm::vec3(row(2)), swapped ? -1.0f : 1.0f);
	}

	bool TerrainMayHaveCrowns(const glm::vec4 &woods, const glm::vec3 &low, const glm::vec3 &high) {
		if (woods.y <= 0.0f) return false;
		const glm::vec3 nearest = glm::clamp(glm::vec3(0.0f), low, high);
		const glm::vec3 furthest = glm::max(glm::abs(low), glm::abs(high));
		// The shell lies over the box.
		return glm::length(nearest) < woods.z + woods.w && glm::length(furthest) + woods.w > woods.y * GROWS;
	}

	void TerrainGrowth::Hold(const FarWoods &woods) {
		if (Of == woods.Signature) return;
		Of = woods.Signature;
		Planets = woods.Planets;
		Any.assign(FarWoods::PAGE * Planets, false);
		// Which channels of which pages, from zero, are a share of the ground, `scene::FarWoods::Pages`,
		// and from how much of 255 on: of ground cover a tenth, such as the lichen on snow.
		struct Share {
			size_t Page, Channel;
			uint8_t Seen;
		};
		constexpr std::array<Share, 5> SHARES{{{0, 0, 2}, {0, 1, 2}, {8, 0, 2}, {9, 3, 26}, {14, 3, 26}}};
		for (size_t table = 0; table < Planets; ++table)
			for (const auto &[page, channel, seen] : SHARES) {
				const auto *const texels =
					woods.Pages->data() + (table * FarWoods::PAGES + page) * FarWoods::PAGE;
				for (size_t at = 0; at < FarWoods::PAGE; ++at)
					if (texels[at][channel] >= seen) Any[table * FarWoods::PAGE + at] = true;
			}
	}

	bool TerrainGrowth::May(
		const scene::RoundGround &round, const scene::PlanetPlace &low, const scene::PlanetPlace &high
	) const {
		const std::span<const scene::RoundGround::Body> bodies = round.Bodies();
		scene::PlanetPlace middle{};
		for (size_t axis = 0; axis < 3; ++axis)
			middle[axis] = 0.5 * (low[axis] + high[axis]);
		const scene::RoundGround::Body &body = round.Nearest(middle);
		// `TerrainWoodsFor` gives a table of other bodies to none.
		if (Planets != bodies.size() && Planets != 1) return false;
		const size_t table = Planets == bodies.size() ? size_t(&body - bodies.data()) : 0;
		const scene::PlanetGround &land = *body.Land;
		const bool wet = land.Planet().HasSea;
		const double sea = wet ? double(land.Planet().SeaLevel) : 0.0;
		// Between the places that are asked borders waver by no more than this, and the picture of the
		// climate that the card reads is off by no more.
		constexpr double WARMER = 0.5, DAMPER = 0.08, COOLS = 0.0065;
		double lowest = 1e300, highest = -1e300, coldest = 1e300, warmest = -1e300, driest = 1.0,
			   wettest = 0.0;
		for (int corner = 0; corner < 9; ++corner) {
			glm::dvec3 from;
			for (int axis = 0; axis < 3; ++axis)
				from[axis] = (corner == 8				  ? middle
							  : (corner >> axis & 1) != 0 ? high
														  : low)[size_t(axis)] -
							 body.Middle[size_t(axis)];
			const double length = glm::length(from), over = length - body.Radius;
			lowest = std::min(lowest, over);
			highest = std::max(highest, over);
			const scene::PlanetClimate climate =
				land.ClimateAt({from.x / length, from.y / length, from.z / length}, sea);
			coldest = std::min(coldest, double(climate.Temperature));
			warmest = std::max(warmest, double(climate.Temperature));
			driest = std::min(driest, double(climate.Moisture));
			wettest = std::max(wettest, double(climate.Moisture));
		}
		// `WOOD_REEDS.x` of the shader: nothing stands in deeper water.
		if (wet && highest < sea - 0.8) return false;
		coldest -= WARMER + COOLS * std::max(highest - sea, 0.0);
		warmest += WARMER - COOLS * std::max(lowest - sea, 0.0);
		const auto cell = [](double at, uint32_t cells, bool up) {
			const double place = std::clamp(at, 0.0, 1.0) * double(cells - 1);
			return size_t(up ? std::ceil(place) : std::floor(place));
		};
		const auto warmth = [](double degrees) {
			return (degrees - double(FarWoods::COLDEST)) / double(FarWoods::WARMEST - FarWoods::COLDEST);
		};
		const size_t least = cell(warmth(coldest), FarWoods::WARMTHS, false),
					 most = cell(warmth(warmest), FarWoods::WARMTHS, true);
		const auto water = [&](double over, bool up) {
			return cell(wet ? (over - sea) / double(FarWoods::HIGHEST) : 1.0, FarWoods::WATERS, up);
		};
		for (size_t level = water(lowest, false); level <= water(highest, true); ++level)
			for (size_t damp = cell(driest - DAMPER, FarWoods::DAMPS, false);
				 damp <= cell(wettest + DAMPER, FarWoods::DAMPS, true);
				 ++damp)
				for (size_t at = least; at <= most; ++at)
					if (Any[table * FarWoods::PAGE + (level * FarWoods::DAMPS + damp) * FarWoods::WARMTHS +
							at])
						return true;
		return false;
	}

	SDL_GPUTexture *TerrainWoodPages::Get(
		SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, const FarWoods &woods, uint64_t frame
	) {
		auto held = std::ranges::find(Tables, woods.Signature, &Held::Signature);
		if (held == Tables.end())
			held = Tables.insert(held, {woods.Signature, frame, MakePages(device, command, woods)});
		held->Seen = frame;
		return held->Pages;
	}

	void TerrainWoodPages::Sweep(SDL_GPUDevice *device, uint64_t frame, uint64_t kept) {
		std::erase_if(Tables, [&](Held &held) {
			if (held.Seen + kept >= frame) return false;
			if (held.Pages != nullptr) gpu::ReleaseTexture(device, std::exchange(held.Pages, nullptr));
			return true;
		});
	}

	void TerrainWoodPages::Release(SDL_GPUDevice *device) {
		for (Held &held : Tables)
			if (held.Pages != nullptr) gpu::ReleaseTexture(device, std::exchange(held.Pages, nullptr));
		Tables.clear();
	}
}
