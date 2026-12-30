// A compiled interface, as triangles.
//
// **The half of the interface pass a device is not needed for**, which is why
// it is a type of its own rather than a loop inside a recording function: quad
// generation, outline construction, batching by scissor and text layout are all
// arithmetic, and arithmetic found wrong here is arithmetic not found by looking
// at a screen.

#include <engine/core/Paths.hpp>
#include <engine/gui/ShapeGeometry.hpp>
#include <engine/gui/ShapedText.hpp>
#include <engine/render/interface/InterfaceMesh.hpp>
#include <engine/render/interface/ShapedGlyphAtlas.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <tuple>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.interfacemesh")
TEST_DEPENDS("engine.render.glyphatlas")

using Catch::Approx;
using engine::core::Rect;
using engine::core::Vector2;
using engine::render::GlyphAtlas;
using engine::render::InterfaceBatch;
using engine::render::InterfaceMesh;
using engine::render::InterfaceScissor;
using engine::render::ScissorFor;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		}
		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	engine::gui::DrawCommand Rectangle(float x, float y, float width, float height) {
		engine::gui::DrawCommand command;
		command.Kind = engine::gui::DrawKind::Rectangle;
		command.Bounds = Rect{Vector2{x, y}, Vector2{x + width, y + height}};
		command.Clip = Rect{Vector2{0.0f, 0.0f}, Vector2{800.0f, 600.0f}};
		return command;
	}

	engine::gui::FontPackage Package() {
		std::ifstream file(engine::core::Paths::Fonts() / "Inter.ttf", std::ios::binary | std::ios::ate);
		REQUIRE(file);
		const std::streamsize size = file.tellg();
		std::vector<std::byte> bytes(static_cast<size_t>(size));
		file.seekg(0);
		REQUIRE(file.read(reinterpret_cast<char *>(bytes.data()), size));
		engine::gui::FontPackage package;
		REQUIRE(package.Add(engine::core::Name("fonts/Inter.ttf"), engine::gui::FontFace::Regular, bytes));
		return package;
	}
}

TEST_CASE("an interface past 65,535 vertices keeps every quad", "[render][interfacemesh]") {
	// 20,000 quads is 80,000 vertices: past what a 16-bit index reaches, which a large node
	// canvas's grid and wires were. Every quad must still draw.
	GlyphAtlas atlas;
	engine::gui::DrawList list;
	constexpr size_t QUADS = 20000;
	for (size_t index = 0; index < QUADS; index++) {
		list.Commands.push_back(Rectangle(
			static_cast<float>(index % 400) * 2.0f, static_cast<float>(index / 400) * 2.0f, 1.0f, 1.0f
		));
	}
	InterfaceMesh mesh;
	mesh.Build(list, atlas);
	REQUIRE(mesh.Vertices().size() == QUADS * 4);
	REQUIRE(mesh.Indices().size() == QUADS * 6);
	CHECK(mesh.Indices().back() == QUADS * 4 - 1);
}

TEST_CASE("filled shapes become quads with alpha, rotation and rounded corners", "[render][interfacemesh]") {
	GlyphAtlas atlas;
	InterfaceMesh mesh;

	{
		engine::gui::DrawList list;
		list.Commands.push_back(Rectangle(10.0f, 20.0f, 100.0f, 50.0f));
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 4);
		REQUIRE(mesh.Indices().size() == 6);
		REQUIRE(mesh.Batches().size() == 1);
		CHECK(mesh.Vertices()[0].X == Approx(10.0f));
		CHECK(mesh.Vertices()[0].Y == Approx(20.0f));
		CHECK(mesh.Vertices()[2].X == Approx(110.0f));
		CHECK(mesh.Vertices()[2].Y == Approx(70.0f));
		CHECK(mesh.Batches()[0].IndexCount == 6);
		CHECK(mesh.Batches()[0].FirstCommand == 0);
		CHECK_FALSE(mesh.Batches()[0].Image.IsValid());
	}
	{
		// gui spells transparency Roblox's way round, 0 opaque; it is inverted once, here.
		engine::gui::DrawList list;
		auto opaque = Rectangle(0.0f, 0.0f, 10.0f, 10.0f);
		opaque.Transparency = 0.0f;
		auto invisible = opaque;
		invisible.Transparency = 1.0f;
		auto faint = opaque;
		faint.Transparency = 0.8f;
		list.Commands = {opaque, invisible, faint};
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 8);
		CHECK(mesh.Vertices()[0].A == 255);
		CHECK(mesh.Vertices()[4].A == 51);
	}
	{
		// A 100 x 20 rectangle centred at (50, 20), turned a quarter turn about its own centre:
		// ignoring the angle stays wide, and the wrong pivot moves it off centre.
		engine::gui::DrawList list;
		auto turned = Rectangle(0.0f, 10.0f, 100.0f, 20.0f);
		turned.Rotation = 90.0f;
		list.Commands.push_back(turned);
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 4);
		float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
		for (const auto &vertex : mesh.Vertices()) {
			minX = std::min(minX, vertex.X);
			maxX = std::max(maxX, vertex.X);
			minY = std::min(minY, vertex.Y);
			maxY = std::max(maxY, vertex.Y);
		}
		CHECK(maxX - minX == Approx(20.0f).margin(0.01f));
		CHECK(maxY - minY == Approx(100.0f).margin(0.01f));
		CHECK((minX + maxX) * 0.5f == Approx(50.0f).margin(0.01f));
		CHECK((minY + maxY) * 0.5f == Approx(20.0f).margin(0.01f));
	}
	{
		// Rounded fills and outlines tessellate their corners and stay inside the box plus the
		// outline's thickness.
		engine::gui::DrawList list;
		auto rounded = Rectangle(10.0f, 20.0f, 100.0f, 50.0f);
		rounded.CornerRadius = 12.0f;
		auto outline = rounded;
		outline.Kind = engine::gui::DrawKind::Outline;
		outline.Thickness = 3.0f;
		list.Commands = {rounded, outline};
		mesh.Build(list, atlas);
		CHECK(mesh.Vertices().size() > 20);
		CHECK(mesh.Indices().size() > 30);
		for (const auto &vertex : mesh.Vertices()) {
			CHECK(vertex.X >= 7.0f);
			CHECK(vertex.X <= 113.0f);
			CHECK(vertex.Y >= 17.0f);
			CHECK(vertex.Y <= 73.0f);
		}
	}
}

