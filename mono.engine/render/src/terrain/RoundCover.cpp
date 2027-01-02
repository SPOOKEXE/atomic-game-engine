#include "terrain/RoundCover.hpp"

#include "terrain/TerrainDevice.hpp"

#include <engine/scene/planets/PlanetPicture.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::render {
	namespace {
		float Smooth(float low, float high, float at) {
			const float part = std::clamp((at - low) / (high - low), 0.0f, 1.0f);
			return part * part * (3.0f - 2.0f * part);
		}

		// The functions of `terrain-weights.glsl` of these names, round a body.
		//@{
		float HashAt(int32_t x, int32_t y) {
			uint32_t n = uint32_t(x) * 1597334677u ^ uint32_t(y) * 3812015801u;
			n = (n ^ (n >> 15)) * 2246822519u;
			return float((n ^ (n >> 13)) & 0xFFFFu) / 65535.0f;
		}
		float NoiseAt(const std::array<double, 3> &place, double metres, float width) {
			const float shown = 1.0f - Smooth(0.25f, 0.75f, width / float(metres));
			if (shown <= 0.0f) return 0.5f;
			const int64_t mask = int64_t(65'536.0 / metres) - 1;
			std::array<int32_t, 3> low;
			std::array<float, 3> part;
			for (size_t axis = 0; axis < 3; ++axis) {
				const double at = place[axis] / metres, whole = std::floor(at);
				low[axis] = int32_t(int64_t(whole) & mask);
				const float rest = float(at - whole);
				part[axis] = rest * rest * (3.0f - 2.0f * rest);
			}
			std::array<float, 2> levels;
			for (int32_t over = 0; over < 2; ++over) {
				const int32_t level = (low[2] + over) & int32_t(mask);
				const int32_t x = level * 7919, y = level * 104729;
				const int32_t x0 = low[0] + x, x1 = ((low[0] + 1) & int32_t(mask)) + x;
				const int32_t y0 = low[1] + y, y1 = ((low[1] + 1) & int32_t(mask)) + y;
				levels[size_t(over)] = std::lerp(
					std::lerp(HashAt(x0, y0), HashAt(x1, y0), part[0]),
					std::lerp(HashAt(x0, y1), HashAt(x1, y1), part[0]),
					part[1]
				);
			}
			const float bumps =
				std::clamp(0.5f + 1.15f * (std::lerp(levels[0], levels[1], part[2]) - 0.5f), 0.0f, 1.0f);
			return std::lerp(0.5f, bumps, shown);
		}
		float EndAt(float along, float wander) {
			along = std::clamp(along, 0.0f, 1.0f);
			along += wander * 2.0f * along * (1.0f - along);
			return Smooth(0.0f, 1.0f, along);
		}
		float RangeAt(float value, float least, float most, float blend, float wander) {
			const float width = std::max(blend, 1.0e-3f);
			return EndAt((value - least) / width + 1.0f, wander) *
				   EndAt((most - value) / width + 1.0f, wander);
		}
		float PatchesAt(std::array<double, 3> place, const glm::vec4 &rule, size_t index, float width) {
			if (rule.x >= 1.0f) return 1.0f;
			place[0] += 617.0 * double(index), place[1] += 389.0 * double(index);
			place[2] += 1129.0 * double(index);
			const float shown = 1.0f - Smooth(0.25f, 0.75f, width / rule.z);
			if (shown <= 0.0f || rule.x <= 0.0f) return rule.x;
			const double size = double(rule.z);
			const float bumps = NoiseAt(place, size, 0.0f) * 0.6f +
								NoiseAt(place, size * 0.25, width) * 0.28f +
								NoiseAt(place, size * 0.0625, width) * 0.12f;
			const float torn =
				(NoiseAt(place, 1.0, width) - 0.5f) * 0.16f + (NoiseAt(place, 0.25, width) - 0.5f) * 0.1f;
			const float soft = std::lerp(0.05f, 0.13f, Smooth(0.1f, 0.6f, width));
			return std::lerp(rule.x, Smooth(-soft, soft, bumps - rule.y + torn), shown);
		}
		//@}
	}

	RoundCover RoundCoverAt(
		std::span<const TerrainRuleRow> rows,
		const scene::RoundGround &round,
		const scene::PlanetPlace &place,
		const core::Vector3 &normal,
		float width,
		uint32_t painted
	) {
		const scene::RoundGround::Body &body = round.Nearest(place);
		const scene::PlanetPlace up = round.UpAt(place);
		std::array<double, 3> at;
		for (size_t axis = 0; axis < 3; ++axis)
			at[axis] = place[axis] - body.Middle[axis];
		const float height = float(std::hypot(at[0], at[1], at[2]) - body.Radius);
		const float level =
			float(double(normal.X) * up[0] + double(normal.Y) * up[1] + double(normal.Z) * up[2]);
		const float slope = std::acos(std::clamp(level, -1.0f, 1.0f)) * 180.0f / std::numbers::pi_v<float>;

		RoundCover cover;
		cover.Patches = NoiseAt(at, 8.0, width) * 0.35f + NoiseAt(at, 64.0, width) * 0.65f;
		cover.Wide = NoiseAt(at, 512.0, width);
		const float wander = NoiseAt(at, 64.0, width) + NoiseAt(at, 256.0, width) * 1.5f - 1.25f;
		const float drift = NoiseAt(at, 128.0, width) + NoiseAt(at, 512.0, width) * 1.5f - 1.25f;
		const scene::PlanetTexel texel = scene::PlanetTexelAt(*body.Land, up);
		const float moisture = float(texel.Moisture) / 255.0f, rock = float(texel.Rock) / 255.0f;
		const float degrees = float(body.Land->EvenTemperatureAt(up, double(height))) +
							  (float(texel.Waver) - 128.0f) / 127.0f * scene::PLANET_PICTURE_WAVER;

		std::array<float, scene::MAXIMUM_TERRAIN_LAYERS> shares{};
		for (size_t index = 0; index < rows.size(); ++index) {
			const TerrainRuleRow &rule = rows[index];
			const bool paint = index == painted;
			// One that wants a river or trees has neither here.
			float share = rule.Height.w < 0.0f || rule.Patch.w > 0.0f ? 0.0f : std::min(rule.Slope.w, 1.0f);
			if (share > 0.0f)
				share *= RangeAt(slope, rule.Slope.x, rule.Slope.y, rule.Slope.z, wander) *
						 RangeAt(height, rule.Height.x, rule.Height.y, rule.Height.z, wander) *
						 RangeAt(degrees, rule.Warmth.x, rule.Warmth.y, rule.Warmth.z, drift) *
						 RangeAt(moisture, rule.Damp.x, rule.Damp.y, rule.Damp.z, drift) *
						 RangeAt(rock, rule.Warmth.w, rule.Damp.w, 0.2f, drift);
			if (share > 0.0f) share *= PatchesAt(at, rule.Patch, index, width);
			if (rule.Height.w > 0.0f) {
				if (share > 0.0f && rule.Slope.w < 1.5f)
					share *= Smooth(
						0.35f, 0.6f, NoiseAt(at, 128.0, width) * 0.6f + NoiseAt(at, 32.0, width) * 0.4f
					);
				if (paint) share = 1.0f;
				if (share > cover.FarShare) cover.FarShare = share, cover.FarId = uint8_t(index);
				continue;
			}
			// The first layer is under all the others.
			if (index == 0) share = 1.0f;
			for (size_t under = 0; under < index; ++under)
				shares[under] *= 1.0f - share;
			shares[index] = share;
		}
		if (painted < rows.size() && rows[painted].Height.w <= 0.0f) {
			shares.fill(0.0f);
			shares[painted] = 1.0f;
		}

		cover.Shares.fill(0.0f);
		float fourth = 0.0f;
		for (size_t index = 0; index < rows.size(); ++index) {
			float share = shares[index];
			uint8_t id = uint8_t(index);
			for (size_t rank = 0; rank < cover.Ids.size(); ++rank)
				if (share > cover.Shares[rank]) {
					std::swap(share, cover.Shares[rank]);
					std::swap(id, cover.Ids[rank]);
				}
			fourth = std::max(fourth, share);
		}
		// What the next one has is taken from each, so that a layer comes in from nothing.
		float sum = 0.0f;
		for (float &share : cover.Shares) {
			share = std::max(share - fourth, 0.0f);
			sum += share;
		}
		if (sum <= 0.0f) cover.Shares = {1.0f, 0.0f, 0.0f}, sum = 1.0f;
		for (float &share : cover.Shares)
			share /= sum;
		return cover;
	}

	glm::vec2 PackRoundCover(const RoundCover &cover) {
		const auto part = [](float share) {
			return uint32_t(std::lround(std::clamp(share, 0.0f, 1.0f) * 63.0f));
		};
		// The third share is what is left of one.
		const uint32_t first = part(cover.Shares[0]);
		const uint32_t second = std::min(part(cover.Shares[1]), 63u - first);
		const uint32_t near = uint32_t(cover.Ids[0]) | uint32_t(cover.Ids[1]) << 4 |
							  uint32_t(cover.Ids[2]) << 8 | first << 12 | second << 18;
		const uint32_t far = uint32_t(cover.FarId) | part(cover.FarShare) << 4 | part(cover.Patches) << 10 |
							 part(cover.Wide) << 16;
		return {float(far), float(near)};
	}
}
