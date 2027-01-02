// Adornments, resolved into lines.
//
// **The half `gui` could not do**, and the reason is `D00022`'s: an adornment
// says what to outline and turning that into geometry needs the adornee's
// `CFrame` and stud extent, which are `scene`'s. `gui` links neither. This
// module links both, which is what "whoever draws one has both operands" meant.
//
// Headless, because resolving an adornment is a transform and twelve corners.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Adornments.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.adornmentgeometry")
TEST_DEPENDS("engine.gui.adornments")
TEST_DEPENDS("engine.physics.query.raycast")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::render::AdornmentGeometry;
using engine::render::AdornmentLine;
using engine::render::AdornmentPointer;
using engine::render::AdornmentPointerRouter;

namespace {
	struct World {
		Store Data;
		Entity Workspace;

		explicit World(std::string_view name) : Data(name) {
			engine::gui::RegisterGuiClasses();
			engine::scene::EnsureClassTree();
			Data.SetFrame(1.0f / 60.0f, 1.0f);
			Workspace = Data.CreateInstance(
				engine::ecs::Classes::Find(engine::core::Name("Instance")),
				std::string(engine::gui::WORKSPACE)
			);
		}

		Entity Part(const Vector3 &position, const Vector3 &halfExtent) {
			const Entity part = Data.CreateInstance(engine::scene::PartClass(), "Rock");
			Data.SetParent(part, Workspace);
			Data.Set(part, engine::scene::Transform{CFrame(position)});
			Data.Set(part, engine::scene::PreviousTransform{CFrame(position)});
			Data.Set(part, engine::scene::Bounds{halfExtent});
			return part;
		}

		Entity Adorn(const char *klass, Entity parent) {
			const Entity made = Data.CreateInstance(engine::gui::GuiClass(klass), klass);
			Data.SetParent(made, parent);
			return made;
		}
	};
}

TEST_CASE("a selection box outlines its adornee's presented pose", "[render][adornmentgeometry]") {
	{
		World world("adornment_geometry.box");
		const Entity part = world.Part(Vector3{10.0f, 0.0f, 0.0f}, Vector3{1.0f, 2.0f, 3.0f});
		const Entity box = world.Adorn("SelectionBox", part);
		engine::gui::Adornment state;
		state.Color = engine::core::Color3{1.0f, 0.0f, 0.5f};
		state.Transparency = 0.25f;
		state.AlwaysOnTop = false;
		world.Data.Set(box, state);

		AdornmentGeometry geometry;
		geometry.Build(world.Data);

		// Twelve edges: a count of 8 or 24 is a table written wrong.
		REQUIRE(geometry.Lines().size() == 12);

		// Every endpoint sits on the part's corners, swollen a hair so the outline does not
		// z-fight with the surface. The swell is checked as a bound, not a value.
		for (const AdornmentLine &line : geometry.Lines()) {
			for (const Vector3 &point : {line.From, line.To}) {
				CHECK(std::abs(point.X - 10.0f) == Approx(1.0f).margin(0.01f));
				CHECK(std::abs(point.Y) == Approx(2.0f).margin(0.01f));
				CHECK(std::abs(point.Z) == Approx(3.0f).margin(0.01f));
			}
			// Colour and depth mode travel to every line.
			CHECK(line.Colour.R == Approx(1.0f));
			CHECK(line.Colour.B == Approx(0.5f));
			CHECK(line.Transparency == Approx(0.25f));
			CHECK_FALSE(line.AlwaysOnTop);
		}
		CHECK(std::max(std::abs(geometry.Lines()[0].From.Y), std::abs(geometry.Lines()[0].To.Y)) > 2.0f);
	}
	{
		// Corners go through the adornee's frame: a quarter turn about Y puts the long axis on
		// Z. A box that ignored rotation would still reach 2 on X.
		World world("adornment_geometry.rotated");
		const Entity part = world.Part(Vector3::Zero, Vector3{2.0f, 0.5f, 0.5f});
		world.Data.Set(part, engine::scene::Transform{CFrame::Angles(0.0f, 1.5707963f, 0.0f)});
		world.Adorn("SelectionBox", part);
		AdornmentGeometry geometry;
		geometry.Build(world.Data);
		REQUIRE(geometry.Lines().size() == 12);
		float reachX = 0.0f;
		float reachZ = 0.0f;
		for (const AdornmentLine &line : geometry.Lines()) {
			reachX = std::max(reachX, std::abs(line.From.X));
			reachZ = std::max(reachZ, std::abs(line.From.Z));
		}
		CHECK(reachZ > 1.9f);
		CHECK(reachX < 0.6f);
	}
	{
		// The mesh is drawn a quarter of the way from the last tick pose to the current one, and
		// the outline uses the same pose rather than leading it.
		World world("adornment_geometry.interpolated");
		const Entity part = world.Part(Vector3{10.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});
		world.Data.Set(part, engine::scene::PreviousTransform{CFrame(Vector3::Zero)});
		world.Data.SetFrame(1.0f / 60.0f, 0.25f);
		world.Adorn("SelectionBox", part);
		AdornmentGeometry geometry;
		geometry.Build(world.Data);
		REQUIRE(geometry.Lines().size() == 12);
		for (const AdornmentLine &line : geometry.Lines()) {
			for (const Vector3 &point : {line.From, line.To}) {
				CHECK(std::abs(point.X - 2.5f) == Approx(1.0f).margin(0.01f));
			}
		}
	}
	{
		// An adornee with no transform outlines nothing rather than a box at the origin, and an
		// adornment outside a container draws nothing because gui::EachAdornment decides that.
		World world("adornment_geometry.empty");
		const Entity folder =
			world.Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Instance")), "Group");
		world.Data.SetParent(folder, world.Workspace);
		world.Adorn("SelectionBox", folder);
		const Entity loose = world.Data.CreateInstance(engine::scene::PartClass(), "Loose");
		world.Data.Set(loose, engine::scene::Transform{CFrame(Vector3::Zero)});
		world.Data.Set(loose, engine::scene::Bounds{Vector3{1.0f, 1.0f, 1.0f}});
		world.Adorn("SelectionBox", loose);
		AdornmentGeometry geometry;
		geometry.Build(world.Data);
		CHECK(geometry.Lines().empty());
	}
}