TEST_CASE(
	"an outline is triangles whose edges fade, and a square one is four quads", "[render][interfacemesh]"
) {
	GlyphAtlas atlas;
	const auto outlineFor = [&](float thickness, float radius, engine::gui::LineJoin join) {
		engine::gui::DrawList list;
		auto outline = Rectangle(0.0f, 0.0f, 100.0f, 60.0f);
		outline.Kind = engine::gui::DrawKind::Outline;
		outline.Thickness = thickness;
		outline.CornerRadius = radius;
		outline.Join = join;
		list.Commands.push_back(outline);
		InterfaceMesh mesh;
		mesh.Build(list, atlas);
		return std::pair{mesh.Vertices(), mesh.Indices().size()};
	};

	// Four quads, never a line primitive, whose width has no portable guarantee. A zero
	// thickness still draws at one pixel, since an invisible outline looks like a failed one.
	const auto [square, squareIndices] = outlineFor(2.0f, 0.0f, engine::gui::LineJoin::Round);
	CHECK(square.size() == 16);
	CHECK(squareIndices == 24);
	CHECK(outlineFor(0.0f, 0.0f, engine::gui::LineJoin::Round).first.size() == 16);
	CHECK(outlineFor(2.0f, 12.0f, engine::gui::LineJoin::Miter).first.size() == 16);

	// The closest the edge itself comes to the corner: where the distance inside passes zero,
	// halfway between a vertex one pixel outside and one a pixel inside.
	const auto reach = [](const std::vector<engine::render::InterfaceVertex> &vertices) {
		float outside = std::numeric_limits<float>::max(), inside = outside;
		for (const engine::render::InterfaceVertex &vertex : vertices) {
			float &best = vertex.Inside < 0.0f ? outside : inside;
			best = std::min(best, std::hypot(vertex.X + 1.0f, vertex.Y + 1.0f) - std::sqrt(2.0f));
		}
		return (outside + inside) * 0.5f;
	};

	// An arc of radius 12 comes within 12 * sqrt(2) - 12 of the corner, its chord 6 * sqrt(2).
	CHECK(
		reach(outlineFor(4.0f, 12.0f, engine::gui::LineJoin::Round).first) ==
		Approx(12.0f * std::sqrt(2.0f) - 12.0f).margin(0.1f)
	);
	// The chord's two ends are its only vertices, 12 along either side.
	for (const auto &vertex : outlineFor(4.0f, 12.0f, engine::gui::LineJoin::Bevel).first) {
		CHECK(vertex.X + vertex.Y >= 12.0f - 1.5f);
	}
}

