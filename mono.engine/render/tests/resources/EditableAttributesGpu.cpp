// Real-device proof that an editable mesh's free channels reach a ShaderScript.

#include "../RenderFixture.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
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
		CHECK(afterBody >= size_t(BODY_VERTICES) * 16);

		const assets::MeshData small = Quad(true);
		REQUIRE(table.Add(core::Name("channels.small"), small));
		REQUIRE(table.Flush());
		const size_t smallBytes = table.UploadedAttributeBytes() - afterBody;
		// Its records and the rows: two rows of four words after the count and
		// the value start.
		CHECK(smallBytes == small.Vertices.size() * 16 + (2 + 2 * 4) * 4);

		// A patch sends the patched records alone.
		const std::array<float, 4> value{0.5f, 0.5f, 0.5f, 1.0f};
		render::MeshVertexPatch patch;
		patch.First = 1;
		patch.Count = 1;
		patch.Attributes[2] = value;
		REQUIRE(table.Patch(core::Name("channels.small"), patch));
		const size_t beforePatch = table.UploadedAttributeBytes();
		REQUIRE(table.Flush());
		CHECK(table.UploadedAttributeBytes() - beforePatch == 16);
		table.Shutdown();
	}
}

TEST_CASE(
	"a painted mesh is drawn at once in the colours of its vertices", "[render][gpu][editable-attributes][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();

	// A strip of quads from red on the left to blue on the right, each triangle another colour.
	constexpr int QUADS = 24;
	const auto strip = [](bool painted, float alpha) {
		scene::EditableMesh mesh;
		for (int column = 0; column <= QUADS; ++column) {
			const float along = float(column) / QUADS;
			for (const float up : {-0.5f, 0.5f}) {
				mesh.Positions.push_back({along - 0.5f, up, 0.0f});
				mesh.Normals.push_back({0.0f, 0.0f, 1.0f});
				mesh.UVs.push_back({along, up});
				mesh.Colours.push_back(
					painted ? core::Color3{1.0f - along, 0.0f, along} : core::Color3{1.0f, 1.0f, 1.0f}
				);
				mesh.Alphas.push_back(alpha);
			}
		}
		for (uint32_t at = 0; at < QUADS * 2; at += 2)
			for (const uint32_t corner : {0u, 2u, 1u, 1u, 2u, 3u})
				mesh.Indices.push_back(at + corner);
		return render::BuildMeshData(mesh);
	};
	const assets::MeshData painted = strip(true, 0.0f);
	REQUIRE(painted.Submeshes.size() > QUADS);
	REQUIRE(fixture.Render.AddMesh(core::Name("paint.white"), strip(false, 0.0f)));
	REQUIRE(fixture.Render.AddMesh(core::Name("paint.painted"), painted));
	REQUIRE(fixture.Render.AddMesh(core::Name("paint.clear"), strip(true, 0.4f)));

	std::array<scene::DrawInstance, 3> instances;
	for (size_t at = 0; at < instances.size(); ++at) {
		instances[at].Source = at + 1;
		instances[at].Frame.Position = {0.0f, 1.2f - 1.2f * float(at), -3.0f};
		instances[at].HalfExtent = {1.5f, 0.5f, 0.01f};
		instances[at].Tint = {1.0f, 1.0f, 1.0f};
	}
	// The tint of a part is laid over its paint.
	instances[2].Tint = {0.0f, 1.0f, 1.0f};
	render::SceneTarget target{96, 96};
	render::View view;
	view.World = 4412;
	view.WorldName = core::Name("paint.world");
	view.Target = &target;
	view.Instances = instances;
	render::OverlayImage overlay;
	const auto draw = [&](const char *mesh) {
		for (auto &instance : instances)
			instance.Mesh = core::Name(mesh);
		view.Damage.Objects = true;
		return fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).DrawCalls;
	};

	const uint32_t white = draw("paint.white");
	CHECK(draw("paint.painted") == white);
	const CapturedImage image = CaptureResource(
		fixture.Render, core::Name("tonemapped"), 0, target.Width, target.Height, ImageFormat::Bgra8Unorm
	);
	// @param channel 0 for red, 2 for blue.
	const auto at = [&](uint32_t x, uint32_t y, size_t channel) {
		return std::to_integer<int>(
			image.Bytes[size_t(y) * image.RowStrideBytes + size_t(x) * 4 + 2 - channel]
		);
	};
	const uint32_t middle = target.Height / 2;
	// The colour goes from one side to the other without a step back.
	int stepsBack = 0;
	for (uint32_t x = 28; x < 68; ++x)
		stepsBack +=
			at(x + 1, middle, 0) > at(x, middle, 0) + 2 || at(x + 1, middle, 2) + 2 < at(x, middle, 2);
	CHECK(stepsBack == 0);
	CHECK(at(27, middle, 0) > at(27, middle, 2) + 60);
	CHECK(at(68, middle, 2) > at(68, middle, 0) + 60);
	const uint32_t low = middle + 26;
	CHECK(at(27, low, 0) < 40);
	CHECK(at(68, low, 2) > at(68, low, 0) + 60);

	// A see-through one still has a draw for each colour.
	CHECK(draw("paint.clear") > white);
}
