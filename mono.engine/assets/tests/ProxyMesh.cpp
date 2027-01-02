// Many placed meshes made into one: what it keeps, what it drops, and what its
// picture shows.

#include <engine/assets/Builtin.hpp>
#include <engine/assets/ProxyMesh.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

TEST_SUITE_ID("engine.assets.proxymesh")

using namespace engine::assets;
using engine::core::CFrame;
using engine::core::Vector3;

namespace {
	TextureData Checks(uint32_t side, bool holes) {
		TextureData out;
		out.Width = out.Height = side;
		out.Format = TextureFormat::RGBA8;
		for (uint32_t y = 0; y < side; ++y)
			for (uint32_t x = 0; x < side; ++x) {
				const bool on = (x * 2 / side + y * 2 / side) % 2 == 0;
				const uint8_t red = on ? 255 : 0, alpha = on || !holes ? 255 : 0;
				for (const uint8_t channel : {red, uint8_t(0), uint8_t(255 - red), alpha})
					out.Pixels.push_back(std::byte(channel));
			}
		return out;
	}

	// The texel under a corner blend of one triangle of the result.
	std::array<uint8_t, 4> At(const ProxyMesh &proxy, size_t triangle, std::array<float, 3> blend) {
		float u = 0.0f, v = 0.0f;
		for (size_t corner = 0; corner < 3; ++corner) {
			const MeshVertex &vertex = proxy.Mesh.Vertices[proxy.Mesh.Indices[triangle * 3 + corner]];
			u += vertex.TexCoord[0] * blend[corner];
			v += vertex.TexCoord[1] * blend[corner];
		}
		const TextureData &image = proxy.Picture;
		const size_t at =
			(size_t(v * float(image.Height)) * image.Width + size_t(u * float(image.Width))) * 4;
		return {
			uint8_t(image.Pixels[at]),
			uint8_t(image.Pixels[at + 1]),
			uint8_t(image.Pixels[at + 2]),
			uint8_t(image.Pixels[at + 3])
		};
	}
}

TEST_CASE("a street of houses becomes one mesh with one picture", "[assets][proxy]") {
	const MeshData box = MakeBuiltin(BuiltinMesh::Cube), ball = MakeBuiltin(BuiltinMesh::Sphere);
	const TextureData checks = Checks(64, false);
	std::vector<ProxyPiece> pieces;
	for (int house = 0; house < 40; ++house) {
		ProxyPiece walls;
		walls.Mesh = &box;
		walls.Frame = CFrame(Vector3{float(house) * 12.0f, 4.0f, 0.0f});
		walls.Scale = {8.0f, 8.0f, 8.0f};
		walls.Textures = {&checks};
		pieces.push_back(walls);
		ProxyPiece knob = walls;
		knob.Scale = {0.1f, 0.1f, 0.1f};
		pieces.push_back(knob);
	}
	ProxyPiece dome;
	dome.Mesh = &ball;
	dome.Scale = {20.0f, 20.0f, 20.0f};
	dome.Colour = {0.5f, 0.25f, 0.0f};
	pieces.push_back(dome);

	ProxyOptions options;
	options.MaximumTriangles = 700;
	ProxyMesh proxy;
	REQUIRE(BuildProxyMesh(pieces, options, "town.atex", proxy));
	CHECK(proxy.Pieces == 41);
	CHECK(proxy.LeftOut == 40);
	CHECK(proxy.Mesh.Indices.size() / 3 <= options.MaximumTriangles);
	// Every wall is still whole, as two triangles over four corners of its own.
	CHECK(proxy.Mesh.Indices.size() / 3 >= 40 * 12);
	REQUIRE(proxy.Mesh.Submeshes.size() == 1);
	CHECK(proxy.Mesh.Submeshes[0].Texture == "town.atex");
	CHECK_FALSE(proxy.HasHoles);
	CHECK(proxy.Mesh.Minimum.X == Catch::Approx(-10.0f).margin(0.5f));
	CHECK(proxy.Mesh.Maximum.X == Catch::Approx(39 * 12.0f + 4.0f));

	// Forty equal houses are painted once: the picture is no larger than for two.
	ProxyMesh two;
	REQUIRE(BuildProxyMesh(std::span(pieces).first(3), options, "town.atex", two));
	ProxyMesh forty;
	REQUIRE(BuildProxyMesh(std::span(pieces).first(80), options, "town.atex", forty));
	CHECK(forty.Picture.Width == two.Picture.Width);

	// Its walls show the checks, red and blue by quarter of the wall.
	size_t red = 0, blue = 0;
	for (size_t triangle = 0; triangle < 12; ++triangle)
		for (const std::array<float, 3> blend :
			 {std::array{0.6f, 0.2f, 0.2f}, std::array{0.2f, 0.6f, 0.2f}}) {
			const auto texel = At(two, triangle, blend);
			CHECK(int(texel[3]) == 255);
			red += texel[0] > 200 && texel[2] < 60;
			blue += texel[2] > 200 && texel[0] < 60;
		}
	CHECK(red + blue >= 20);
	CHECK(red >= 6);
	CHECK(blue >= 6);

	// The same input makes the same bytes.
	ProxyMesh again;
	REQUIRE(BuildProxyMesh(pieces, options, "town.atex", again));
	CHECK(again.Picture.Pixels == proxy.Picture.Pixels);
	CHECK(again.Mesh.Indices == proxy.Mesh.Indices);
}