TEST_CASE(
	"batches split on image, shader, collector, mask and group, and on clip only for an authored shader",
	"[render][interfacemesh]"
) {
	GlyphAtlas atlas;
	InterfaceMesh mesh;

	{
		// Each vertex carries its command's clip, so differently clipped commands share one
		// draw whose clip is their union.
		engine::gui::DrawList list;
		list.Commands.push_back(Rectangle(0.0f, 0.0f, 10.0f, 10.0f));
		list.Commands.push_back(Rectangle(20.0f, 0.0f, 10.0f, 10.0f));
		auto clipped = Rectangle(40.0f, 0.0f, 10.0f, 10.0f);
		clipped.Clip = Rect{Vector2{30.0f, -5.0f}, Vector2{900.0f, 100.0f}};
		list.Commands.push_back(clipped);
		list.Commands.push_back(Rectangle(60.0f, 0.0f, 10.0f, 10.0f));
		mesh.Build(list, atlas);
		REQUIRE(mesh.Batches().size() == 1);
		CHECK(mesh.Batches()[0].IndexCount == 24);
		CHECK(mesh.Batches()[0].Clip.Min.X == Approx(0.0f));
		CHECK(mesh.Batches()[0].Clip.Min.Y == Approx(-5.0f));
		CHECK(mesh.Batches()[0].Clip.Max.X == Approx(900.0f));
		CHECK(mesh.Batches()[0].Clip.Max.Y == Approx(600.0f));
		REQUIRE(mesh.Vertices().size() == 16);
		CHECK(mesh.Vertices()[0].ClipMaxX == Approx(800.0f));
		CHECK(mesh.Vertices()[8].ClipMinX == Approx(30.0f));
		CHECK(mesh.Vertices()[11].ClipMaxY == Approx(100.0f));
		CHECK(mesh.Vertices()[12].ClipMinY == Approx(0.0f));
	}
	{
		// An authored shader reads only the batch's clip, so its runs still split on it.
		engine::gui::DrawList list;
		auto toon = Rectangle(0.0f, 0.0f, 10.0f, 10.0f);
		toon.Shader = engine::core::Name("toon");
		auto other = toon;
		other.Clip = Rect{Vector2{0.0f, 0.0f}, Vector2{100.0f, 100.0f}};
		list.Commands = {toon, toon, other, toon};
		mesh.Build(list, atlas);
		REQUIRE(mesh.Batches().size() == 3);
		CHECK(mesh.Batches()[0].IndexCount == 12);
		CHECK(mesh.Batches()[1].IndexCount == 6);
		CHECK(mesh.Batches()[1].Clip.Max.X == Approx(100.0f));
		CHECK(mesh.Batches()[2].IndexCount == 6);

		// The ranges tile the index buffer exactly, which the submission loop depends on.
		uint32_t expected = 0;
		for (const InterfaceBatch &batch : mesh.Batches()) {
			CHECK(batch.FirstIndex == expected);
			expected += batch.IndexCount;
		}
		CHECK(expected == mesh.Indices().size());
	}
	{
		// A group is drawn as its own range, so a batch ends where one opens and closes.
		engine::gui::DrawList list;
		list.Commands = {
			Rectangle(0.0f, 0.0f, 10.0f, 10.0f),
			Rectangle(20.0f, 0.0f, 10.0f, 10.0f),
			Rectangle(40.0f, 0.0f, 10.0f, 10.0f),
		};
		engine::gui::DrawOperation open;
		open.Kind = engine::gui::DrawOperationKind::BeginGroup;
		open.Command = 1;
		engine::gui::DrawOperation close;
		close.Kind = engine::gui::DrawOperationKind::EndGroup;
		close.Command = 2;
		list.Operations = {open, close};
		mesh.Build(list, atlas);
		REQUIRE(mesh.Batches().size() == 3);
		CHECK(mesh.Batches()[1].FirstCommand == 1);
		CHECK(mesh.Batches()[2].FirstCommand == 2);
	}
	{
		// A batch never crosses a collector range's edge, and inside a range a run split by an
		// image joins up again after it rather than splitting at every later command.
		engine::gui::DrawList list;
		auto picture = Rectangle(0.0f, 0.0f, 10.0f, 10.0f);
		picture.Kind = engine::gui::DrawKind::Image;
		picture.Image = engine::core::Name("rbxasset://textures/wall");
		list.Commands = {
			Rectangle(0.0f, 0.0f, 10.0f, 10.0f),
			picture,
			Rectangle(20.0f, 0.0f, 10.0f, 10.0f),
			Rectangle(40.0f, 0.0f, 10.0f, 10.0f),
			Rectangle(60.0f, 0.0f, 10.0f, 10.0f),
			Rectangle(80.0f, 0.0f, 10.0f, 10.0f),
		};
		list.CollectorRanges = {
			{.Collector = engine::ecs::Entity{}, .First = 0, .Count = 4, .Spatial = false},
		};
		mesh.Build(list, atlas);
		REQUIRE(mesh.Batches().size() == 4);
		CHECK(mesh.Batches()[0].FirstCommand == 0);
		CHECK(mesh.Batches()[1].FirstCommand == 1);
		CHECK(mesh.Batches()[2].FirstCommand == 2);
		CHECK(mesh.Batches()[2].IndexCount == 12);
		CHECK(mesh.Batches()[3].FirstCommand == 4);
		CHECK(mesh.Batches()[3].IndexCount == 12);
	}
	{
		// An image starts its own batch carrying its content name; the caller resolves it. A
		// shader change on the same image does too, and a repeat of that shader joins it.
		engine::gui::DrawList list;
		list.Commands.push_back(Rectangle(0.0f, 0.0f, 10.0f, 10.0f));
		auto picture = Rectangle(0.0f, 0.0f, 10.0f, 10.0f);
		picture.Kind = engine::gui::DrawKind::Image;
		picture.Image = engine::core::Name("rbxasset://textures/wall");
		list.Commands.push_back(picture);
		auto shaded = picture;
		shaded.Shader = engine::core::Name("toon");
		list.Commands.push_back(shaded);
		list.Commands.push_back(shaded);
		mesh.Build(list, atlas);
		REQUIRE(mesh.Batches().size() == 3);
		CHECK_FALSE(mesh.Batches()[0].Image.IsValid());
		CHECK(mesh.Batches()[1].Image == engine::core::Name("rbxasset://textures/wall"));
		CHECK_FALSE(mesh.Batches()[1].Shader.IsValid());
		CHECK(mesh.Batches()[2].Shader == engine::core::Name("toon"));
		CHECK(mesh.Batches()[2].IndexCount == 12);
	}
	{
		// Each spatial collector draws onto its own surface, so they never merge.
		engine::gui::DrawList list;
		auto first = Rectangle(0.0f, 0.0f, 10.0f, 10.0f);
		first.Collector = engine::ecs::Entity{1};
		auto second = first;
		second.Collector = engine::ecs::Entity{2};
		list.Commands = {first, second};
		mesh.Build(list, atlas);
		REQUIRE(mesh.Batches().size() == 2);
		CHECK(mesh.Batches()[0].Collector == first.Collector);
		CHECK(mesh.Batches()[1].Collector == second.Collector);
	}
	{
		// A rounded mask covers only the commands between its begin and end.
		engine::gui::DrawList list;
		auto first = Rectangle(0.0f, 0.0f, 100.0f, 100.0f);
		first.Collector = engine::ecs::Entity(1);
		auto masked = Rectangle(10.0f, 10.0f, 100.0f, 100.0f);
		masked.Collector = engine::ecs::Entity(1);
		auto after = Rectangle(20.0f, 20.0f, 100.0f, 100.0f);
		after.Collector = engine::ecs::Entity(1);
		list.Commands = {first, masked, after};
		list.Operations = {
			{engine::gui::DrawOperationKind::BeginMask,
			 engine::ecs::Entity(44),
			 engine::ecs::Entity(1),
			 1,
			 {{10.0f, 10.0f}, {90.0f, 90.0f}},
			 {{0.0f, 0.0f}, {800.0f, 600.0f}},
			 12.0f},
			{engine::gui::DrawOperationKind::EndMask,
			 engine::ecs::Entity(44),
			 engine::ecs::Entity(1),
			 2,
			 {},
			 {},
			 0.0f,
			 0.0f},
		};
		mesh.Build(list, atlas);
		REQUIRE(mesh.Batches().size() == 3);
		CHECK(mesh.Batches()[0].MaskCount == 0);
		CHECK(mesh.Batches()[1].MaskCount == 1);
		CHECK(mesh.Batches()[1].Masks[0].Bounds.Min.X == Approx(10.0f));
		CHECK(mesh.Batches()[1].Masks[0].CornerRadius == Approx(12.0f));
		CHECK(mesh.Batches()[2].MaskCount == 0);
	}
	{
		// Text without a built atlas, as on a client whose fonts failed to stage, draws nothing
		// and its empty batch is dropped rather than submitted.
		engine::gui::DrawList list;
		auto label = Rectangle(0.0f, 0.0f, 100.0f, 20.0f);
		label.Kind = engine::gui::DrawKind::Text;
		label.Text = "hello";
		list.Commands.push_back(label);
		list.Commands.push_back(Rectangle(0.0f, 40.0f, 10.0f, 10.0f));
		mesh.Build(list, atlas);
		CHECK(mesh.Vertices().size() == 4);
		REQUIRE(mesh.Batches().size() == 1);
		CHECK(mesh.Batches()[0].IndexCount == 6);
	}
}

