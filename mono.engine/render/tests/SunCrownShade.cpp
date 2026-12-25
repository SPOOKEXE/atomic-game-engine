// How much shade a crown of loose leaves throws on the ground in the sun's three maps.
// A leaf is smaller than a texel there and stands beside an empty one, so a map that is
// filtered before it is compared loses it. What is right comes from the leaves themselves.

#include "RenderTypes.hpp"
#include "StageFixture.hpp"

#include <engine/graph/Shadow.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.suncrownshade")

namespace {
	constexpr uint32_t WIDTH = 960, HEIGHT = 200;
	constexpr float WORLD = 8000.0f;

	// The crowns stand in a row across the light. All lengths are in texels of the map.
	constexpr int CROWNS = 8, LEAVES = 260;
	constexpr float APART = 10.0f, CROWN = 4.0f, HIGH = 14.0f, LEAF = 0.6f;

	using Leaf = std::array<core::Vector3, 4>;

	// Leaves that lie every way, the same ones in each run.
	std::vector<Leaf> Wood() {
		uint32_t state = 77;
		const auto next = [&] {
			state = state * 1664525u + 1013904223u;
			return float(state >> 8) / float(1u << 24) * 2.0f - 1.0f;
		};
		const auto inBall = [&] {
			for (;;) {
				const core::Vector3 at{next(), next(), next()};
				if (at.Dot(at) <= 1.0f && at.Dot(at) > 0.01f) return at;
			}
		};
		std::vector<Leaf> leaves;
		for (int crown = 0; crown < CROWNS; ++crown)
			for (int leaf = 0; leaf < LEAVES; ++leaf) {
				const core::Vector3 middle = inBall() * CROWN;
				const core::Vector3 one = inBall().Unit(), two = one.Cross(inBall()).Unit();
				const core::Vector3 a = one * (LEAF * 0.5f), b = two * (LEAF * 0.5f);
				const core::Vector3 at =
					middle + core::Vector3{(float(crown) - (CROWNS - 1) * 0.5f) * APART, HIGH, 0.0f};
				leaves.push_back({at - a - b, at + a - b, at + a + b, at - a + b});
			}
		return leaves;
	}

	// Both sides of every leaf, since a map keeps the sides that face away from the sun.
	assets::MeshData WoodMesh(const std::vector<Leaf> &leaves) {
		assets::MeshData mesh;
		for (const Leaf &leaf : leaves) {
			const core::Vector3 normal = (leaf[1] - leaf[0]).Cross(leaf[3] - leaf[0]).Unit();
			const auto first = uint32_t(mesh.Vertices.size());
			for (const core::Vector3 &corner : leaf)
				mesh.Vertices.push_back(
					{{corner.X, corner.Y, corner.Z}, {normal.X, normal.Y, normal.Z}, {0, 0}}
				);
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u, 2u, 1u, 0u, 3u, 2u, 0u})
				mesh.Indices.push_back(first + index);
		}
		mesh.ComputeBounds();
		return mesh;
	}

	// The shade of the leaves on the floor, in cells of a twentieth of a texel.
	struct Shade {
		static constexpr int FINE = 20, ALONG = int(CROWNS * APART) + 20, ACROSS = 24;
		std::vector<uint8_t> Cells = std::vector<uint8_t>(size_t(ALONG * FINE) * (ACROSS * FINE));

		// Where the light through a place meets the floor, with the middle of the shade at 0.
		static core::Vector3 Fall(core::Vector3 at, core::Vector3 toSun) {
			const core::Vector3 middle = toSun * (-HIGH / toSun.Y);
			return at - toSun * (at.Y / toSun.Y) - core::Vector3{middle.X, 0.0f, middle.Z};
		}

		size_t Cell(int x, int z) const {
			return size_t(z) * (ALONG * FINE) + size_t(x);
		}

		Shade(const std::vector<Leaf> &leaves, core::Vector3 toSun) {
			for (const Leaf &leaf : leaves) {
				const core::Vector3 corner = Fall(leaf[0], toSun), a = Fall(leaf[1], toSun) - corner,
									b = Fall(leaf[3], toSun) - corner;
				const float area = a.X * b.Z - a.Z * b.X;
				if (std::abs(area) < 1e-6f) continue;
				const float x0 = corner.X + std::min(a.X, 0.0f) + std::min(b.X, 0.0f),
							x1 = corner.X + std::max(a.X, 0.0f) + std::max(b.X, 0.0f),
							z0 = corner.Z + std::min(a.Z, 0.0f) + std::min(b.Z, 0.0f),
							z1 = corner.Z + std::max(a.Z, 0.0f) + std::max(b.Z, 0.0f);
				const auto cell = [](float at, int size) {
					return std::clamp(int(std::floor((at + float(size) * 0.5f) * FINE)), 0, size * FINE - 1);
				};
				for (int z = cell(z0, ACROSS); z <= cell(z1, ACROSS); ++z)
					for (int x = cell(x0, ALONG); x <= cell(x1, ALONG); ++x) {
						const float px = (float(x) + 0.5f) / FINE - ALONG * 0.5f - corner.X,
									pz = (float(z) + 0.5f) / FINE - ACROSS * 0.5f - corner.Z;
						const float s = (px * b.Z - pz * b.X) / area, t = (a.X * pz - a.Z * px) / area;
						if (s >= 0.0f && s <= 1.0f && t >= 0.0f && t <= 1.0f) Cells[Cell(x, z)] = 1;
					}
			}
		}

		// Whether a place on the floor is in shade, or -1 where nobody looked.
		int At(core::Vector3 fallen) const {
			const int x = int(std::floor((fallen.X + ALONG * 0.5f) * FINE)),
					  z = int(std::floor((fallen.Z + ACROSS * 0.5f) * FINE));
			if (x < 0 || z < 0 || x >= ALONG * FINE || z >= ACROSS * FINE) return -1;
			return Cells[Cell(x, z)];
		}
	};
}

