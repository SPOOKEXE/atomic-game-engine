// Real-device proof that an editable mesh's free channels reach a ShaderScript.

#include "../RenderFixture.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <span>

TEST_SUITE_ID("engine.render.editableattributesgpu")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	assets::MeshData Quad(bool channel) {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
			{{0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
			{{0.5f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
			{{-0.5f, 0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		if (channel) mesh.Attributes[2].assign(4, {0.0f, 1.0f, 0.0f, 1.0f});
		mesh.ComputeBounds();
		return mesh;
	}

	// Red and green of the centre pixel of an RGBA8 capture.
	std::array<int, 2> Centre(const CapturedImage &image) {
		const size_t at = (image.Height / 2) * image.RowStrideBytes + (image.Width / 2) * 4;
		return {std::to_integer<int>(image.Bytes[at]), std::to_integer<int>(image.Bytes[at + 1])};
	}
}

// One device draws through the renderer and then uploads through a table of its own.
TEST_CASE("editable mesh attribute channels reach the device", "[render][gpu][editable-attributes][.]") {
	FixtureDevice fixture;
	fixture.Initialise();

	// A ShaderScript reads the channel a mesh carries, and zeros where it has none.
	{
		render::ShaderCompiler compiler;
		const auto compiled = compiler.Compile(
			"#version 450\nlayout(location = 13) in vec4 inAttribute2;\nlayout(location = 0) out vec4 "
			"colour;\n"
			"void main() { colour = vec4(inAttribute2.rgb * 4.0, 1.0); }\n",
			render::ShaderStage::Fragment,
			"channels.frag"
		);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		const core::Name shader("channels.shader");
		REQUIRE(fixture.Render.AddShader(shader, compiled.SpirV));
		REQUIRE(fixture.Render.AddMesh(core::Name("channels.plain"), Quad(false)));
		REQUIRE(fixture.Render.AddMesh(core::Name("channels.carrying"), Quad(true)));

		scene::DrawInstance instance;
		instance.Source = 1;
		instance.Frame.Position = {0.0f, 0.0f, -2.0f};
		instance.HalfExtent = {2.0f, 2.0f, 0.01f};
		instance.Tint = {1.0f, 1.0f, 1.0f};
		instance.CastShadow = false;
		instance.Shader = shader;
		render::SceneTarget target{33, 25};
		render::View view;
		view.World = 4411;
		view.WorldName = core::Name("channels.world");
		view.Target = &target;
		view.Instances = std::span(&instance, 1);
		render::OverlayImage overlay;
		const auto draw = [&](const char *mesh) {
			instance.Mesh = core::Name(mesh);
			view.Damage.Objects = true;
			fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			return Centre(CaptureResource(
				fixture.Render,
				core::Name("tonemapped"),
				0,
				target.Width,
				target.Height,
				ImageFormat::Rgba8Unorm
			));
		};

		const auto carrying = draw("channels.carrying");
		CHECK(carrying[1] > 128);
		CHECK(carrying[0] < 32);
		// A mesh with no channels reads zeros through the same shader.
		const auto plain = draw("channels.plain");
		CHECK(plain[1] < 32);

		// One arriving after the first upload is sent on its own, through
		// rewritten rows: a vertex with no row would read zero.
		REQUIRE(fixture.Render.AddMesh(core::Name("channels.later"), Quad(true)));
		CHECK(draw("channels.later")[1] > 128);
		CHECK(draw("channels.carrying")[1] > 128);
	}

	// A mesh with channels sends its own records, not every resident mesh's.
	{
		render::MeshTable table;
		REQUIRE(table.Initialise(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)));

		// A strip as large as a character body, then a small mesh beside it.
		assets::MeshData body;
		constexpr uint32_t BODY_VERTICES = 60'000;
		for (uint32_t vertex = 0; vertex < BODY_VERTICES; vertex++)
			body.Vertices.push_back(
				{{float(vertex % 2), float(vertex / 2), 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}}
			);
		for (uint32_t vertex = 0; vertex + 2 < BODY_VERTICES; vertex++)
			body.Indices.insert(body.Indices.end(), {vertex, vertex + 1, vertex + 2});
		body.Attributes[0].assign(BODY_VERTICES, {1.0f, 2.0f, 3.0f, 4.0f});
		body.ComputeBounds();
		REQUIRE(table.Add(core::Name("channels.body"), body));
		REQUIRE(table.Flush());
		const size_t afterBody = table.UploadedAttributeBytes();
		CHECK(afterBody >= size_t(BODY_VERTICES) * 64);

		const assets::MeshData small = Quad(true);
		REQUIRE(table.Add(core::Name("channels.small"), small));
		REQUIRE(table.Flush());
		const size_t smallBytes = table.UploadedAttributeBytes() - afterBody;
		// Its records and the rows: two rows of four words after the count and
		// the value start.
		CHECK(smallBytes == small.Vertices.size() * 64 + (2 + 2 * 4) * 4);

		// A patch sends the patched records alone.
		const std::array<float, 4> value{0.5f, 0.5f, 0.5f, 1.0f};
		render::MeshVertexPatch patch;
		patch.First = 1;
		patch.Count = 1;
		patch.Attributes[2] = value;
		REQUIRE(table.Patch(core::Name("channels.small"), patch));
		const size_t beforePatch = table.UploadedAttributeBytes();
		REQUIRE(table.Flush());
		CHECK(table.UploadedAttributeBytes() - beforePatch == 64);
		table.Shutdown();
	}
}