TEST_CASE(
	"images bake their flipbook cell and viewports their target extent into UVs", "[render][interfacemesh]"
) {
	GlyphAtlas atlas;
	InterfaceMesh mesh;

	engine::gui::DrawList pictures;
	auto picture = Rectangle(0.0f, 0.0f, 100.0f, 50.0f);
	picture.Kind = engine::gui::DrawKind::Image;
	picture.Image = engine::core::Name("animated");
	pictures.Commands.push_back(picture);
	mesh.Build(pictures, atlas, [](const engine::core::Name &) {
		engine::render::InterfaceImageInfo info;
		info.Size = Vector2{100.0f, 50.0f};
		info.Cell.Scale = 0.25f;
		info.Cell.OffsetU = 0.5f;
		info.Cell.OffsetV = 0.25f;
		return info;
	});
	REQUIRE(mesh.Vertices().size() == 4);
	CHECK(mesh.Vertices()[0].U == Approx(0.5f));
	CHECK(mesh.Vertices()[0].V == Approx(0.25f));
	CHECK(mesh.Vertices()[2].U == Approx(0.75f));
	CHECK(mesh.Vertices()[2].V == Approx(0.5f));

	engine::gui::DrawList viewports;
	auto viewport = Rectangle(0.0f, 0.0f, 160.0f, 90.0f);
	viewport.Kind = engine::gui::DrawKind::Viewport;
	viewport.Source = engine::ecs::Entity{77};
	viewports.Commands.push_back(viewport);
	mesh.Build(viewports, atlas, {}, [](engine::ecs::Entity source) {
		CHECK(source == engine::ecs::Entity{77});
		engine::render::InterfaceImageInfo info;
		info.Size = Vector2{160.0f, 90.0f};
		info.UVMax = Vector2{0.75f, 0.5f};
		return info;
	});
	REQUIRE(mesh.Batches().size() == 1);
	CHECK(mesh.Batches()[0].Viewport == viewport.Source);
	CHECK(mesh.Vertices()[0].U == Approx(0.0f));
	CHECK(mesh.Vertices()[0].V == Approx(0.0f));
	CHECK(mesh.Vertices()[2].U == Approx(0.75f));
	CHECK(mesh.Vertices()[2].V == Approx(0.5f));
}

