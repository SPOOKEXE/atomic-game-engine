#include "presentation/ParticleCover.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <tuple>

namespace engine::render {
	namespace {
		using core::Vector3;
		constexpr float PI = std::numbers::pi_v<float>;

		bool Finite(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// From so many radii on a ball is told from the angles it fills, and nearer than so many
		// from the way a sight has to go through it.
		//@{
		constexpr float FAR = 2.0f;
		constexpr float NEAR = 1.25f;
		//@}

		// The mean of one over the squared distance to the points of a ball that is `FAR` off.
		float MeanInverseSquare(float distance, float radius) {
			const float share = radius * radius / (distance * distance);
			return (1.0f + share * (0.2f + share * (3.0f / 35.0f))) / (distance * distance);
		}

		float Angle(float cosine) {
			return std::acos(std::clamp(cosine, -1.0f, 1.0f));
		}
	}

	ParticleSizes ParticleSizes::Of(const effects::EmitterBlock &block) {
		ParticleSizes sizes{.Widened = block.Widened, .Solid = block.Solid};
		constexpr size_t EACH = effects::CURVE_SAMPLES / AGES;
		bool numbers = true;
		for (size_t sample = 0; sample < effects::CURVE_SAMPLES; sample++) {
			const float width = block.Curves.Size[sample], squash = block.Curves.Squash[sample];
			numbers = numbers && std::isfinite(width) && std::isfinite(squash);
			const float narrow = std::clamp(
				width * (squash < 0.0f ? 1.0f - squash : 1.0f / (1.0f + squash)),
				0.0f,
				effects::MAX_PARTICLE_SIZE
			);
			const float tall = std::clamp(
				width * (squash > 0.0f ? 1.0f + squash : 1.0f / (1.0f - squash)),
				0.0f,
				effects::MAX_PARTICLE_SIZE
			);
			sizes.Areas[sample / EACH] +=
				narrow * tall * block.Widened * block.Widened / static_cast<float>(EACH);
			// A mesh is as deep as it is wide.
			sizes.Reach = std::max(
				sizes.Reach,
				std::hypot(narrow, tall, block.Solid ? narrow : 0.0f) * 0.5f + block.Curves.SizeSpread[sample]
			);
		}
		sizes.Reach = numbers ? sizes.Reach * block.Widened : std::numeric_limits<float>::quiet_NaN();
		return sizes;
	}

	ParticleCloud CloudOf(
		const effects::EmitterBlock &block,
		const effects::EmitterSpawnState &spawn,
		const ParticleSizes &sizes
	) {
		ParticleCloud cloud;
		const float life = 0.5f * (spawn.Lifetime.Minimum + spawn.Lifetime.Maximum);
		float slow = std::min(spawn.Speed.Minimum, spawn.Speed.Maximum),
			  fast = std::max(spawn.Speed.Minimum, spawn.Speed.Maximum);
		if (block.MaxSpeed > 0.0f) {
			slow = std::clamp(slow, -block.MaxSpeed, block.MaxSpeed);
			fast = std::clamp(fast, -block.MaxSpeed, block.MaxSpeed);
		}
		const Vector3 &acceleration = block.Acceleration;
		const float jostle = std::abs(block.RadialAcceleration) + std::abs(block.TangentialAcceleration) +
							 std::abs(block.NoiseStrength);
		if (!(life >= 0.0f) || !std::isfinite(life) || !std::isfinite(slow) || !std::isfinite(fast) ||
			!std::isfinite(jostle) || !(block.Drag >= 0.0f) || !Finite(acceleration) || !Finite(spawn.Half) ||
			!Finite(spawn.Emission) || !Finite(spawn.Inherited) || !Finite(block.Frame.Position))
			return cloud;

		// A ball that shows as much of itself as the box does, on average over all sides.
		const Vector3 half = spawn.Half.Abs();
		const float born = std::sqrt(2.0f / PI * (half.X * half.Y + half.Y * half.Z + half.Z * half.X));
		// Out of a ball or a cylinder they fly to all sides, out of a box one way with a spread.
		const float spread = spawn.Shape == effects::ParticleShape::Box
								 ? std::min(std::hypot(spawn.SpreadX, spawn.SpreadY), PI)
								 : PI;
		const Vector3 aim = block.Frame.VectorToWorldSpace(spawn.Emission).Unit() *
							(spread > 1.0e-3f ? std::sin(spread) / spread : 1.0f);
		const float aside = std::sin(std::min(spread, PI * 0.5f));
		const float speed = 0.5f * (slow + fast);

		cloud.Place = block.Frame.Position;
		for (size_t age = 0; age < ParticleCloud::AGES; age++) {
			ParticleCloud::Ball &ball = cloud.Balls[age];
			ball.Area = sizes.Areas[age];
			if (!std::isfinite(ball.Area)) return cloud;

			const float seconds = life * (static_cast<float>(age) + 0.5f) / ParticleCloud::AGES;
			// Metres a metre a second makes in that time, and one a second squared.
			const float slowed =
				block.Drag * seconds > 1.0e-3f ? -std::expm1(-block.Drag * seconds) / block.Drag : seconds;
			const float pushed =
				block.Drag * seconds > 1.0e-3f ? (seconds - slowed) / block.Drag : 0.5f * seconds * seconds;
			ball.Middle = aim * (speed * slowed) + spawn.Inherited * slowed + acceleration * pushed;
			ball.Radius = born + aside * std::abs(speed) * slowed + 0.5f * (fast - slow) * slowed +
						  jostle * pushed + 0.5f * std::sqrt(ball.Area) + 1.0e-3f;
			if (!std::isfinite(ball.Radius) || !Finite(ball.Middle)) return cloud;
			const Vector3 reach{ball.Radius, ball.Radius, ball.Radius};
			const Vector3 low = ball.Middle - reach, high = ball.Middle + reach;
			cloud.Box = age == 0 ? core::AABB{low, high}
								 : core::AABB{cloud.Box.Minimum.Min(low), cloud.Box.Maximum.Max(high)};
			cloud.Middle = cloud.Middle + ball.Middle * (1.0f / ParticleCloud::AGES);
			cloud.Radius += ball.Radius / ParticleCloud::AGES;
			cloud.Area += ball.Area / ParticleCloud::AGES;
			cloud.Density += ball.Area / (ball.Radius * ball.Radius) / ParticleCloud::AGES;
		}
		cloud.Known = true;
		return cloud;
	}