TEST_CASE("a crown throws as much shade as its leaves in every map of the sun", "[render][shadow][gpu]") {
	const std::vector<Leaf> leaves = Wood();
	const assets::MeshData mesh = WoodMesh(leaves);
	const core::Vector3 low{mesh.Minimum.X, mesh.Minimum.Y, mesh.Minimum.Z},
		high{mesh.Maximum.X, mesh.Maximum.Y, mesh.Maximum.Z};
	Stage stage(WIDTH, HEIGHT);
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("crown.leaves"), mesh));
	stage.Use(Raster());
	const auto put = [&](const char *name, core::Vector3 at, core::Vector3 half) {
		scene::DrawInstance row;
		row.Source = stage.Rows.size() + 1;
		if (name != nullptr) row.Mesh = core::Name(name);
		row.Texture = core::Name("stage.white");
		row.Frame.Position = at;
		row.HalfExtent = half;
		row.Tint = {0.6f, 0.6f, 0.6f};
		row.SpecularFactor = 0.0f;
		stage.Rows.push_back(row);
	};
	const float half = WORLD * std::sqrt(2.0f);
	const float wide = float(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION);
	const struct {
		const char *Name;
		float Texel, Away;
	} maps[] = {
		{"near", 2.0f * graph::DIRECTIONAL_SHADOW_REACH / float(SHADOW_RESOLUTION), 300.0f},
		{"middle", 2.0f * SUN_MIDDLE_REACH / wide, 300.0f},
		{"far", 2.0f * half / wide, 400.0f}
	};
	// Off the axes, so that no row of leaves lies along a row of the map.
	const float turn = 0.35f, sun = 50.0f * std::numbers::pi_v<float> / 180.0f;
	const core::Vector3 toSun =
		core::Vector3{std::sin(turn) * std::cos(sun), std::sin(sun), std::cos(turn) * std::cos(sun)}.Unit();
	const Shade truth(leaves, toSun);
	for (const auto &map : maps)
		// A floor with a far side is in the map too, and a sheet is not.
		for (const bool thick : {true, false}) {
			stage.Rows.clear();
			const float unit = map.Texel;
			put(nullptr, {0, -1, 0}, {WORLD, 1, WORLD});
			if (!thick) stage.Rows.back().CastShadow = false;
			// What the far map is fitted to stays the same.
			put(nullptr, {-WORLD + 1, 1, -WORLD + 1}, {1, 1, 1});
			put(nullptr, {WORLD - 1, 1, WORLD - 1}, {1, 1, 1});
			put("crown.leaves", (low + high) * (0.5f * unit), (high - low) * (0.5f * unit));
			const core::Vector3 fallen = toSun * (-HIGH / toSun.Y);
			const core::Vector3 aim = core::Vector3{fallen.X, 0.0f, fallen.Z} * unit;
			const float away = map.Away * unit;
			auto &view = stage.View;
			view.CameraFrame = core::CFrame::LookAt(aim + core::Vector3{0, 0.96f, -0.28f} * away, aim);
			view.Camera.FieldOfViewRadians = 2.0f * std::atan(10.0f / map.Away);
			view.Camera.NearPlane = away * 0.2f;
			view.Camera.FarPlane = away * 4.0f;
			view.Lighting.Direction = toSun * -1.0f;
			view.Lighting.Direct = {1.5f, 1.5f, 1.5f};
			const auto picture = [&](bool casts) {
				stage.Rows.back().CastShadow = casts;
				for (int frame = 0; frame < 3; ++frame)
					stage.Draw();
				return stage.Capture("image-export");
			};
			const HdrImage plain = picture(false), lit = picture(true);
			lit.Save(std::string("crown-shade-") + map.Name + (thick ? "-floor" : "-sheet"));
			const glm::mat4 back = glm::inverse(
				scene::ResolveCamera(view.CameraFrame, view.Camera, float(WIDTH) / HEIGHT).ViewProjection
			);
			const auto place = [&](float x, float y, float depth) {
				const glm::vec4 at = back * glm::vec4(x / WIDTH * 2 - 1, 1 - y / HEIGHT * 2, depth, 1.0f);
				return core::Vector3{at.x, at.y, at.z} * (1.0f / (at.w * unit));
			};
			double wanted = 0.0, found = 0.0;
			size_t soft = 0, looked = 0;
			for (uint32_t y = 0; y < HEIGHT; ++y)
				for (uint32_t x = 0; x < WIDTH; ++x) {
					const core::Vector3 from = place(float(x) + 0.5f, float(y) + 0.5f, 0.0f),
										way = place(float(x) + 0.5f, float(y) + 0.5f, 0.5f) - from;
					const int dark = truth.At(Shade::Fall(from - way * (from.Y / way.Y), toSun));
					if (dark < 0 || plain.At(x, y).x < 0.005f) continue;
					const float shade = 1.0f - lit.At(x, y).x / plain.At(x, y).x;
					wanted += dark;
					found += shade;
					++looked;
					soft += shade > 0.02f && shade < 0.98f;
				}
			INFO(
				map.Name << (thick ? " map, a thick floor" : " map, a sheet") << ": " << found / wanted
						 << " of the shade there should be, " << wanted / double(looked) << " of the ground, "
						 << double(soft) / double(looked) << " of it between light and dark"
			);
			CHECK(wanted > 10'000);
			CHECK(std::abs(found / wanted - 1.0) < 0.1);
		}
}