TEST_CASE("what cannot be seen makes no triangles, and all else stays", "[render][interfacemesh]") {
	GlyphAtlas atlas;
	InterfaceMesh mesh;
	using Kind = engine::gui::DrawOperationKind;
	const auto ranged = [](std::vector<engine::gui::DrawCommand> commands) {
		engine::gui::DrawList list;
		list.Commands = std::move(commands);
		list.CollectorRanges = {{.Collector = {}, .First = 0, .Count = list.Commands.size()}};
		return list;
	};
	const auto quads = [&](const engine::gui::DrawList &list, float density = 1.0f) {
		mesh.Build(list, atlas, {}, {}, nullptr, nullptr, 0, density);
		return mesh.Indices().size() / 6;
	};
	const auto small = Rectangle(20.0f, 20.0f, 60.0f, 60.0f);
	const auto wide = Rectangle(10.0f, 10.0f, 100.0f, 100.0f);
	const auto changed = [&](const auto &change) {
		auto command = wide;
		change(command);
		return command;
	};

	// One behind a plain rectangle goes, one before it or beside its edge stays.
	CHECK(quads(ranged({small, wide})) == 1);
	CHECK(mesh.Vertices()[0].X == Approx(10.0f));
	CHECK(quads(ranged({wide, small})) == 2);
	CHECK(quads(ranged({Rectangle(5.0f, 20.0f, 60.0f, 60.0f), wide})) == 2);
	// The same edge is the same pixel, but only where edges are on whole pixels.
	CHECK(quads(ranged({wide, wide})) == 1);
	CHECK(quads(ranged({wide, wide}), 1.5f) == 2);
	CHECK(quads(ranged({small, wide}), 1.5f) == 1);
	// What reaches past its own bounds does so when it is hidden too.
	auto turned = Rectangle(12.0f, 12.0f, 96.0f, 96.0f);
	turned.Rotation = 45.0f;
	CHECK(quads(ranged({turned, wide})) == 2);

	// What lets something through, or not the whole of it is drawn, covers nothing.
	CHECK(quads(ranged({small, changed([](auto &c) { c.Transparency = 0.1f; })})) == 2);
	CHECK(quads(ranged({small, changed([](auto &c) { c.Gradient = 0; })})) == 2);
	CHECK(quads(ranged({small, changed([](auto &c) { c.Rotation = 10.0f; })})) == 2);
	CHECK(quads(ranged({small, changed([](auto &c) { c.Shader = engine::core::Name("toon"); })})) == 2);
	CHECK(quads(ranged({small, changed([](auto &c) { c.Clip.Max.X = 70.0f; })})) == 2);
	CHECK(quads(ranged({small, changed([](auto &c) { c.Spatial = true; })})) == 2);
	CHECK(quads(ranged({small, changed([](auto &c) { c.CornerRadius = 20.0f; })})) > 2);

	// Clipped away, or see-through with nothing that could change that.
	CHECK(quads(ranged({changed([](auto &c) {
			  c.Clip = Rect{Vector2{200.0f, 0.0f}, Vector2{300.0f, 90.0f}};
		  })})) == 0);
	CHECK(quads(ranged({changed([](auto &c) { c.Transparency = 1.0f; })})) == 0);
	CHECK(mesh.Batches().empty());

	// A range keeps its picture while another changes, so it is not covered from outside.
	auto split = ranged({small, wide});
	split.CollectorRanges = {
		{.Collector = {}, .First = 0, .Count = 1}, {.Collector = {}, .First = 1, .Count = 1}
	};
	CHECK(quads(split) == 2);

	// Nor does a cover reach past where a group or a mask opens or closes.
	const auto within = [&](Kind open, Kind close, float transparency) {
		auto list = ranged({small, wide, small});
		list.Operations.resize(2);
		list.Operations[0].Kind = open;
		list.Operations[0].Command = 1;
		list.Operations[0].Bounds = wide.Bounds;
		list.Operations[0].Clip = wide.Clip;
		list.Operations[0].Transparency = transparency;
		list.Operations[1].Kind = close;
		list.Operations[1].Command = 2;
		return list;
	};
	CHECK(quads(within(Kind::BeginMask, Kind::EndMask, 0.0f)) == 3);
	CHECK(quads(within(Kind::BeginGroup, Kind::EndGroup, 0.5f)) == 3);
	REQUIRE(mesh.Batches().size() == 3);
	// A group that shows nothing takes all in it along, and what is round it still splits there.
	CHECK(quads(within(Kind::BeginGroup, Kind::EndGroup, 1.0f)) == 2);
	REQUIRE(mesh.Batches().size() == 2);
	CHECK(mesh.Batches()[0].FirstCommand == 0);
	CHECK(mesh.Batches()[1].FirstCommand == 2);
}

TEST_CASE("text with an atlas lays out glyph quads", "[render][interfacemesh]") {
	const StagedAssets assets;
	if (!std::filesystem::exists(engine::core::Paths::Assets() / "fonts" / "Inter.ttf")) {
		SUCCEED("no staged fonts");
		return;
	}

	GlyphAtlas atlas;
	REQUIRE(atlas.Build(16.0f));
	InterfaceMesh mesh;

	{
		// One pipeline draws fills and glyphs, so a solid quad samples the white texel.
		engine::gui::DrawList list;
		list.Commands.push_back(Rectangle(0.0f, 0.0f, 10.0f, 10.0f));
		mesh.Build(list, atlas);
		const Vector2 white = atlas.WhiteTexel();
		REQUIRE(mesh.Vertices().size() == 4);
		for (const auto &vertex : mesh.Vertices()) {
			CHECK(vertex.U == Approx(white.X));
			CHECK(vertex.V == Approx(white.Y));
		}
	}

	auto label = Rectangle(0.0f, 0.0f, 200.0f, 20.0f);
	label.Kind = engine::gui::DrawKind::Text;
	label.Text = "AB";
	{
		// Two glyphs, one quad each; the pen advances right, and UVs stay inside the sheet.
		engine::gui::DrawList list;
		list.Commands.push_back(label);
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 8);
		CHECK(mesh.Vertices()[4].X > mesh.Vertices()[0].X);
		for (const auto &vertex : mesh.Vertices()) {
			CHECK(vertex.U >= 0.0f);
			CHECK(vertex.U <= 1.0f);
			CHECK(vertex.V >= 0.0f);
			CHECK(vertex.V <= 1.0f);
		}
	}
	{
		// Rotated, the run turns about the element's centre: the second glyph lands below the
		// first instead of each letter spinning on the spot.
		engine::gui::DrawList list;
		list.Commands.push_back(label);
		list.Commands[0].Rotation = 90.0f;
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 8);
		CHECK(mesh.Vertices()[4].Y > mesh.Vertices()[0].Y);
		CHECK(std::abs(mesh.Vertices()[4].X - mesh.Vertices()[0].X) < 12.0f);
	}

	// Size, alignment, wrapping, stroke and truncation each change the geometry.
	auto text = Rectangle(0.0f, 0.0f, 120.0f, 80.0f);
	text.Kind = engine::gui::DrawKind::Text;
	text.Text = "AB";
	text.TextSize = 16;
	text.XAlignment = engine::gui::TextXAlignment::Left;
	text.YAlignment = engine::gui::TextYAlignment::Top;
	engine::gui::DrawList list;
	list.Commands.push_back(text);
	mesh.Build(list, atlas);
	REQUIRE(mesh.Vertices().size() == 8);
	const float smallHeight = mesh.Vertices()[2].Y - mesh.Vertices()[0].Y;
	const float left = mesh.Vertices()[0].X;

	list.Commands[0].TextSize = 32;
	list.Commands[0].XAlignment = engine::gui::TextXAlignment::Right;
	mesh.Build(list, atlas);
	REQUIRE(mesh.Vertices().size() == 8);
	CHECK(mesh.Vertices()[2].Y - mesh.Vertices()[0].Y == Approx(smallHeight * 2.0f));
	CHECK(mesh.Vertices()[0].X > left);

	list.Commands[0] = text;
	list.Commands[0].Text = "A A A A";
	list.Commands[0].Bounds.Max.X = 24.0f;
	list.Commands[0].Wrapped = true;
	mesh.Build(list, atlas);
	REQUIRE(mesh.Vertices().size() == 16);
	CHECK(mesh.Vertices()[12].Y > mesh.Vertices()[0].Y);

	list.Commands[0] = text;
	list.Commands[0].Text = "A";
	list.Commands[0].StrokeTransparency = 0.0f;
	mesh.Build(list, atlas);
	CHECK(mesh.Vertices().size() == 36);

	list.Commands[0] = text;
	list.Commands[0].Text = "ABCDEFGHIJK";
	list.Commands[0].Bounds.Max.X = 30.0f;
	list.Commands[0].Truncate = engine::gui::TextTruncate::AtEnd;
	mesh.Build(list, atlas);
	CHECK(mesh.Vertices().size() < 44);
}

