#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/presentation/Media.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>
#include <memory>
#include <tuple>
#include <utility>

namespace engine::render {
	namespace {
		// Steps of light to one unit, and the most one lamp may add to a cell.
		constexpr float LIGHT_STEPS = 1024.0f;
		constexpr float MOST_LIGHT = 4096.0f;
		// The mean square of the way from a cell's middle to a place in it. It rounds off the
		// peak of the inverse square, which a cell cannot show.
		constexpr float CELL_SPREAD = LampGlow::CELL_METRES * LampGlow::CELL_METRES * 0.25f;

		// Where along one axis the grid starts: around the eye, and never further past the fog
		// than it must.
		float PlaceAxis(float eye, float low, float high, int cells) {
			const float half = 0.5f * float(cells) * LampGlow::CELL_METRES;
			const float middle =
				high - low > 2.0f * half ? std::clamp(eye, low + half, high - half) : 0.5f * (low + high);
			return std::round((middle - half) / LampGlow::CELL_METRES) * LampGlow::CELL_METRES;
		}

		core::Vector3 PlaceGrid(std::span<const scene::VolumeState> volumes, const core::Vector3 &eye) {
			constexpr float FAR = std::numeric_limits<float>::max();
			core::Vector3 low{FAR, FAR, FAR};
			core::Vector3 high{-FAR, -FAR, -FAR};
			for (const scene::VolumeState &volume : volumes) {
				const core::Vector3 x = volume.Frame.RightVector() * volume.HalfExtent.X;
				const core::Vector3 y = volume.Frame.UpVector() * volume.HalfExtent.Y;
				const core::Vector3 z = volume.Frame.ZVector() * volume.HalfExtent.Z;
				const core::Vector3 reach{
					std::abs(x.X) + std::abs(y.X) + std::abs(z.X),
					std::abs(x.Y) + std::abs(y.Y) + std::abs(z.Y),
					std::abs(x.Z) + std::abs(y.Z) + std::abs(z.Z),
				};
				const core::Vector3 &at = volume.Frame.Position;
				low = {
					std::min(low.X, at.X - reach.X),
					std::min(low.Y, at.Y - reach.Y),
					std::min(low.Z, at.Z - reach.Z)
				};
				high = {
					std::max(high.X, at.X + reach.X),
					std::max(high.Y, at.Y + reach.Y),
					std::max(high.Z, at.Z + reach.Z)
				};
			}
			return {
				PlaceAxis(eye.X, low.X, high.X, LampGlow::CELLS[0]),
				PlaceAxis(eye.Y, low.Y, high.Y, LampGlow::CELLS[1]),
				PlaceAxis(eye.Z, low.Z, high.Z, LampGlow::CELLS[2]),
			};
		}

		// What `glm::packF3x9_E1x5` gives, without its powers and logarithms: a grid is thousands
		// of cells.
		uint32_t PackLight(const std::array<float, 3> &colour) {
			const float most = std::max({colour[0], colour[1], colour[2]});
			if (!(most > 0.0f)) return 0;
			// A little more, so that the largest never rounds up to a tenth bit.
			const auto bits = std::bit_cast<uint32_t>(most * (1.0f + 1.0f / 1023.0f));
			const int exponent = std::clamp(int(bits >> 23) - 111, 0, 31);
			const float scale = std::bit_cast<float>(uint32_t(127 + 24 - exponent) << 23);
			const auto lane = [&](float value) { return uint32_t(std::min(value * scale + 0.5f, 511.0f)); };
			return lane(colour[0]) | lane(colour[1]) << 9 | lane(colour[2]) << 18 | uint32_t(exponent) << 27;
		}

		// The cells along one axis that reach from `from` to `to`, both measured in cells.
		std::array<int, 2> Covered(float from, float to, int cells) {
			return {
				int(std::floor(std::clamp(from, 0.0f, float(cells)))),
				int(std::ceil(std::clamp(to, 0.0f, float(cells)))),
			};
		}
	}