	float MeshCover(const Vector3 &extent) {
		const Vector3 half = extent.Abs();
		const float longest = std::max({half.X, half.Y, half.Z});
		if (!(longest > 0.0f) || !Finite(half)) return 1.0f;
		// A box shows half of the sum of its three faces on average.
		const float faces = half.X * half.Y + half.Y * half.Z + half.Z * half.X;
		return std::min(0.5f * faces / (longest * longest), 1.0f);
	}

	CoverView::CoverView(const glm::mat4 &viewProjection) {
		const graph::Frustum frustum = graph::Frustum::FromViewProjection(viewProjection);
		using Side = graph::Frustum::Side;
		Sides = {
			frustum.Planes[Side::Left],
			frustum.Planes[Side::Right],
			frustum.Planes[Side::Bottom],
			frustum.Planes[Side::Top]
		};
		const auto row = [&](int index) {
			return Vector3{viewProjection[0][index], viewProjection[1][index], viewProjection[2][index]};
		};
		const Vector3 across = row(0), up = row(1), depth = row(3);
		const float forward = depth.Magnitude();
		Flat = !(forward > 1.0e-6f);
		if (Flat) {
			PerArea = 0.25f * across.Magnitude() * up.Magnitude();
			return;
		}
		Ahead = depth * (1.0f / forward);
		// Half the picture's sides at one metre. A picture off its axis has its middle in the
		// row too, which is taken out.
		const float right = forward / std::max((across - Ahead * across.Dot(Ahead)).Magnitude(), 1.0e-6f),
					top = forward / std::max((up - Ahead * up.Dot(Ahead)).Magnitude(), 1.0e-6f);
		PerArea = 1.0f / (4.0f * right * top);
		Corner = std::atan(std::hypot(right, top));
		Sky = std::asin(right * top / std::sqrt((1.0f + right * right) * (1.0f + top * top))) / PI;
		// Where all of the sides meet.
		const glm::mat3 rows = glm::transpose(
			glm::mat3{
				glm::vec3{across.X, across.Y, across.Z},
				glm::vec3{up.X, up.Y, up.Z},
				glm::vec3{depth.X, depth.Y, depth.Z}
			}
		);
		const glm::vec3 eye =
			glm::inverse(rows) * -glm::vec3{viewProjection[3][0], viewProjection[3][1], viewProjection[3][3]};
		Eye = {eye.x, eye.y, eye.z};

		// Sights strewn over the picture, no two in a row or a column, so that they do not leave
		// a ball together when the eye moves.
		const Vector3 aside = (across - Ahead * across.Dot(Ahead)) * (right * right / forward),
					  above = (up - Ahead * up.Dot(Ahead)) * (top * top / forward);
		constexpr std::array<uint8_t, 16> TURNED{0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
		static_assert(TURNED.size() == std::tuple_size_v<decltype(Sights)>);
		for (size_t sight = 0; sight < Sights.size(); sight++)
			Sights[sight] = (Ahead + aside * ((static_cast<float>(sight) + 0.5f) / 8.0f - 1.0f) +
							 above * ((static_cast<float>(TURNED[sight]) + 0.5f) / 8.0f - 1.0f))
								.Unit();
	}

	float CoverView::ShareOf(const ParticleCloud &cloud) const {
		if (!cloud.Known) return 0.0f;
		float share = 0.0f;
		for (const ParticleCloud::Ball &ball : cloud.Balls) {
			const Vector3 middle = cloud.Place + ball.Middle;
			if (Flat) {
				float seen = 1.0f;
				for (size_t side = 0; side < 4; side += 2) {
					const float before = Sides[side].SignedDistance(middle),
								after = Sides[side + 1].SignedDistance(middle);
					// How much of the ball's width lies between the two sides.
					const float within = std::clamp(before, -ball.Radius, ball.Radius) +
										 std::clamp(after, -ball.Radius, ball.Radius);
					seen *= std::max(within, 0.0f) / (2.0f * ball.Radius);
				}
				share += std::min(ball.Area * PerArea, 1.0f) * seen;
				continue;
			}
			const Vector3 away = middle - Eye;
			const float distance = away.Magnitude(), close = distance / ball.Radius;
			const float through = std::clamp((FAR - close) / (FAR - NEAR), 0.0f, 1.0f);
			if (through > 0.0f) {
				// Particles strewn over a ball cover a sight as often as its way through the ball is
				// long.
				float way = 0.0f;
				for (const Vector3 &sight : Sights) {
					const float along = away.Dot(sight);
					const float half = ball.Radius * ball.Radius - distance * distance + along * along;
					if (half <= 0.0f) continue;
					const float root = std::sqrt(half);
					way += std::max(along + root, 0.0f) - std::max(along - root, 0.0f);
				}
				const float volume = 4.0f / 3.0f * PI * ball.Radius * ball.Radius * ball.Radius;
				share +=
					through * std::min(ball.Area * way / (static_cast<float>(Sights.size()) * volume), 1.0f);
			}
			if (through < 1.0f) {
				const float cosine = std::sqrt(1.0f - 1.0f / (close * close));
				const float wide = Angle(cosine), off = Angle(away.Dot(Ahead) / distance);
				const float edge =
					std::clamp((Corner + wide - off) / (2.0f * std::min(Corner, wide)), 0.0f, 1.0f);
				const float shown = std::min(Sky / (0.5f * (1.0f - cosine)), 1.0f);
				share += (1.0f - through) *
						 std::min(ball.Area * PerArea * MeanInverseSquare(distance, ball.Radius), 1.0f) *
						 edge * shown;
			}
		}
		return share / ParticleCloud::AGES;
	}

	float CoverView::RoughShareOf(const ParticleCloud &cloud) const {
		if (!cloud.Known) return 0.0f;
		if (Flat) return std::min(cloud.Area * PerArea, 1.0f);
		const float away = (cloud.Place + cloud.Middle - Eye).MagnitudeSquared();
		return std::min(cloud.Area * PerArea / (away + cloud.Radius * cloud.Radius / 3.0f), 1.0f);
	}

	float CoverView::ScreensOf(const ParticleCloud &cloud, uint32_t count, float limit) const {
		constexpr float SMALL = 1.0f / 1024.0f;
		const float rough = RoughShareOf(cloud) * static_cast<float>(count);
		return rough < limit * SMALL ? rough : ShareOf(cloud) * static_cast<float>(count);
	}

	float CoverView::MostOf(float count, float area, float density) const {
		return std::min(count, PerArea * (Flat ? area : 3.0f * density));
	}

	float CoverView::MostOf(float count, float area, float density, const core::AABB &within) const {
		const float anywhere = MostOf(count, area, density);
		if (Flat) return anywhere;
		const float away = (within.Minimum - Eye).Max(Eye - within.Maximum).Max({}).MagnitudeSquared();
		// From outside a ball `MeanInverseSquare` is 1.17 over the squared distance at most, and a
		// sight through it crosses two radii of four thirds of pi of them cubed.
		const float near = area * std::max(1.2f * PerArea, 0.48f);
		return away * anywhere > near ? near / away : anywhere;
	}

	float CoverCeiling(std::span<const float> screens, float limit, std::vector<float> &scratch) {
		float total = 0.0f;
		for (const float one : screens)
			total += one;
		if (!(total > limit)) return std::numeric_limits<float>::infinity();
		scratch.assign(screens.begin(), screens.end());
		std::ranges::sort(scratch);
		// From the smallest on: what is left is shared out evenly, and whoever needs less
		// than that leaves more to the others.
		float left = std::max(limit, 0.0f);
		for (size_t index = 0; index < scratch.size(); index++) {
			const float even = left / static_cast<float>(scratch.size() - index);
			if (scratch[index] >= even) return even;
			left -= scratch[index];
		}
		return std::numeric_limits<float>::infinity();
	}
}