TEST_CASE(
	"shaped text emits its compiled glyph positions through coverage pages", "[render][interfacemesh][text]"
) {
	const StagedAssets assets;
	const auto package = Package();
	GlyphAtlas fallback;
	engine::render::ShapedGlyphAtlas shapedAtlas(18.0f);
	InterfaceMesh mesh;

	auto label = Rectangle(20.0f, 30.0f, 240.0f, 30.0f);
	label.Kind = engine::gui::DrawKind::Text;
	label.Text = "office";
	label.TextSize = 18;
	label.XAlignment = engine::gui::TextXAlignment::Left;
	label.YAlignment = engine::gui::TextYAlignment::Top;
	label.Shaping = engine::gui::ShapeText(package, {.Text = label.Text, .PixelSize = 18.0f});
	REQUIRE(label.Shaping.Status == engine::gui::TextShapeStatus::Ok);
	engine::gui::DrawList list;
	list.Commands.push_back(label);
	mesh.Build(list, fallback, {}, {}, &shapedAtlas, &package, 1);
	REQUIRE_FALSE(mesh.Vertices().empty());
	REQUIRE_FALSE(mesh.Indices().empty());
	REQUIRE_FALSE(mesh.Batches().empty());
	CHECK(mesh.Batches()[0].ShapedPage == 0);
	CHECK(mesh.Vertices()[0].X >= label.Bounds.Min.X);
	CHECK(mesh.Vertices()[0].Y >= label.Bounds.Min.Y);

	// Wrapped, the canonical layout's two lines keep their placement.
	auto wrapped = Rectangle(20.0f, 30.0f, 70.0f, 60.0f);
	wrapped.Kind = engine::gui::DrawKind::Text;
	wrapped.Text = "alpha beta";
	wrapped.TextSize = 18;
	wrapped.XAlignment = engine::gui::TextXAlignment::Left;
	wrapped.YAlignment = engine::gui::TextYAlignment::Top;
	wrapped.Wrapped = true;
	wrapped.Shaping = engine::gui::LayoutText(
		package,
		{.Text = wrapped.Text, .PixelSize = 18.0f},
		wrapped.Bounds.Width(),
		true,
		engine::gui::TextTruncate::None
	);
	REQUIRE(wrapped.Shaping.Status == engine::gui::TextShapeStatus::Ok);
	REQUIRE(wrapped.Shaping.Lines.size() == 2);
	list.Commands = {wrapped};
	mesh.Build(list, fallback, {}, {}, &shapedAtlas, &package, 2);
	REQUIRE(mesh.Vertices().size() >= 8);
	float firstLine = std::numeric_limits<float>::max();
	float secondLine = std::numeric_limits<float>::max();
	for (const auto &vertex : mesh.Vertices()) {
		if (vertex.Y < wrapped.Bounds.Min.Y + 18.0f) {
			firstLine = std::min(firstLine, vertex.Y);
		} else {
			secondLine = std::min(secondLine, vertex.Y);
		}
	}
	CHECK(firstLine < secondLine);
}