TEST_CASE(
	"a selection outline fills its six faces only when asked, at a thickness in studs",
	"[render][adornmentgeometry]"
) {
	World world("adornment_geometry.surface");
	const Entity part = world.Part(Vector3::Zero, Vector3{1.0f, 1.0f, 1.0f});
	const Entity box = world.Adorn("SelectionBox", part);

	// No fill by default, since a selection exists to leave its adornee visible. Roblox's
	// default thickness comes from the component.
	AdornmentGeometry geometry;
	geometry.Build(world.Data);
	REQUIRE(geometry.Lines().size() == 12);
	CHECK(geometry.Faces().empty());
	CHECK(geometry.Lines()[0].Thickness == Approx(0.05f));

	engine::gui::SelectionOutline outline;
	outline.SurfaceColor = engine::core::Color3{1.0f, 0.0f, 0.0f};
	outline.SurfaceTransparency = 0.5f;
	outline.LineThickness = 0.4f;
	world.Data.Set(box, outline);
	geometry.Build(world.Data);
	CHECK(geometry.Lines().size() == 12);
	REQUIRE(geometry.Faces().size() == 6);
	for (const AdornmentLine &line : geometry.Lines()) {
		CHECK(line.Thickness == Approx(0.4f));
	}
	for (const engine::render::AdornmentFace &face : geometry.Faces()) {
		CHECK(face.Transparency == Approx(0.5f));
		CHECK(face.Colour.R == Approx(1.0f));

		// Consecutive corners are edges, so a drawer can treat them as a convex polygon. On a
		// unit box every edge moves along one axis; a diagonal step is a bow tie.
		for (size_t corner = 0; corner < 4; corner++) {
			const Vector3 step = face.Corners[(corner + 1) % 4] - face.Corners[corner];
			const int axes = (std::abs(step.X) > 0.01f ? 1 : 0) + (std::abs(step.Y) > 0.01f ? 1 : 0) +
							 (std::abs(step.Z) > 0.01f ? 1 : 0);
			CHECK(axes == 1);
		}
	}

	// A fully transparent surface emits nothing rather than six quads every drawer still pays
	// for, and a negative thickness clamps to zero.
	outline.SurfaceTransparency = 1.0f;
	outline.LineThickness = -3.0f;
	world.Data.Set(box, outline);
	geometry.Build(world.Data);
	CHECK(geometry.Faces().empty());
	CHECK(geometry.Lines()[0].Thickness == Approx(0.0f));
}