	scene::VolumeSight VolumeSightOf(const core::Vector3 &eye, const graph::Frustum &frustum) {
		scene::VolumeSight sight{.Eye = eye};
		for (const graph::Plane &plane : frustum.Planes)
			sight.Sides[sight.SideCount++] = {.Normal = plane.Normal, .Distance = plane.Distance};
		return sight;
	}

	scene::VolumeSight
	VolumeSightOf(const core::CFrame &frame, const scene::Camera &camera, float aspectRatio) {
		if (!(aspectRatio > 0.0f)) return {.Eye = frame.Position};
		return VolumeSightOf(
			frame.Position,
			graph::Frustum::FromViewProjection(
				scene::ResolveCamera(frame, camera, aspectRatio).ViewProjection
			)
		);
	}

	bool LampGlowField::Before(const Lamp &left, const Lamp &right) {
		const auto fields = [](const Lamp &lamp) {
			return std::tie(
				lamp.Position.X,
				lamp.Position.Y,
				lamp.Position.Z,
				lamp.Range,
				lamp.Colour.R,
				lamp.Colour.G,
				lamp.Colour.B,
				lamp.Direction.X,
				lamp.Direction.Y,
				lamp.Direction.Z,
				lamp.ConeCosine
			);
		};
		return fields(left) < fields(right);
	}

	// Adds what a lamp gives each cell by the falloff of `MediumLightFalloff` in
	// medium-lighting.glsl, or with a sign of minus one takes it away again.
	void LampGlowField::Add(const Lamp &lamp, int64_t sign) {
		constexpr float CELL = LampGlow::CELL_METRES;
		// A lamp smaller than a cell gives its light to the cells next to it, thinned out.
		const float reach = std::max(lamp.Range, CELL);
		const float share = std::pow(lamp.Range / reach, 3.0f);
		const core::Vector3 at = (lamp.Position - Minimum) * (1.0f / CELL);
		const float cells = reach / CELL;
		const auto [firstX, lastX] = Covered(at.X - cells, at.X + cells, LampGlow::CELLS[0]);
		const auto [firstY, lastY] = Covered(at.Y - cells, at.Y + cells, LampGlow::CELLS[1]);
		const auto [firstZ, lastZ] = Covered(at.Z - cells, at.Z + cells, LampGlow::CELLS[2]);
		for (int z = firstZ; z < lastZ; ++z)
			for (int y = firstY; y < lastY; ++y)
				for (int x = firstX; x < lastX; ++x) {
					const core::Vector3 away =
						(core::Vector3{float(x) + 0.5f, float(y) + 0.5f, float(z) + 0.5f} - at) * CELL;
					const float squared = away.MagnitudeSquared();
					const float window = 1.0f - squared / (reach * reach);
					if (window <= 0.0f) continue;
					float light = share * window * window / (1.0f + CELL_SPREAD + squared);
					if (lamp.ConeCosine > -1.0f) {
						const float aligned = away.Dot(lamp.Direction) / std::sqrt(std::max(squared, 1e-8f));
						const float whole = lamp.ConeCosine + (1.0f - lamp.ConeCosine) * 0.1f;
						const float inside = std::clamp(
							(aligned - lamp.ConeCosine) / std::max(whole - lamp.ConeCosine, 1e-6f), 0.0f, 1.0f
						);
						light *= inside * inside * (3.0f - 2.0f * inside);
					}
					Steps &sum = Sums
						[size_t(x) +
						 size_t(LampGlow::CELLS[0]) * (size_t(y) + size_t(LampGlow::CELLS[1]) * size_t(z))];
					const auto steps = [&](float colour) {
						const float given = colour * light;
						// Written so that a product that is no number gives nothing.
						return given > 0.0f ? sign * int64_t(std::min(given, MOST_LIGHT) * LIGHT_STEPS) : 0;
					};
					sum[0] += steps(lamp.Colour.R);
					sum[1] += steps(lamp.Colour.G);
					sum[2] += steps(lamp.Colour.B);
				}
	}