TEST_CASE("gradients ramp vertex colour and add to the command's transparency", "[render][interfacemesh]") {
	GlyphAtlas atlas;
	InterfaceMesh mesh;
	engine::gui::DrawCommand fill = Rectangle(0.0f, 0.0f, 100.0f, 40.0f);
	fill.Gradient = 0;

	{
		// Two stops are one linear segment, exact across a quad, so no split. The clipper winds
		// top-left, top-right, bottom-right, bottom-left; the left corners are the white end.
		engine::gui::DrawList list;
		list.Commands.push_back(fill);
		engine::gui::DrawGradient ramp;
		ramp.Color = engine::core::ColorSequence{
			engine::core::Color3{1.0f, 1.0f, 1.0f}, engine::core::Color3{0.0f, 0.0f, 0.0f}
		};
		ramp.Origin = Vector2{0.0f, 0.0f};
		ramp.Axis = Vector2{100.0f, 0.0f};
		list.Gradients.push_back(ramp);
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 4);
		CHECK(mesh.Vertices()[0].R == 255);
		CHECK(mesh.Vertices()[3].R == 255);
		CHECK(mesh.Vertices()[1].R == 0);
		CHECK(mesh.Vertices()[2].R == 0);
	}
	{
		// White, black, white is two segments; one quad across both would read white at the
		// midpoint. The shape is cut there into two bands.
		engine::gui::DrawList list;
		list.Commands.push_back(fill);
		engine::gui::DrawGradient ramp;
		ramp.Color.Add(engine::core::ColorKeypoint{0.0f, engine::core::Color3{1.0f, 1.0f, 1.0f}});
		ramp.Color.Add(engine::core::ColorKeypoint{0.5f, engine::core::Color3{0.0f, 0.0f, 0.0f}});
		ramp.Color.Add(engine::core::ColorKeypoint{1.0f, engine::core::Color3{1.0f, 1.0f, 1.0f}});
		ramp.Origin = Vector2{0.0f, 0.0f};
		ramp.Axis = Vector2{100.0f, 0.0f};
		list.Gradients.push_back(ramp);
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 8);
		bool sawSeam = false;
		for (const engine::render::InterfaceVertex &vertex : mesh.Vertices()) {
			if (vertex.X > 49.0f && vertex.X < 51.0f) {
				sawSeam = true;
				CHECK(vertex.R == 0);
			}
		}
		CHECK(sawSeam);
	}
	{
		// A gradient modifies what the element draws: half faded under a ramp to fully clear
		// ends fully clear.
		engine::gui::DrawList list;
		auto faded = fill;
		faded.Transparency = 0.5f;
		list.Commands.push_back(faded);
		engine::gui::DrawGradient ramp;
		ramp.Color = engine::core::ColorSequence{engine::core::Color3{1.0f, 1.0f, 1.0f}};
		ramp.Transparency = engine::core::NumberSequence{0.0f, 1.0f};
		ramp.Origin = Vector2{0.0f, 0.0f};
		ramp.Axis = Vector2{100.0f, 0.0f};
		list.Gradients.push_back(ramp);
		mesh.Build(list, atlas);
		REQUIRE(mesh.Vertices().size() == 4);
		CHECK(mesh.Vertices()[0].A == 128);
		CHECK(mesh.Vertices()[1].A == 0);
	}
}

TEST_CASE(
	"a clip is scaled from canvas units into target pixels, rounded outwards", "[render][interfacemesh]"
) {
	// The studio lays a viewport's interface out at the panel's logical size and allocates the
	// texture at display density. An unscaled scissor cut a 2x panel to its top-left quarter.
	const Rect clip{Vector2{0.0f, 0.0f}, Vector2{800.0f, 450.0f}};
	const InterfaceScissor doubled = ScissorFor(clip, Vector2{800.0f, 450.0f}, Vector2{1600.0f, 900.0f});
	CHECK(doubled.X == 0);
	CHECK(doubled.Y == 0);
	CHECK(doubled.Width == 1600);
	CHECK(doubled.Height == 900);
	const InterfaceScissor plain = ScissorFor(clip, Vector2{800.0f, 450.0f}, Vector2{800.0f, 450.0f});
	CHECK(plain.Width == 800);
	CHECK(plain.Height == 450);

	// A nested frame's clip is off the origin; the origin scales with the size.
	const InterfaceScissor scaled = ScissorFor(
		Rect{Vector2{100.0f, 50.0f}, Vector2{300.0f, 250.0f}},
		Vector2{800.0f, 450.0f},
		Vector2{1600.0f, 900.0f}
	);
	CHECK(scaled.X == 200);
	CHECK(scaled.Y == 100);
	CHECK(scaled.Width == 400);
	CHECK(scaled.Height == 400);

	// Outwards, because the scissor is an early-out and interface.frag is the clip; inwards
	// would drop a hairline of text along a panel edge.
	const InterfaceScissor rounded = ScissorFor(
		Rect{Vector2{10.2f, 10.9f}, Vector2{20.1f, 20.4f}}, Vector2{100.0f, 100.0f}, Vector2{100.0f, 100.0f}
	);
	CHECK(rounded.X == 10);
	CHECK(rounded.Y == 10);
	CHECK(rounded.X + rounded.Width == 21);
	CHECK(rounded.Y + rounded.Height == 21);

	// An off-screen frame never yields a negative origin, which some backends reject.
	const InterfaceScissor clamped = ScissorFor(
		Rect{Vector2{-50.0f, -20.0f}, Vector2{-10.0f, 30.0f}},
		Vector2{100.0f, 100.0f},
		Vector2{100.0f, 100.0f}
	);
	CHECK(clamped.X == 0);
	CHECK(clamped.Y == 0);
	CHECK(clamped.Empty());

	// Before the first layout there is no canvas; a zero on either side takes the clip as pixels.
	const Rect small{Vector2{0.0f, 0.0f}, Vector2{40.0f, 30.0f}};
	const InterfaceScissor none = ScissorFor(small, Vector2{0.0f, 0.0f}, Vector2{1600.0f, 900.0f});
	CHECK(none.Width == 40);
	CHECK(none.Height == 30);
	const InterfaceScissor unsized = ScissorFor(small, Vector2{800.0f, 450.0f}, Vector2{0.0f, 0.0f});
	CHECK(unsized.Width == 40);
	CHECK(unsized.Height == 30);
}