TEST_CASE("handles use their own shape, size, offset and masks", "[render][adornmentgeometry]") {
	{
		// The handle's size and offset, not the adornee's: ten up and half a unit across. It
		// has no SelectionOutline, so no fill and the default width.
		World world("adornment_geometry.handle");
		const Entity part = world.Part(Vector3::Zero, Vector3{5.0f, 5.0f, 5.0f});
		const Entity handle = world.Adorn("BoxHandleAdornment", part);
		engine::gui::HandleShape shape;
		shape.Offset = CFrame(Vector3{0.0f, 10.0f, 0.0f});
		world.Data.Set(handle, shape);
		world.Data.Set(handle, engine::gui::BoxHandleShape{Vector3{1.0f, 1.0f, 1.0f}});
		AdornmentGeometry geometry;
		geometry.Build(world.Data);
		REQUIRE(geometry.Lines().size() == 12);
		CHECK(geometry.Faces().empty());
		CHECK(geometry.Lines()[0].Thickness == Approx(0.05f));
		for (const AdornmentLine &line : geometry.Lines()) {
			CHECK(std::abs(line.From.Y - 10.0f) == Approx(0.5f).margin(0.01f));
			CHECK(std::abs(line.From.X) == Approx(0.5f).margin(0.01f));
		}

		// A size-relative offset of one reaches the adornee's surface.
		shape.Offset = CFrame();
		shape.SizeRelativeOffset = Vector3{0.0f, 1.0f, 0.0f};
		world.Data.Set(handle, shape);
		geometry.Build(world.Data);
		REQUIRE(!geometry.Lines().empty());
		CHECK(std::abs(geometry.Lines()[0].From.Y - 5.0f) == Approx(0.5f));
	}
	{
		World world("adornment_geometry.handle_family");
		const Entity part = world.Part(Vector3::Zero, Vector3{2.0f, 2.0f, 2.0f});
		AdornmentGeometry geometry;
		const auto linesOf = [&](const char *klass) {
			const Entity made = world.Adorn(klass, part);
			geometry.Build(world.Data);
			const size_t count = geometry.Lines().size();
			world.Data.DestroyInstance(made);
			return count;
		};
		CHECK(linesOf("SphereHandleAdornment") == 96);
		CHECK(linesOf("CylinderHandleAdornment") == 68);
		CHECK(linesOf("ConeHandleAdornment") == 41);

		const Entity line = world.Adorn("LineHandleAdornment", part);
		geometry.Build(world.Data);
		REQUIRE(geometry.Lines().size() == 1);
		CHECK(geometry.Lines()[0].Thickness == Approx(1.0f));
		world.Data.DestroyInstance(line);
	}
	{
		// Face handles draw one line per enabled face and arcs one ring per enabled axis.
		World world("adornment_geometry.gizmos");
		const Entity part = world.Part(Vector3::Zero, Vector3{2.0f, 3.0f, 4.0f});
		AdornmentGeometry geometry;
		const Entity handles = world.Adorn("Handles", part);
		world.Data.Set(handles, engine::gui::HandlesShape{(1u << 0) | (1u << 4)});
		geometry.Build(world.Data);
		CHECK(geometry.Lines().size() == 2);
		world.Data.DestroyInstance(handles);

		const Entity arcs = world.Adorn("ArcHandles", part);
		world.Data.Set(arcs, engine::gui::ArcHandlesShape{1u << 1});
		geometry.Build(world.Data);
		CHECK(geometry.Lines().size() == 32);
	}
}

TEST_CASE(
	"only opted-in adornments answer a ray pick, and capture each button until release",
	"[render][adornmentgeometry]"
) {
	World world("adornment_geometry.pick");
	const Entity part = world.Part(Vector3::Zero, Vector3{1.0f, 1.0f, 1.0f});
	const Entity box = world.Adorn("SelectionBox", part);
	const Ray onEdge{Vector3{1.01f, 1.01f, 5.0f}, Vector3{0.0f, 0.0f, -1.0f}};
	const Ray away{Vector3{5.0f, 5.0f, 5.0f}, Vector3{0.0f, 0.0f, -1.0f}};

	AdornmentGeometry geometry;
	geometry.Build(world.Data);
	CHECK_FALSE(geometry.Pick(onEdge, 0.05f));

	world.Data.Set(box, engine::gui::AdornmentInteraction{.Enabled = true});
	geometry.Build(world.Data);
	const auto hit = geometry.Pick(onEdge, 0.05f);
	REQUIRE(hit);
	CHECK(hit->Source == box);
	CHECK(hit->Distance == Approx(3.998f).margin(0.01f));
	CHECK_FALSE(geometry.Pick(away, 0.05f));

	// Moving off the box while held still reports to it, until the button is released.
	AdornmentPointerRouter router;
	AdornmentPointer pointer;
	const auto expect = [&](engine::gui::EventKind kind) {
		const auto events = router.Update(world.Data, pointer, 0.05f);
		REQUIRE(events.size() == 1);
		CHECK(events[0].Kind == kind);
		CHECK(events[0].Instance == box);
	};
	pointer.Ray = onEdge;
	pointer.PrimaryDown = true;
	expect(engine::gui::EventKind::InputBegan);
	pointer.Moved = true;
	pointer.Ray = away;
	expect(engine::gui::EventKind::MouseButton1Changed);
	pointer.PrimaryDown = false;
	pointer.Moved = false;
	expect(engine::gui::EventKind::InputEnded);
	pointer.SecondaryDown = true;
	pointer.Ray = onEdge;
	expect(engine::gui::EventKind::MouseButton2Began);
	pointer.SecondaryDown = false;
	expect(engine::gui::EventKind::MouseButton2Ended);
}