TEST_CASE("a proxy's picture says what the shader would", "[assets][proxy]") {
	const MeshData box = MakeBuiltin(BuiltinMesh::Cube);
	const TextureData holes = Checks(64, true);
	ProxyPiece piece;
	piece.Mesh = &box;
	piece.Scale = {8.0f, 8.0f, 8.0f};
	piece.Textures = {&holes};
	piece.Colour = {0.0f, 1.0f, 0.0f};

	// Alpha as holes: half of every wall is open, and stays half in every mip that
	// has more than one texel a check.
	piece.Alpha = ProxyAlpha::Cutout;
	piece.Colour = {1.0f, 1.0f, 1.0f};
	ProxyMesh cut;
	REQUIRE(BuildProxyMesh({&piece, 1}, {}, "a", cut));
	CHECK(cut.HasHoles);
	size_t open = 0, shut = 0;
	for (size_t triangle = 0; triangle < 12; ++triangle)
		for (const std::array<float, 3> blend : {std::array{0.6f, 0.2f, 0.2f}, std::array{0.2f, 0.6f, 0.2f}})
			++(At(cut, triangle, blend)[3] < 128 ? open : shut);
	CHECK(open >= 6);
	CHECK(shut >= 6);

	// Alpha as an overlay: the part's own colour is where the texture is not.
	piece.Alpha = ProxyAlpha::Overlay;
	piece.Colour = {1.0f, 0.0f, 0.0f};
	piece.Surface = {0.0f, 0.0f, 0.0f};
	ProxyMesh over;
	REQUIRE(BuildProxyMesh({&piece, 1}, {}, "a", over));
	CHECK_FALSE(over.HasHoles);
	bool bare = false, dark = false;
	for (size_t triangle = 0; triangle < 12; ++triangle)
		for (const std::array<float, 3> blend :
			 {std::array{0.6f, 0.2f, 0.2f}, std::array{0.2f, 0.6f, 0.2f}}) {
			const auto texel = At(over, triangle, blend);
			bare |= texel[0] > 250;
			dark |= texel[0] < 5;
		}
	CHECK(bare);
	CHECK(dark);

	// Nothing to draw is said, not made up.
	ProxyMesh none;
	CHECK_FALSE(BuildProxyMesh({}, {}, "a", none));
	ProxyOptions huge;
	huge.SmallestPiece = 100.0f;
	CHECK_FALSE(BuildProxyMesh({&piece, 1}, huge, "a", none));
	CHECK(none.LeftOut == 1);
}