TEST_CASE("an emitter's particles are a batch of their own, made into quads", "[render][interfacemesh]") {
	using namespace engine;
	gui::DrawCommand box;
	box.Kind = gui::DrawKind::Rectangle;
	box.Bounds = box.Clip = {{0, 0}, {100, 100}};
	gui::DrawCommand layer = box;
	layer.Kind = gui::DrawKind::Particles;
	layer.Source = ecs::Entity(7);
	layer.Tint = {1, .5f, 0};
	layer.Transparency = .5f;
	gui::DrawList list;
	list.Commands = {box, layer, box};
	render::GlyphAtlas atlas;
	render::InterfaceMesh mesh;
	mesh.Build(list, atlas, {});
	REQUIRE(mesh.Batches().size() == 3);
	const render::InterfaceBatch &batch = mesh.Batches()[1];
	CHECK(batch.Particles == layer.Source);
	CHECK(batch.IndexCount == 0);
	CHECK(batch.Opacity == .5f);
	CHECK(mesh.Batches()[0].Particles == ecs::NULL_ENTITY);

	std::vector<effects::InterfaceParticle> particles(4);
	particles[0] = {.Position = {50, 50}, .Size = {20, 10}, .Colour = 0xFF808080u, .Cell = 6};
	particles[1] = particles[0];
	particles[1].Turn = 1.57079633f;
	particles[2] = particles[0];
	particles[2].Position = {130, 50}; // Outside the clip.
	particles[3] = particles[0];
	particles[3].Colour = 0x00FFFFFFu; // Not to be seen.
	std::vector<render::InterfaceVertex> made;
	render::AppendParticleQuads(particles, 4, {}, {1, 1}, false, batch, made);
	REQUIRE(made.size() == 8);
	CHECK(made[0].X == 40);
	CHECK(made[0].Y == 45);
	CHECK(made[2].X == 60);
	CHECK(made[2].Y == 55);
	// The seventh cell of a four by four sheet.
	CHECK(made[0].U == .5f);
	CHECK(made[0].V == .25f);
	CHECK(made[2].U == .75f);
	CHECK(made[2].V == .5f);
	CHECK(made[0].R == 128);
	CHECK(made[0].G == 64);
	CHECK(made[0].B == 0);
	CHECK(made[0].A == 128);
	CHECK(made[0].ClipMaxX == 100);
	// A quarter turn clockwise takes the top left corner to the top right.
	CHECK(std::abs(made[4].X - 55) < .001f);
	CHECK(std::abs(made[4].Y - 40) < .001f);

	// Without a sheet the picture's own cell, and a square has its edges inside it.
	made.clear();
	const render::FlipbookCell cell{.Scale = .5f, .OffsetU = .5f, .OffsetV = 0};
	render::AppendParticleQuads(std::span(particles).first(1), 1, cell, {.5f, 1}, false, batch, made);
	CHECK(made[0].U == .25f);
	CHECK(made[2].U == .5f);
	CHECK(made[2].V == .5f);
	made.clear();
	render::AppendParticleQuads(std::span(particles).first(1), 1, {}, {1, 1}, true, batch, made);
	CHECK(made[0].X == 39);
	CHECK(made[0].Y == 44);
	CHECK(std::abs(made[0].U + 1.0f / 20) < .0001f);
	CHECK(std::abs(made[2].V - 1.1f) < .0001f);
}

TEST_CASE("one command of many marks draws what a square for each did", "[render][interfacemesh]") {
	GlyphAtlas atlas;
	engine::gui::DrawCommand marks = Rectangle(3.5f, 7.25f, 0.0f, 0.0f);
	marks.Kind = engine::gui::DrawKind::Marks;
	marks.Tint = {0.25f, 0.5f, 0.75f};
	marks.Transparency = 0.4f;
	marks.Thickness = 1.8f;
	marks.Tile = {16.0f, 25.6f};
	marks.Bounds.Max = marks.Bounds.Min + Vector2{16.0f * 6 + 1.8f, 25.6f * 4 + 1.8f};
	const engine::gui::MarkCount count = engine::gui::MarksOf(marks);
	REQUIRE(count.Columns == 7);
	REQUIRE(count.Rows == 5);

	engine::gui::DrawList one, each;
	one.Commands.push_back(marks);
	for (uint32_t column = 0; column < count.Columns; ++column) {
		for (uint32_t row = 0; row < count.Rows; ++row) {
			engine::gui::DrawCommand square = marks;
			square.Kind = engine::gui::DrawKind::Rectangle;
			square.Bounds = engine::gui::MarkAt(marks, column, row);
			each.Commands.push_back(square);
		}
	}
	InterfaceMesh together, apart;
	together.Build(one, atlas);
	apart.Build(each, atlas);
	REQUIRE(together.Batches().size() == 1);
	CHECK(together.Batches()[0].IndexCount == 7 * 5 * 6);
	CHECK(together.Indices() == apart.Indices());
	REQUIRE(together.Vertices().size() == apart.Vertices().size());
	const auto fields = [](const engine::render::InterfaceVertex &vertex) {
		return std::tuple{
			vertex.X,
			vertex.Y,
			vertex.U,
			vertex.V,
			vertex.R,
			vertex.G,
			vertex.B,
			vertex.A,
			vertex.Inside,
			vertex.ClipMinX,
			vertex.ClipMaxY
		};
	};
	bool same = true;
	for (size_t index = 0; index < together.Vertices().size(); ++index)
		same &= fields(together.Vertices()[index]) == fields(apart.Vertices()[index]);
	CHECK(same);

	// A malformed or endless one draws nothing.
	for (const Vector2 step : {Vector2{0.0f, 1.0f}, Vector2{1.0e-6f, 1.0f}, Vector2{NAN, 1.0f}}) {
		one.Commands[0].Tile = step;
		together.Build(one, atlas);
		CHECK(together.Indices().empty());
	}
}