TEST_CASE("a press does not grab a depth-tested adornment through a wall", "[render][adornment][input]") {
	World world("adornment_geometry.pick_wall");
	const Entity box = world.Adorn("SelectionBox", world.Part({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}));
	world.Data.Set(box, engine::gui::AdornmentInteraction{.Enabled = true});
	// The ray meets the box's edge at z = 1, and the wall at z = 3 when it stands in the way.
	const Entity wall = world.Part({50.0f, 0.0f, 3.5f}, {4.0f, 4.0f, 0.5f});
	engine::scene::Collider collider;
	collider.Extent = {4.0f, 4.0f, 0.5f};
	world.Data.Set(wall, collider);
	engine::physics::PreparePhysicsWorld(world.Data);

	const auto presses = [&](bool alwaysOnTop, bool walled, float wallTransparency) {
		auto state = *world.Data.Get<engine::gui::Adornment>(box);
		state.AlwaysOnTop = alwaysOnTop;
		world.Data.Set(box, state);
		world.Data.Set(wall, engine::scene::Transform{CFrame(Vector3{walled ? 0.0f : 50.0f, 0.0f, 3.5f})});
		auto visual = *world.Data.Get<engine::scene::Visual>(wall);
		visual.Transparency = wallTransparency;
		world.Data.Set(wall, visual);
		engine::physics::SyncBroadphase(world.Data);
		engine::physics::BroadPhase(world.Data);

		AdornmentPointerRouter router;
		AdornmentPointer pointer;
		pointer.Ray = {Vector3{1.01f, 1.01f, 8.0f}, Vector3{0.0f, 0.0f, -1.0f}};
		pointer.PrimaryDown = true;
		return router.Update(world.Data, pointer, 0.05f).size() == 1;
	};
	CHECK(presses(false, false, 0.0f));
	CHECK_FALSE(presses(false, true, 0.0f));
	CHECK(presses(true, true, 0.0f));
	// A see-through wall writes no scene depth, so the box shows behind it.
	CHECK(presses(false, true, 0.5f));
}

TEST_CASE("host lines follow a world's adornments and count as a change", "[render][adornmentgeometry]") {
	World world("adornment_geometry.extra");
	AdornmentGeometry geometry;
	geometry.Build(world.Data);
	CHECK(geometry.Empty());
	CHECK(geometry.Revision() == 0);

	std::array<AdornmentLine, 1> lines;
	lines[0].To = {0.0f, 2.0f, 0.0f};
	geometry.Build(world.Data, lines);
	CHECK_FALSE(geometry.Empty());
	const uint64_t first = geometry.Revision();
	geometry.Build(world.Data, lines);
	CHECK(geometry.Revision() == first);

	world.Adorn("SelectionBox", world.Part({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}));
	geometry.Build(world.Data, lines);
	REQUIRE(geometry.Lines().size() == 13);
	CHECK(geometry.Lines().back().To == lines[0].To);
	CHECK(geometry.Revision() != first);

	// A renderer keys a buffer by revision alone, so equal output from another
	// geometry must not share one.
	AdornmentGeometry other;
	other.Build(world.Data, lines);
	CHECK(other.Revision() != geometry.Revision());
}

