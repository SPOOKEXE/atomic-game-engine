#include "CrownLook.hpp"

#include <engine/vegetation/Growth.hpp>
#include <engine/vegetation/Placement.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace engine::vegetation {
	namespace {
		using core::Color3;
		using core::Vector3;

		// The `CrownShade` that the numbers in `terrain-woods.glsl` were measured with.
		constexpr float SHADE = 0.45f;
		// `FOLIAGE_LEAF_SHADE` of the renderer: leaves stand in every way.
		constexpr float LEAF_SHADE = 0.5f;
		// How high the eye and the sun stand, as sines.
		constexpr float EYE = 0.42f, SUN = 0.64f;

		// The ball of even leaves that the renderer takes a crown for, `FoliageCrownOf` there.
		struct Ball {
			Vector3 Centre, Half;
			// Square metres of leaves in a cubic one, seen from one side.
			float Dense = 0.0f;
		};

		float Ramp3(float from, float to, float at) {
			const float t = std::clamp((at - from) / (to - from), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		// `CrownSpan` of `crown-shade.glsl`.
		float SpanOf(const Vector3 &point, const Vector3 &towards) {
			const float square = towards.Dot(towards), along = point.Dot(towards);
			const float outside = point.Dot(point) - 1.0f;
			const float reach = std::sqrt(std::max(along * along - square * outside, 0.0f));
			return (outside > 0.0f ? (along < 0.0f ? 2.0f * reach : 0.0f) : reach - along) / square;
		}

		Ball BallOf(const PlantMesh &mesh) {
			// Every so many triangles are enough. Odd, as a leaf has one for each of its sides.
			const size_t step = std::max<size_t>(mesh.Triangles() / 1500, 1) | 1;
			Ball ball;
			float area = 0.0f;
			Vector3 sum, squares;
			for (size_t at = 0; at + 2 < mesh.Indices.size(); at += 3 * step) {
				const PlantVertex &a = mesh.Vertices[mesh.Indices[at]],
								  &b = mesh.Vertices[mesh.Indices[at + 1]],
								  &c = mesh.Vertices[mesh.Indices[at + 2]];
				const Vector3 place = (a.Position + b.Position + c.Position) / 3.0f;
				const float own = (b.Position - a.Position).Cross(c.Position - a.Position).Magnitude() *
								  FillOf(a.Cut) * (a.Tissue == PlantTissue::Wood ? 0.5f : 0.25f);
				area += own;
				sum = sum + place * own;
				squares = squares + place * place * own;
			}
			if (area <= 0.0f) return ball;
			ball.Centre = sum / area;
			const Vector3 spread = squares / area - ball.Centre * ball.Centre;
			const auto half = [](float square) {
				return std::max(std::sqrt(std::max(5.0f * square, 0.0f)), 0.02f);
			};
			ball.Half = {half(spread.X), half(spread.Y), half(spread.Z)};
			ball.Dense = area * float(step) * LEAF_SHADE /
						 (4.0f / 3.0f * std::numbers::pi_v<float> * ball.Half.X * ball.Half.Y * ball.Half.Z);
			return ball;
		}

		// One point of a small picture of a crown.
		struct Pixel {
			float Near = -1e9f;
			uint32_t Triangle = 0;
			float Second = 0.0f, Third = 0.0f;
		};

		// What an eye sees of it, for each colour: the mean of a small picture, as leaves hide each other in
		// clumps that no haze has.
		//
		// @param turn Which way the eye looks, in radians.
		Color3 SeenOf(const PlantMesh &mesh, float through, float turn) {
			const Ball ball = BallOf(mesh);
			Color3 seen{0.0f, 0.0f, 0.0f};
			if (ball.Dense <= 0.0f) return seen;
			const float flat = std::sqrt(1.0f - EYE * EYE), low = std::sqrt(1.0f - SUN * SUN);
			const Vector3 to{flat * std::cos(turn), EYE, flat * std::sin(turn)};
			const Vector3 right = Vector3{0.0f, 1.0f, 0.0f}.Cross(to).Unit(), up = to.Cross(right);
			constexpr int WIDE = 96, HIGH = 96;
			const float scale = float(WIDE) / (2.6f * std::max(ball.Half.X, ball.Half.Z));
			std::vector<Pixel> pixels(size_t(WIDE) * HIGH);
			float top = -1e9f, highest = -1e9f;
			struct Corner {
				float X, Y, Near;
			};
			std::vector<Corner> corners;
			corners.reserve(mesh.Vertices.size());
			for (const PlantVertex &vertex : mesh.Vertices) {
				const Vector3 at = vertex.Position - ball.Centre;
				corners.push_back({at.Dot(right) * scale + 0.5f * WIDE, at.Dot(up) * scale, at.Dot(to)});
				top = std::max(top, vertex.Position.Y);
				highest = std::max(highest, corners.back().Y);
			}
			// A tall tree shows no more than its upper part.
			for (Corner &corner : corners)
				corner.Y += float(HIGH) - highest;
			for (size_t at = 0; at + 2 < mesh.Indices.size(); at += 3) {
				const Corner &a = corners[mesh.Indices[at]], &b = corners[mesh.Indices[at + 1]],
							 &c = corners[mesh.Indices[at + 2]];
				const float area = (b.X - a.X) * (c.Y - a.Y) - (c.X - a.X) * (b.Y - a.Y);
				if (area <= 1e-6f) continue;
				const float fill = FillOf(mesh.Vertices[mesh.Indices[at]].Cut);
				const int left = std::max(int(std::ceil(std::min({a.X, b.X, c.X}))), 0),
						  last = std::min(int(std::floor(std::max({a.X, b.X, c.X}))), WIDE - 1),
						  under = std::max(int(std::ceil(std::min({a.Y, b.Y, c.Y}))), 0),
						  over = std::min(int(std::floor(std::max({a.Y, b.Y, c.Y}))), HIGH - 1);
				for (int y = under; y <= over; ++y)
					for (int x = left; x <= last; ++x) {
						const float px = float(x) - a.X, py = float(y) - a.Y;
						const float second = (px * (c.Y - a.Y) - (c.X - a.X) * py) / area,
									third = ((b.X - a.X) * py - px * (b.Y - a.Y)) / area;
						if (second < 0.0f || third < 0.0f || second + third > 1.0f) continue;
						// The holes of a spray are not in its triangles.
						if (fill < 1.0f) {
							uint32_t hash = uint32_t(at) * 2654435761u ^ uint32_t(x) * 1597334677u ^
											uint32_t(y) * 3812015801u;
							hash = (hash ^ (hash >> 15)) * 2246822519u;
							if (float((hash ^ (hash >> 13)) >> 8) >= fill * 16777216.0f) continue;
						}
						const float near = a.Near + second * (b.Near - a.Near) + third * (c.Near - a.Near);
						Pixel &pixel = pixels[size_t(y) * WIDE + size_t(x)];
						if (near > pixel.Near) pixel = {near, uint32_t(at), second, third};
					}
			}
			// The next crown hides what lies deeper.
			const float lowest = top - 1.5f * ball.Half.X;
			float whole = 0.0f;
			for (const Pixel &pixel : pixels) {
				if (pixel.Near < -1e8f) continue;
				const PlantVertex &a = mesh.Vertices[mesh.Indices[pixel.Triangle]],
								  &b = mesh.Vertices[mesh.Indices[pixel.Triangle + 1]],
								  &c = mesh.Vertices[mesh.Indices[pixel.Triangle + 2]];
				const float first = 1.0f - pixel.Second - pixel.Third;
				const Vector3 place =
					a.Position * first + b.Position * pixel.Second + c.Position * pixel.Third;
				if (place.Y < lowest) continue;
				const Vector3 normal =
					(a.Normal * first + b.Normal * pixel.Second + c.Normal * pixel.Third).Unit();
				const float open =
					a.Occlusion * first + b.Occlusion * pixel.Second + c.Occlusion * pixel.Third;
				const bool wood = a.Tissue == PlantTissue::Wood;
				// As `CrownLight` and `ClumpSun` have it.
				const Vector3 point = (place - ball.Centre) / ball.Half;
				const float dense = ball.Dense * SHADE;
				const auto left = [&](const Vector3 &way) {
					return wood ? 1.0f : std::exp(-dense * SpanOf(point, way / ball.Half));
				};
				const float around = 0.20f * left({0.0f, 1.0f, 0.0f}) + 0.12f * left({0.0f, -1.0f, 0.0f}) +
									 0.17f * (left({0.94f, 0.34f, 0.0f}) + left({-0.94f, 0.34f, 0.0f}) +
											  left({0.0f, 0.34f, 0.94f}) + left({0.0f, 0.34f, -0.94f}));
				const float clump = wood ? 1.0f : 0.12f + 1.48f * Ramp3(0.2f, 0.85f, open);
				float sun = 0.0f;
				for (const float side : {1.0f, -1.0f}) {
					const Vector3 way{side * low * std::cos(turn), SUN, side * low * std::sin(turn)};
					const float faced = normal.Dot(way);
					sun += 0.5f * std::max(faced, wood ? 0.0f : -through * faced) *
						   std::min(left(way) * clump, 1.0f);
				}
				// A clear day's sky sends a level surface about a third of what the sun sends one that faces
				// it.
				seen = seen + (a.Colour * first + b.Colour * pixel.Second + c.Colour * pixel.Third) *
								  (0.36f * std::min(open, around) + sun);
				whole += 1.0f;
			}
			return whole > 0.0f ? seen * (1.0f / whole) : seen;
		}
	}

	Color3 CrownLook(const SpeciesRecipe &recipe, uint64_t seed, float season) {
		// Of the six that there are: the older one is, the more it shades itself.
		constexpr std::array<uint32_t, 3> VARIANTS{1, 3, 5};
		Color3 seen{0.0f, 0.0f, 0.0f};
		// Two species of two planets may have one name, and then one of them gets another for the sake of the
		// other. That is no reason to look different.
		SpeciesRecipe nameless = recipe;
		nameless.Name.clear();
		for (const uint32_t variant : VARIANTS)
			seen = seen + SeenOf(
							  GrowPlant(nameless, VariantRequest(nameless, seed, variant, season)).Levels[0],
							  recipe.Translucency,
							  2.1f * float(variant)
						  ) * (1.0f / float(VARIANTS.size()));
		// Plants are tinted until this is the green that they are to have.
		const Color3 mean = SeenLeaves(recipe);
		const auto beside = [](float crown, float leaf) {
			return std::clamp(crown / std::max(leaf, 0.004f), 0.1f, 8.0f);
		};
		return {beside(seen.R, mean.R), beside(seen.G, mean.G), beside(seen.B, mean.B)};
	}
}