	std::shared_ptr<const LampGlow> LampGlowField::Update(
		std::span<const SceneLight> lamps,
		std::span<const scene::VolumeState> volumes,
		const core::Vector3 &eye
	) {
		if (lamps.empty() || volumes.empty()) {
			Published.reset();
			return nullptr;
		}
		ENGINE_PROFILE_CAT("lamp glow", core::ProfileCategory::Render);
		const core::Vector3 minimum = PlaceGrid(volumes, eye);
		const core::Vector3 maximum =
			minimum +
			core::Vector3{float(LampGlow::CELLS[0]), float(LampGlow::CELLS[1]), float(LampGlow::CELLS[2])} *
				LampGlow::CELL_METRES;

		static thread_local std::vector<Lamp> wanted, gone, came;
		wanted.clear();
		for (const SceneLight &light : lamps) {
			Lamp lamp{
				.Position = light.Position,
				.Range = light.Range,
				.Colour =
					{std::max(light.Colour.R, 0.0f),
					 std::max(light.Colour.G, 0.0f),
					 std::max(light.Colour.B, 0.0f)},
				.Direction = {},
				.ConeCosine = light.ConeCosine > -1.0f ? light.ConeCosine : -1.0f,
			};
			const core::Vector3 nearest{
				std::clamp(lamp.Position.X, minimum.X, maximum.X),
				std::clamp(lamp.Position.Y, minimum.Y, maximum.Y),
				std::clamp(lamp.Position.Z, minimum.Z, maximum.Z),
			};
			const float reach = std::max(lamp.Range, LampGlow::CELL_METRES);
			const float brightness = lamp.Colour.R + lamp.Colour.G + lamp.Colour.B;
			// A place that is no number fails the first test, a colour that is none the last.
			if (!((lamp.Position - nearest).MagnitudeSquared() < reach * reach) || !(lamp.Range > 0.0f) ||
				!(brightness > 0.0f))
				continue;
			if (lamp.ConeCosine > -1.0f) lamp.Direction = light.Direction.Unit();
			if (!(lamp.Direction.MagnitudeSquared() < 2.0f)) continue;
			wanted.push_back(lamp);
		}
		if (wanted.empty()) {
			Published.reset();
			return nullptr;
		}
		std::sort(wanted.begin(), wanted.end(), Before);

		if (Published == nullptr || !(minimum == Minimum)) {
			Held.clear();
			Sums.assign(LampGlow::COUNT, Steps{});
			Minimum = minimum;
		}
		gone.clear();
		came.clear();
		std::set_difference(
			Held.begin(), Held.end(), wanted.begin(), wanted.end(), std::back_inserter(gone), Before
		);
		std::set_difference(
			wanted.begin(), wanted.end(), Held.begin(), Held.end(), std::back_inserter(came), Before
		);
		if (Published != nullptr && Published->Minimum == minimum && gone.empty() && came.empty())
			return Published;
		// Beginning again is less work than taking most of them out.
		if (gone.size() + came.size() > wanted.size()) {
			Sums.assign(LampGlow::COUNT, Steps{});
			gone.clear();
			came = wanted;
		}
		ENGINE_DELTA_ROWS("render.lights.glow.build", wanted.size(), came.size());
		for (const Lamp &lamp : gone)
			Add(lamp, -1);
		for (const Lamp &lamp : came)
			Add(lamp, 1);
		Held = wanted;

		auto glow = std::make_shared<LampGlow>();
		glow->Minimum = minimum;
		glow->Light.resize(LampGlow::COUNT);
		uint64_t signature = scene::MixSignature(0x6c616d70676c6f77ull, LampGlow::COUNT);
		for (const float lane : {minimum.X, minimum.Y, minimum.Z})
			signature = scene::MixSignature(signature, std::bit_cast<uint32_t>(lane));
		for (size_t index = 0; index < Sums.size(); ++index) {
			const Steps &sum = Sums[index];
			glow->Light[index] = PackLight(
				{float(sum[0]) / LIGHT_STEPS, float(sum[1]) / LIGHT_STEPS, float(sum[2]) / LIGHT_STEPS}
			);
			signature = scene::MixSignature(signature, glow->Light[index]);
		}
		glow->Signature = scene::NonzeroSignature(signature);
		Published = std::move(glow);
		return Published;
	}
}