TEST_CASE("host faces are held and count as a change when replaced", "[render][adornmentgeometry]") {
	World world("adornment_geometry.hosted");
	AdornmentGeometry geometry;
	const auto faces = [](float height) {
		std::vector<engine::render::AdornmentFace> made(3);
		made[0].Corners[0].Y = height;
		return std::make_shared<const std::vector<engine::render::AdornmentFace>>(std::move(made));
	};
	const auto first = faces(1.0f);
	geometry.Build(world.Data, {}, first);
	CHECK_FALSE(geometry.Empty());
	CHECK(geometry.Faces().empty());
	CHECK(geometry.HostFaces().data() == first->data());
	const uint64_t revision = geometry.Revision();
	CHECK(revision != 0);
	geometry.Build(world.Data, {}, first);
	CHECK(geometry.Revision() == revision);

	geometry.Build(world.Data, {}, faces(2.0f));
	const uint64_t second = geometry.Revision();
	CHECK(second != revision);
	REQUIRE(geometry.HostFaces().size() == 3);
	CHECK(geometry.HostFaces()[0].Corners[0].Y == 2.0f);

	// An empty list is none at all.
	geometry.Build(world.Data);
	CHECK(geometry.Empty());
	const uint64_t none = geometry.Revision();
	CHECK(none != second);
	geometry.Build(world.Data, {}, std::make_shared<const std::vector<engine::render::AdornmentFace>>());
	CHECK(geometry.Revision() == none);
}

namespace {
	// Exact equality: reuse must reproduce evaluation bit for bit.
	void RequireSameGeometry(const AdornmentGeometry &reused, const AdornmentGeometry &fresh) {
		REQUIRE(reused.Lines().size() == fresh.Lines().size());
		REQUIRE(reused.Faces().size() == fresh.Faces().size());
		for (size_t index = 0; index < fresh.Lines().size(); index++) {
			const AdornmentLine &a = reused.Lines()[index];
			const AdornmentLine &b = fresh.Lines()[index];
			CHECK(a.Source == b.Source);
			CHECK(a.From == b.From);
			CHECK(a.To == b.To);
			CHECK(a.Colour == b.Colour);
			CHECK(a.Transparency == b.Transparency);
			CHECK(a.Thickness == b.Thickness);
			CHECK(a.AlwaysOnTop == b.AlwaysOnTop);
			CHECK(a.Interactive == b.Interactive);
		}
		for (size_t index = 0; index < fresh.Faces().size(); index++) {
			const auto &a = reused.Faces()[index];
			const auto &b = fresh.Faces()[index];
			for (size_t corner = 0; corner < 4; corner++)
				CHECK(a.Corners[corner] == b.Corners[corner]);
			CHECK(a.Colour == b.Colour);
			CHECK(a.Transparency == b.Transparency);
		}
	}
}

TEST_CASE("a rebuilt adornment matches fresh geometry through edits", "[render][adornmentgeometry]") {
	World world("adornment_geometry.reuse");
	const Entity still = world.Part(Vector3{0.0f, 0.0f, 0.0f}, Vector3{1.0f, 1.0f, 1.0f});
	const Entity moving = world.Part(Vector3{6.0f, 0.0f, 0.0f}, Vector3{1.0f, 2.0f, 1.0f});
	const Entity box = world.Adorn("SelectionBox", still);
	auto outline = *world.Data.Get<engine::gui::SelectionOutline>(box);
	outline.SurfaceTransparency = 0.5f;
	world.Data.Set(box, outline);
	world.Adorn("SphereHandleAdornment", still);
	const Entity cylinder = world.Adorn("CylinderHandleAdornment", moving);
	world.Adorn("ConeHandleAdornment", moving);
	world.Adorn("SelectionSphere", moving);

	AdornmentGeometry reused;
	const auto check = [&] {
		reused.Build(world.Data);
		AdornmentGeometry fresh;
		fresh.Build(world.Data);
		RequireSameGeometry(reused, fresh);
	};
	check();
	SECTION("unchanged frames at different presentation alphas") {
		for (float alpha : {0.0f, 0.4f, 1.0f}) {
			world.Data.SetFrame(1.0f / 60.0f, alpha);
			check();
		}
	}
	SECTION("an interpolated adornee") {
		world.Data.Set(moving, engine::scene::PreviousTransform{CFrame(Vector3{4.0f, 1.0f, 0.0f})});
		for (float alpha : {0.25f, 0.75f, 0.75f}) {
			world.Data.SetFrame(1.0f / 60.0f, alpha);
			check();
		}
	}
	SECTION("a moved adornee and a restyled adornment") {
		world.Data.Set(still, engine::scene::Transform{CFrame(Vector3{0.0f, 3.0f, 0.0f})});
		check();
		auto style = *world.Data.Get<engine::gui::Adornment>(cylinder);
		style.Color = {1.0f, 0.0f, 0.0f};
		world.Data.Set(cylinder, style);
		check();
	}
	SECTION("a removed adornment shifts later shapes") {
		world.Data.DestroyInstance(box);
		check();
		check();
	}
}
