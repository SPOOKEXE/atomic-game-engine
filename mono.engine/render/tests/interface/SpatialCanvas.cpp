// The pixel canvas of a collector that lives in the world.
//
// **`D00022`, and the same split as the adornments beside it.** A `SurfaceGui`
// sized in pixels-per-stud needs `scene::Bounds`; a `BillboardGui`'s scale is in
// studs against a camera and a viewport. `gui` links neither, so it declares
// `gui::SpatialCanvas` and this module fills it.
//
// The cases below are arranged around the thing that makes this more than a
// multiplication: **absence has to mean something**. A collector nothing can
// measure must end up with no component at all, so `gui::CanvasFor` falls back
// to the authored size - and one that stops being measurable must *lose* the
// component rather than keep a stale one.

#include "resources/Primitives.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.spatialcanvas")
TEST_DEPENDS("engine.gui.layout")

using Catch::Approx;
using engine::core::CFrame;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::render::ResolveSpatialCanvases;

namespace {
	struct World {
		Store Data;
		engine::gui::Screen Display;
		Entity Workspace;

		explicit World(std::string_view name) : Data(name) {
			engine::gui::RegisterGuiClasses();
			engine::scene::EnsureClassTree();

			Workspace = Data.CreateInstance(
				engine::ecs::Classes::Find(engine::core::Name("Instance")),
				std::string(engine::gui::WORKSPACE)
			);

			Display.Width = 1600.0f;
			Display.Height = 900.0f;
		}

		Entity Part(const Vector3 &position, const Vector3 &halfExtent) {
			const Entity part = Data.CreateInstance(engine::scene::PartClass(), "Rock");
			Data.SetParent(part, Workspace);
			Data.Set(part, engine::scene::Transform{CFrame(position)});
			Data.Set(part, engine::scene::Bounds{halfExtent});
			return part;
		}

		Entity Collector(const char *klass, Entity parent) {
			const Entity made = Data.CreateInstance(engine::gui::GuiClass(klass), klass);
			Data.SetParent(made, parent);
			Data.Set(made, engine::gui::Layer{});
			return made;
		}

		// A camera at `position` looking wherever - only the distance is read.
		void Camera(const Vector3 &position, float fieldOfViewRadians) {
			const Entity eye = Data.CreateInstance(engine::scene::PartClass(), "Camera");
			Data.SetParent(eye, Workspace);
			Data.Set(eye, engine::scene::Transform{CFrame(position)});
			Data.Set(
				eye,
				engine::scene::Camera{
					.FieldOfViewRadians = fieldOfViewRadians,
					.NearPlane = 0.1f,
					.FarPlane = 500.0f,
					.RenderFeatures = {},
				}
			);

			engine::scene::ActiveCamera active;
			active.Entity = eye;
			active.AspectRatio = Display.Width / Display.Height;
			Data.SetResource(active);
		}

		const engine::gui::SpatialCanvas *Resolved(Entity collector) {
			return Data.Get<engine::gui::SpatialCanvas>(collector);
		}
	};

	constexpr float RIGHT_ANGLE = 1.57079632679f;
}

TEST_CASE("a surface gui's canvas follows its adornee, face, sizing and range", "[render][canvas]") {
	{
		// Pixels per stud times the face's studs: a 4 x 3 face at 50 is 200 x 150, and the
		// layout then lays children out against that canvas, never the authored CanvasSize.
		World world("render_canvas.perstud");
		const Entity part = world.Part(Vector3::Zero, Vector3{2.0f, 1.5f, 0.5f});
		const Entity surface = world.Collector("SurfaceGui", part);
		engine::gui::Surface state;
		state.Sizing = engine::gui::SurfaceSizingMode::PixelsPerStud;
		state.PixelsPerStud = 50.0f;
		state.On = engine::gui::Face::Front;
		state.CanvasSize = engine::core::Vector2{9999.0f, 9999.0f};
		world.Data.Set(surface, state);

		const Entity frame = world.Data.CreateInstance(engine::gui::GuiClass("Frame"), "Panel");
		world.Data.SetParent(frame, surface);
		engine::gui::Element element;
		element.Size = UDim2{1.0f, 0.0f, 0.5f, 0.0f};
		world.Data.Set(frame, element);

		CHECK(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		const engine::gui::SpatialCanvas *canvas = world.Resolved(surface);
		REQUIRE(canvas != nullptr);
		CHECK(canvas->Size.X == Approx(200.0f));
		CHECK(canvas->Size.Y == Approx(150.0f));

		// The seam between the two modules: render writes the component and gui reads it.
		engine::gui::Layout(world.Data, world.Display);
		const engine::gui::Resolved *resolved = world.Data.Get<engine::gui::Resolved>(frame);
		REQUIRE(resolved != nullptr);
		CHECK(resolved->Rendered);
		CHECK(resolved->AbsoluteSize.X == Approx(200.0f));
		CHECK(resolved->AbsoluteSize.Y == Approx(75.0f));

		// Switching to fixed size replaces the measured canvas rather than keeping it.
		world.Data.GetMutable<engine::gui::Surface>(surface)->Sizing =
			engine::gui::SurfaceSizingMode::FixedSize;
		world.Data.GetMutable<engine::gui::Surface>(surface)->CanvasSize =
			engine::core::Vector2{320.0f, 180.0f};
		CHECK(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		const engine::gui::SpatialCanvas *fixed = world.Resolved(surface);
		REQUIRE(fixed != nullptr);
		CHECK(fixed->Size.X == Approx(320.0f));
		CHECK(fixed->Size.Y == Approx(180.0f));
	}
	{
		// A 4 x 3 x 1 part, so no two faces agree. A face spans the two axes it does not point
		// along; one axis out reads as a sideways sign. Every face winds outward unmirrored.
		World world("render_canvas.faces");
		const Entity part = world.Part(Vector3::Zero, Vector3{2.0f, 1.5f, 0.5f});
		const auto resolve = [&](engine::gui::Face face) {
			const Entity surface = world.Collector("SurfaceGui", part);
			engine::gui::Surface state;
			state.Sizing = engine::gui::SurfaceSizingMode::PixelsPerStud;
			state.PixelsPerStud = 1.0f;
			state.On = face;
			world.Data.Set(surface, state);
			REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) >= 1);
			const engine::gui::SpatialCanvas *canvas = world.Resolved(surface);
			REQUIRE(canvas != nullptr);
			const Vector3 winding = canvas->AxisX.Cross(canvas->AxisY).Unit();
			CHECK(winding.Dot(canvas->Normal) == Approx(-1.0f));
			return canvas->Size;
		};

		const Vector2 front = resolve(engine::gui::Face::Front);
		CHECK(front.X == Approx(4.0f));
		CHECK(front.Y == Approx(3.0f));
		const Vector2 right = resolve(engine::gui::Face::Right);
		CHECK(right.X == Approx(1.0f));
		CHECK(right.Y == Approx(3.0f));
		const Vector2 top = resolve(engine::gui::Face::Top);
		CHECK(top.X == Approx(4.0f));
		CHECK(top.Y == Approx(1.0f));
		resolve(engine::gui::Face::Back);
		resolve(engine::gui::Face::Left);
		resolve(engine::gui::Face::Bottom);
	}
	{
		// Fixed size keeps the authored canvas and still gains a world plane, or the renderer
		// has nowhere to put the pixels. The layout uses the authored size.
		World world("render_canvas.fixed");
		const Entity part = world.Part(Vector3::Zero, Vector3{2.0f, 1.5f, 0.5f});
		const Entity surface = world.Collector("SurfaceGui", part);
		engine::gui::Surface state;
		state.Sizing = engine::gui::SurfaceSizingMode::FixedSize;
		state.CanvasSize = engine::core::Vector2{640.0f, 480.0f};
		world.Data.Set(surface, state);
		CHECK(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		const engine::gui::SpatialCanvas *spatial = world.Resolved(surface);
		REQUIRE(spatial != nullptr);
		CHECK(spatial->Size.X == Approx(640.0f));
		CHECK(spatial->Size.Y == Approx(480.0f));
		CHECK(spatial->AxisX.Magnitude() == Approx(4.0f));
		CHECK(spatial->AxisY.Magnitude() == Approx(3.0f));
		engine::gui::Layout(world.Data, world.Display);
		const engine::gui::Canvas *canvas = world.Data.Get<engine::gui::Canvas>(surface);
		REQUIRE(canvas != nullptr);
		CHECK(canvas->Area.Width() == Approx(640.0f));
		CHECK(canvas->Area.Height() == Approx(480.0f));
	}
	{
		// A Folder has no faces. Compiled as screen space it would paint over the viewport, so
		// it stands at the origin: 100 x 50 pixels at 50 per stud is a 2 x 1 stud face.
		World world("render_canvas.unbounded");
		const Entity folder =
			world.Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Signs");
		world.Data.SetParent(folder, world.Workspace);
		const Entity surface = world.Collector("SurfaceGui", folder);
		engine::gui::Surface state;
		state.Sizing = engine::gui::SurfaceSizingMode::FixedSize;
		state.CanvasSize = engine::core::Vector2{100.0f, 50.0f};
		state.On = engine::gui::Face::Front;
		world.Data.Set(surface, state);
		CHECK(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		const engine::gui::SpatialCanvas *placed = world.Resolved(surface);
		REQUIRE(placed != nullptr);
		CHECK(placed->Visible);
		CHECK(placed->Size.X == Approx(100.0f));
		CHECK(placed->AxisX.Magnitude() == Approx(2.0f));
		CHECK(placed->AxisY.Magnitude() == Approx(1.0f));
		const Vector3 centre = placed->Origin + placed->AxisX * 0.5f + placed->AxisY * 0.5f;
		CHECK(centre.X == Approx(0.0f).margin(1e-4));
		CHECK(centre.Y == Approx(0.0f).margin(1e-4));
	}
	{
		// ZOffset adds to the hairline bias, so two surfaces on one face are that far apart.
		// Front looks down -Z, so a positive offset moves further along it.
		World world("render_canvas.zoffset");
		const Entity part = world.Part(Vector3::Zero, Vector3{2.0f, 1.0f, 0.5f});
		const Entity plain = world.Collector("SurfaceGui", part);
		const Entity lifted = world.Collector("SurfaceGui", part);
		engine::gui::Surface state;
		state.On = engine::gui::Face::Front;
		world.Data.Set(plain, state);
		state.ZOffset = 0.25f;
		world.Data.Set(lifted, state);
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 2);
		const float apart = world.Resolved(plain)->Origin.Z - world.Resolved(lifted)->Origin.Z;
		CHECK(apart == Approx(0.25f).margin(0.001f));
	}
	{
		// MaxDistance is measured to the canvas centre, not the part origin. Past it the
		// component stays but goes invisible, and nothing under it is laid out.
		World world("render_canvas.surfacerange");
		world.Camera(Vector3::Zero, RIGHT_ANGLE);
		const Entity part = world.Part(Vector3{0.0f, 0.0f, -60.0f}, Vector3{2.0f, 1.0f, 0.5f});
		const Entity surface = world.Collector("SurfaceGui", part);
		engine::gui::Surface state;
		state.On = engine::gui::Face::Back;
		state.MaxDistance = 100.0f;
		world.Data.Set(surface, state);
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		REQUIRE(world.Resolved(surface) != nullptr);
		CHECK(world.Resolved(surface)->Visible);
		CHECK(world.Resolved(surface)->CurrentDistance == Approx(59.5f).margin(0.01f));

		state.MaxDistance = 50.0f;
		world.Data.Set(surface, state);
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		CHECK_FALSE(world.Resolved(surface)->Visible);
		const Entity frame = world.Data.CreateInstance(engine::gui::GuiClass("Frame"), "Panel");
		world.Data.SetParent(frame, surface);
		world.Data.Set(frame, engine::gui::Element{});
		engine::gui::Layout(world.Data, world.Display);
		const engine::gui::Resolved *resolved = world.Data.Get<engine::gui::Resolved>(frame);
		CHECK((resolved == nullptr || !resolved->Rendered));
	}
}

TEST_CASE("a billboard's canvas is studs against the camera, resolved every frame", "[render][canvas]") {
	{
		// Scale is studs and offset is pixels. A 90 degree field of view has tan(fov/2) = 1, so
		// at ten studs a 900 pixel viewport spans twenty studs: 45 pixels per stud. Twice as far
		// is half the size.
		World world("render_canvas.billboard");
		world.Camera(Vector3::Zero, RIGHT_ANGLE);
		const Entity near = world.Part(Vector3{0.0f, 0.0f, 10.0f}, Vector3{0.5f, 0.5f, 0.5f});
		const Entity far = world.Part(Vector3{0.0f, 0.0f, 20.0f}, Vector3{0.5f, 0.5f, 0.5f});
		engine::gui::Billboard state;
		state.Size = UDim2{2.0f, 20.0f, 1.0f, 0.0f}; // 2 studs + 20 px wide, 1 stud tall
		const Entity closer = world.Collector("BillboardGui", near);
		world.Data.Set(closer, state);
		const Entity further = world.Collector("BillboardGui", far);
		world.Data.Set(further, state);
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 2);
		const engine::gui::SpatialCanvas *a = world.Resolved(closer);
		const engine::gui::SpatialCanvas *b = world.Resolved(further);
		REQUIRE(a != nullptr);
		REQUIRE(b != nullptr);
		CHECK(a->Size.X == Approx(2.0f * 45.0f + 20.0f));
		CHECK(a->Size.Y == Approx(45.0f));
		CHECK(a->Size.Y == Approx(2.0f * b->Size.Y));
	}
	{
		// With no camera there is nothing to measure a stud against, so no component is written
		// and the layout falls back to the authored pixels.
		World world("render_canvas.nocamera");
		const Entity part = world.Part(Vector3{0.0f, 0.0f, 10.0f}, Vector3{0.5f, 0.5f, 0.5f});
		const Entity billboard = world.Collector("BillboardGui", part);
		engine::gui::Billboard state;
		state.Size = UDim2{4.0f, 200.0f, 4.0f, 50.0f};
		world.Data.Set(billboard, state);
		CHECK(ResolveSpatialCanvases(world.Data, world.Display) == 0);
		CHECK(world.Resolved(billboard) == nullptr);
		engine::gui::Layout(world.Data, world.Display);
		const engine::gui::Canvas *canvas = world.Data.Get<engine::gui::Canvas>(billboard);
		REQUIRE(canvas != nullptr);
		CHECK(canvas->Area.Width() == Approx(200.0f));
		CHECK(canvas->Area.Height() == Approx(50.0f));
	}
	{
		// With no anchor part it hangs at the origin plus its world offset.
		World world("render_canvas.unanchored");
		world.Camera(Vector3{0.0f, 0.0f, 20.0f}, 1.2f);
		const Entity folder =
			world.Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Folder")), "Tags");
		world.Data.SetParent(folder, world.Workspace);
		const Entity billboard = world.Collector("BillboardGui", folder);
		engine::gui::Billboard state;
		state.Size = UDim2{0.0f, 100.0f, 0.0f, 40.0f};
		state.StudsOffsetWorldSpace = Vector3{0.0f, 3.0f, 0.0f};
		world.Data.Set(billboard, state);
		CHECK(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		const engine::gui::SpatialCanvas *placed = world.Resolved(billboard);
		REQUIRE(placed != nullptr);
		CHECK(placed->Visible);
		CHECK(placed->Origin.X == Approx(0.0f).margin(1e-4));
		CHECK(placed->Origin.Y == Approx(3.0f));
		CHECK(placed->Origin.Z == Approx(0.0f).margin(1e-4));
	}
	{
		// On an attachment it hangs at the attachment's own point, through the part that holds it.
		World world("render_canvas.attachment");
		world.Camera(Vector3{0.0f, 0.0f, 20.0f}, 1.2f);
		const Entity part = world.Part(Vector3{4.0f, 1.0f, -2.0f}, Vector3{1.0f, 1.0f, 1.0f});
		const Entity point =
			world.Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Attachment")), "Damage");
		world.Data.GetMutable<engine::scene::Attachment>(point)->Frame.Position = Vector3{0.0f, 3.0f, 0.0f};
		world.Data.SetParent(point, part);
		const Entity billboard = world.Collector("BillboardGui", point);
		engine::gui::Billboard state;
		state.Size = UDim2{0.0f, 100.0f, 0.0f, 40.0f};
		world.Data.Set(billboard, state);
		CHECK(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		const engine::gui::SpatialCanvas *placed = world.Resolved(billboard);
		REQUIRE(placed != nullptr);
		CHECK(placed->Origin.X == Approx(4.0f));
		CHECK(placed->Origin.Y == Approx(4.0f));
		CHECK(placed->Origin.Z == Approx(-2.0f));
	}
	{
		// DistanceStep quantises the distance the size is computed from, SizeOffset moves the
		// anchor by a fraction of that size, and CurrentDistance is what a script reads.
		World world("render_canvas.billboardoffsets");
		world.Camera(Vector3::Zero, RIGHT_ANGLE);
		const Entity part = world.Part(Vector3{0.0f, 0.0f, -22.0f}, Vector3{1.0f, 1.0f, 1.0f});
		const Entity billboard = world.Collector("BillboardGui", part);
		engine::gui::Billboard state;
		state.Size = UDim2{4.0f, 0.0f, 2.0f, 0.0f};
		state.DistanceStep = 10.0f;
		world.Data.Set(billboard, state);
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		CHECK(world.Resolved(billboard)->CurrentDistance == Approx(20.0f));
		const Vector2 stepped = world.Resolved(billboard)->Size;

		state.DistanceStep = 0.0f;
		world.Data.Set(billboard, state);
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		CHECK(world.Resolved(billboard)->CurrentDistance == Approx(22.0f));
		CHECK(world.Resolved(billboard)->Size.X < stepped.X);

		const Vector3 centred = world.Resolved(billboard)->Origin;
		state.SizeOffset = Vector2{0.5f, 0.5f};
		world.Data.Set(billboard, state);
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
		const engine::gui::SpatialCanvas *shifted = world.Resolved(billboard);
		CHECK(shifted->Origin.X == Approx(centred.X - shifted->WorldSize.X * 0.5f).margin(0.001f));
		CHECK(shifted->Origin.Y == Approx(centred.Y + shifted->WorldSize.Y * 0.5f).margin(0.001f));
	}
	{
		// An explicit offscreen camera resolves billboards without replacing the player camera,
		// and works with no active camera at all.
		World world("render_canvas.explicit");
		const auto part = world.Part({0, 0, -10}, {1, 1, 1});
		const auto collector = world.Collector("BillboardGui", part);
		engine::gui::Billboard billboard;
		billboard.Size = {2, 0, 1, 0};
		world.Data.Set(collector, billboard);
		world.Camera({100, 0, 0}, .5f);
		const auto active = *world.Data.Resource<engine::scene::ActiveCamera>();
		const auto original = *world.Data.Get<engine::scene::Transform>(active.Entity);
		engine::scene::Camera camera;
		camera.FieldOfViewRadians = RIGHT_ANGLE;
		const CFrame frame;
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display, &camera, &frame) == 1);
		const auto *canvas = world.Resolved(collector);
		REQUIRE(canvas != nullptr);
		CHECK(canvas->Size.X == Approx(90));
		CHECK(canvas->Size.Y == Approx(45));
		CHECK(world.Data.Resource<engine::scene::ActiveCamera>()->Entity == active.Entity);
		CHECK(
			world.Data.Get<engine::scene::Transform>(active.Entity)->Frame.Position == original.Frame.Position
		);
		world.Data.SetResource(engine::scene::ActiveCamera{});
		REQUIRE(ResolveSpatialCanvases(world.Data, world.Display, &camera, &frame) == 1);
		CHECK(world.Resolved(collector)->Size == canvas->Size);

		// A flat camera shows 24 metres on 900 pixels from any distance, which is what a
		// lens of 70 degrees sees from 17.1.
		const auto face = world.Collector("SurfaceGui", part);
		engine::gui::Surface surface;
		surface.On = engine::gui::Face::Back;
		surface.MaxDistance = billboard.MaxDistance = 18.5f;
		world.Data.Set(face, surface);
		world.Data.Set(collector, billboard);
		camera.Projection = engine::scene::CameraProjection::Orthographic;
		camera.OrthographicSize = 24.0f;
		for (const float stand : {40.0f, 1990.0f}) {
			INFO("camera " << stand + 10.0f << " metres away");
			const CFrame far(Vector3{0.0f, 0.0f, stand});
			REQUIRE(ResolveSpatialCanvases(world.Data, world.Display, &camera, &far) == 2);
			for (const Entity gui : {collector, face}) {
				CHECK(world.Resolved(gui)->CurrentDistance == Approx(17.1378f).epsilon(1e-4));
				CHECK(world.Resolved(gui)->Visible);
			}
			CHECK(world.Resolved(collector)->Size.X == Approx(75.0f));
		}
	}
}

TEST_CASE("a moving camera compiles no interface whose canvases keep their size", "[render][canvas][cache]") {
	World world("render_canvas.moving_camera");
	const auto label = [&](Entity collector, const char *words) {
		const Entity made = world.Data.CreateInstance(engine::gui::GuiClass("TextLabel"), "Words");
		world.Data.SetParent(made, collector);
		engine::gui::Element element;
		element.Size = UDim2{1.0f, 0.0f, 1.0f, 0.0f};
		world.Data.Set(made, element);
		engine::gui::Label text = *world.Data.Get<engine::gui::Label>(made);
		text.Text = words;
		world.Data.Set(made, text);
	};
	// A sign on each of a row of balls, and a name tag sized in pixels.
	std::vector<Entity> balls;
	for (int index = 0; index < 4; index++) {
		balls.push_back(world.Part(Vector3{static_cast<float>(index) * 6.0f, 0.0f, 0.0f}, Vector3::One));
		label(world.Collector("SurfaceGui", balls.back()), "engine.Tree");
	}
	const Entity tag = world.Collector("BillboardGui", balls[0]);
	engine::gui::Billboard pixels;
	pixels.Size = UDim2{0.0f, 200.0f, 0.0f, 32.0f};
	pixels.MaxDistance = 60.0f;
	world.Data.Set(tag, pixels);
	label(tag, "Somebody");
	world.Camera(Vector3{0.0f, 2.0f, 20.0f}, RIGHT_ANGLE);
	const Entity eye = world.Data.Resource<engine::scene::ActiveCamera>()->Entity;

	engine::gui::Compiled list;
	engine::gui::CompileRequest request;
	request.Display = world.Display;
	const auto frame = [&] {
		(void)ResolveSpatialCanvases(world.Data, world.Display);
		return list.Rebuild(world.Data, request);
	};
	REQUIRE(frame());
	const size_t commands = list.Commands().Commands.size();
	REQUIRE(commands >= 5);
	const engine::gui::Compiled::WorkCounters before = list.Work();

	for (int step = 1; step <= 30; step++) {
		const auto distance = static_cast<float>(step);
		world.Data.Set(
			eye, engine::scene::Transform{CFrame(Vector3{distance * 0.3f, 2.0f, 20.0f - distance * 0.4f})}
		);
		world.Data.Set(balls[1], engine::scene::Transform{CFrame(Vector3{6.0f, distance * 0.1f, 0.0f})});
		CHECK_FALSE(frame());
	}
	CHECK(list.Rebuilds() == 1);
	CHECK(list.Work().Layouts == before.Layouts);
	// The placement did follow, which is all the draw needs.
	CHECK(world.Resolved(tag)->CurrentDistance < 15.0f);

	// A still camera writes nothing at all.
	const auto canvases = engine::ecs::Components::Of<engine::gui::SpatialCanvas>();
	const uint64_t writes = world.Data.ComponentMutationVersion(canvases);
	CHECK_FALSE(frame());
	CHECK(world.Data.ComponentMutationVersion(canvases) == writes);

	// Nor does a store that watches canvases miss one that was written, or hear of one that was
	// not. One on a ball that stands still, sized in pixels, changes only with the camera.
	world.Data.Observe(canvases);
	const Entity late = world.Collector("BillboardGui", balls[2]);
	world.Data.Set(late, pixels);
	(void)frame();
	const auto heard = [&] {
		std::vector<Entity> rows;
		world.Data.EachChanged<const engine::gui::SpatialCanvas>([&](Entity row, const auto &) {
			rows.push_back(row);
		});
		world.Data.ClearChanges();
		return rows;
	};
	CHECK(std::ranges::count(heard(), late) == 1);
	(void)frame();
	CHECK(heard().empty());
	world.Data.Set(balls[2], engine::scene::Transform{CFrame(Vector3{12.0f, 3.0f, 0.0f})});
	(void)frame();
	const std::vector<Entity> moved = heard();
	CHECK(std::ranges::count(moved, late) == 1);
	CHECK(std::ranges::count(moved, tag) == 0);
	CHECK(world.Resolved(late)->Origin.Y == Approx(3.0f));
	CHECK_FALSE(world.Data.ComponentMutationEscaped(canvases));
	world.Data.Destroy(late);
	(void)frame();

	// Out of range and back again are both changes of what is drawn.
	world.Data.Set(eye, engine::scene::Transform{CFrame(Vector3{0.0f, 2.0f, 200.0f})});
	REQUIRE(frame());
	CHECK(list.RebuiltBy() == "gui rebuilt by gui.SpatialCanvas");
	CHECK(list.Commands().Commands.size() < commands);
	world.Data.Set(eye, engine::scene::Transform{CFrame(Vector3{0.0f, 2.0f, 20.0f})});
	REQUIRE(frame());
	CHECK(list.Commands().Commands.size() == commands);

	// One measured in studs gets more pixels as it comes near, and its words are
	// set for the new size. The other canvases keep what they had.
	pixels.Size = UDim2{4.0f, 0.0f, 1.0f, 0.0f};
	world.Data.Set(tag, pixels);
	REQUIRE(frame());
	const engine::gui::Compiled::WorkCounters studs = list.Work();
	world.Data.Set(eye, engine::scene::Transform{CFrame(Vector3{0.0f, 2.0f, 10.0f})});
	REQUIRE(frame());
	CHECK(list.Work().CollectorsWalked == studs.CollectorsWalked + 1);
	CHECK(list.Work().CollectorsKept == studs.CollectorsKept + balls.size());
}

TEST_CASE("a sign stays where its part is drawn, in every frame between two ticks", "[render][canvas]") {
	World world("render_canvas.drawn_pose");
	const Entity head = world.Part(Vector3::Zero, Vector3{1.0f, 0.5f, 0.5f});
	world.Data.Set(head, engine::scene::PreviousTransform{});
	world.Data.Set(head, engine::scene::Rendered{});
	const Entity point =
		world.Data.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("Attachment")), "Point");
	world.Data.SetParent(point, head);
	world.Data.GetMutable<engine::scene::Attachment>(point)->Frame.Position = {0.0f, 2.0f, 0.0f};

	// As a name plate hangs: sized in pixels, so that no camera and no walk changes its size.
	engine::gui::Billboard plate;
	plate.Size = UDim2{0.0f, 200.0f, 0.0f, 32.0f};
	plate.ExtentsOffsetWorldSpace = plate.StudsOffsetWorldSpace = Vector3::YAxis;
	plate.AlwaysOnTop = true;
	const Entity name = world.Collector("BillboardGui", head);
	world.Data.Set(name, plate);
	const Entity mark = world.Collector("BillboardGui", point);
	plate.ExtentsOffsetWorldSpace = plate.StudsOffsetWorldSpace = Vector3::Zero;
	world.Data.Set(mark, plate);
	const Entity face = world.Collector("SurfaceGui", head);
	world.Camera(Vector3{0.0f, 2.0f, 20.0f}, RIGHT_ANGLE);

	engine::gui::Compiled list;
	engine::gui::CompileRequest request;
	request.Display = world.Display;
	engine::render::InterfacePass drawn;
	// What a host does in a frame. Whether the draw was given other places is the answer.
	const auto frame = [&](float alpha) {
		world.Data.SetFrame(0.004f, alpha);
		(void)ResolveSpatialCanvases(world.Data, world.Display);
		if (!list.Rebuild(world.Data, request)) return drawn.PlaceCanvases(world.Data);
		drawn.Submit(list.Commands(), {1600.0f, 900.0f}, {1600.0f, 900.0f}, world.Data, list.Signature());
		return true;
	};
	REQUIRE(frame(0.0f));
	const Vector3 corner = world.Resolved(face)->Origin;

	Vector3 before = Vector3::Zero;
	for (int tick = 1; tick <= 5; ++tick) {
		// It walks, and jumps in the third tick.
		const Vector3 now{static_cast<float>(tick) * 0.5f, tick == 3 ? 1.5f : 0.0f, 0.0f};
		world.Data.Set(head, engine::scene::PreviousTransform{CFrame(before)});
		world.Data.Set(head, engine::scene::Transform{CFrame(now)});
		for (const float alpha : {0.0f, 0.25f, 0.5f, 0.75f}) {
			const Vector3 body = before + (now - before) * alpha;
			CHECK((frame(alpha) || alpha == 0.0f));
			CHECK((world.Resolved(name)->Origin - (body + Vector3{0.0f, 1.5f, 0.0f})).Magnitude() < 1.0e-4f);
			CHECK((world.Resolved(mark)->Origin - (body + Vector3{0.0f, 2.0f, 0.0f})).Magnitude() < 1.0e-4f);
			CHECK((world.Resolved(face)->Origin - (body + corner)).Magnitude() < 1.0e-4f);
		}
		before = now;
	}
	// None of that was a new list, which is why the draw has to be told.
	CHECK(list.Rebuilds() == 1);

	// Standing and turned it is the same to the bit at every alpha, so nothing is told again.
	const CFrame turned = CFrame::FromEulerAnglesXYZ(0.3f, 0.7f, 0.1f);
	world.Data.Set(head, engine::scene::PreviousTransform{turned});
	world.Data.Set(head, engine::scene::Transform{turned});
	CHECK(frame(0.1f));
	for (const float alpha : {0.3f, 0.6f, 0.9f})
		CHECK_FALSE(frame(alpha));

	// One that is gone leaves the draw too, though no canvas was written.
	CHECK(drawn.HasWorldOverlay());
	world.Data.Destroy(name);
	world.Data.Destroy(mark);
	CHECK(drawn.PlaceCanvases(world.Data));
	CHECK_FALSE(drawn.HasWorldOverlay());
}

TEST_CASE("a window pointer projects onto an interactive surface canvas", "[render][canvas][input]") {
	World world("render_canvas.pointer");
	world.Camera(Vector3::Zero, RIGHT_ANGLE);

	const Entity part = world.Part(Vector3{0.0f, 0.0f, -10.0f}, Vector3{2.0f, 1.0f, 0.5f});
	const Entity surface = world.Collector("SurfaceGui", part);
	engine::gui::Surface state;
	state.On = engine::gui::Face::Back;
	state.CanvasSize = Vector2{400.0f, 200.0f};
	state.Active = true;
	world.Data.Set(surface, state);

	const Entity button = world.Data.CreateInstance(engine::gui::GuiClass("TextButton"), "Press");
	world.Data.SetParent(button, surface);

	REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
	engine::gui::DrawList list;
	engine::gui::DrawCommand command;
	command.Kind = engine::gui::DrawKind::Rectangle;
	command.Source = button;
	command.Collector = surface;
	command.Bounds = engine::core::Rect{0.0f, 0.0f, 400.0f, 200.0f};
	command.Clip = command.Bounds;
	list.Commands.push_back(command);

	engine::gui::Router router;
	engine::gui::Pointer windowPointer;
	windowPointer.Position = Vector2{world.Display.Width * 0.5f, world.Display.Height * 0.5f};
	engine::render::SpatialPointer pointer;
	REQUIRE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
	CHECK(pointer.Collector == surface);
	CHECK(pointer.Position.X == Approx(200.0f).margin(0.1f));
	CHECK(pointer.Position.Y == Approx(100.0f).margin(0.1f));

	const auto *active = world.Data.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	const auto *camera = world.Data.Get<engine::scene::Camera>(active->Entity);
	const auto *cameraTransform = world.Data.Get<engine::scene::Transform>(active->Entity);
	REQUIRE(camera != nullptr);
	REQUIRE(cameraTransform != nullptr);
	engine::render::SpatialDepthFrameInfo displayed;
	displayed.ViewProjection = engine::scene::ResolveCamera(
								   cameraTransform->Frame, *camera, world.Display.Width / world.Display.Height
	)
								   .ViewProjection;
	displayed.GeometryFrame = cameraTransform->Frame;
	displayed.Width = 800;
	displayed.Height = 450;
	const engine::scene::Camera savedCamera = *camera;
	const CFrame savedEye = cameraTransform->Frame;
	const auto guiFrame = router.CapturePointerFrame(world.Data, list);
	REQUIRE(guiFrame.Valid());
	REQUIRE(
		engine::render::MatchesSpatialCollectors(world.Data, guiFrame, world.Display, &savedCamera, &savedEye)
	);
	const auto originalPart = *world.Data.Get<engine::scene::Transform>(part);
	auto movedPart = originalPart;
	movedPart.Frame.Position.X += 1.0f;
	world.Data.Set(part, movedPart);
	CHECK_FALSE(
		engine::render::MatchesSpatialCollectors(world.Data, guiFrame, world.Display, &savedCamera, &savedEye)
	);
	CHECK(
		engine::render::SpatialCollectorResolvable(
			world.Data, surface, world.Display, &savedCamera, &savedEye
		)
	);
	auto disabledSurface = state;
	disabledSurface.Active = false;
	world.Data.Set(surface, disabledSurface);
	CHECK_FALSE(
		engine::render::SpatialCollectorResolvable(
			world.Data, surface, world.Display, &savedCamera, &savedEye
		)
	);
	world.Data.Set(surface, state);
	world.Data.Set(part, originalPart);
	const auto savedCanvas = *world.Resolved(surface);
	auto otherViewportCanvas = savedCanvas;
	otherViewportCanvas.Origin.X += 10.0f;
	world.Data.Set(surface, otherViewportCanvas);
	CHECK(
		engine::render::MatchesSpatialCollectors(world.Data, guiFrame, world.Display, &savedCamera, &savedEye)
	);
	world.Data.Set(surface, savedCanvas);
	world.Data.Set(button, engine::gui::SpatialCanvas{});
	CHECK_FALSE(
		engine::render::MatchesSpatialCollectors(world.Data, guiFrame, world.Display, &savedCamera, &savedEye)
	);
	world.Data.Remove<engine::gui::SpatialCanvas>(button);
	CHECK(
		engine::render::MatchesSpatialCollectors(world.Data, guiFrame, world.Display, &savedCamera, &savedEye)
	);
	uint32_t pixelX = 0, pixelY = 0;
	REQUIRE(engine::render::SpatialDepthPixel(world.Display, windowPointer, displayed, pixelX, pixelY));
	CHECK(pixelX == 400);
	CHECK(pixelY == 225);
	auto beyondScreen = windowPointer;
	beyondScreen.Position.X = world.Display.Width;
	CHECK_FALSE(engine::render::SpatialDepthPixel(world.Display, beyondScreen, displayed, pixelX, pixelY));
	engine::render::SpatialPickRay ray;
	REQUIRE(engine::render::MakeSpatialPickRay(world.Display, windowPointer, displayed, ray));
	engine::render::SpatialPickCandidate projected;
	const engine::render::SpatialCollector copied{surface, *world.Resolved(surface)};
	REQUIRE(engine::render::ProjectSpatialCollector(copied, displayed, ray, false, projected));
	CHECK(projected.Collector == pointer.Collector);
	CHECK(projected.Position.X == Approx(pointer.Position.X));
	CHECK(projected.Position.Y == Approx(pointer.Position.Y));
	CHECK(projected.DeviceDepth >= 0.0f);
	CHECK(projected.DeviceDepth <= 1.0f);
	REQUIRE(ray.HasPixelRay);
	auto edgeRay = ray;
	edgeRay.PixelOrigin = edgeRay.PixelOrigin + copied.Canvas.AxisX * 2.0f;
	engine::render::SpatialPickCandidate edgeCandidate;
	CHECK_FALSE(engine::render::ProjectSpatialCollector(copied, displayed, edgeRay, false, edgeCandidate));
	CHECK(engine::render::ProjectSpatialCollector(copied, displayed, edgeRay, true, edgeCandidate));
	auto tilted = copied;
	tilted.Canvas.AxisX.Z += tilted.Canvas.AxisX.X * 0.5f;
	tilted.Canvas.Normal = tilted.Canvas.AxisX.Cross(tilted.Canvas.AxisY).Unit();
	if (tilted.Canvas.Normal.Dot(copied.Canvas.Normal) < 0.0f)
		tilted.Canvas.Normal = tilted.Canvas.Normal * -1.0f;
	engine::render::SpatialPickCandidate tiltedCandidate;
	REQUIRE(engine::render::ProjectSpatialCollector(tilted, displayed, ray, false, tiltedCandidate));
	auto centerRay = ray;
	centerRay.Origin = ray.PixelOrigin;
	centerRay.Direction = ray.PixelDirection;
	centerRay.Length = ray.PixelLength;
	centerRay.HasPixelRay = false;
	engine::render::SpatialPickCandidate centerCandidate;
	REQUIRE(engine::render::ProjectSpatialCollector(tilted, displayed, centerRay, true, centerCandidate));
	CHECK(tiltedCandidate.DeviceDepth == Approx(centerCandidate.DeviceDepth));
	engine::render::SpatialPickSelection selection;
	const float nearerDepth = std::nextafter(projected.DeviceDepth, 0.0f);
	CHECK_FALSE(engine::render::ConsiderSpatialCandidate(selection, projected, 1, nearerDepth));
	CHECK(engine::render::ConsiderSpatialCandidate(selection, projected, 1, projected.DeviceDepth));
	auto onTop = projected;
	onTop.AlwaysOnTop = true;
	CHECK(engine::render::ConsiderSpatialCandidate(selection, onTop, 1, {}));
	CHECK_FALSE(engine::render::ConsiderSpatialCandidate(selection, onTop, 1, {}));
	CHECK(engine::render::ConsiderSpatialCandidate(selection, onTop, 2, {}));
	selection = {};
	CHECK(engine::render::ConsiderSpatialCandidate(selection, projected, 1, {}, true));
	auto outside = windowPointer;
	outside.Position.X += 500.0f;
	REQUIRE(engine::render::MakeSpatialPickRay(world.Display, outside, displayed, ray));
	CHECK_FALSE(engine::render::ProjectSpatialCollector(copied, displayed, ray, false, projected));
	CHECK(engine::render::ProjectSpatialCollector(copied, displayed, ray, true, projected));

	// A viewport can display a camera and aspect unrelated to the world's active eye.
	engine::scene::Camera viewportLens;
	viewportLens.FieldOfViewRadians = 1.57079632679f;
	const CFrame viewportFrame(Vector3{0.5f, 0.0f, 0.0f});
	const auto viewportPointer = engine::render::RouteGuiPointer(
		world.Data, list, world.Display, router, windowPointer, &viewportLens, &viewportFrame, 1.0f
	);
	CHECK(viewportPointer.Collector == surface);
	CHECK(viewportPointer.Position.X == Approx(250.0f).margin(0.1f));
	windowPointer.Position.X += 20.0f;
	const auto squarePointer = engine::render::RouteGuiPointer(
		world.Data, list, world.Display, router, windowPointer, &viewportLens, &viewportFrame, 1.0f
	);
	const auto widePointer = engine::render::RouteGuiPointer(
		world.Data, list, world.Display, router, windowPointer, &viewportLens, &viewportFrame, 2.0f
	);
	CHECK(squarePointer.Collector == surface);
	CHECK(widePointer.Collector == surface);
	CHECK(widePointer.Position.X > squarePointer.Position.X);
	viewportLens.FieldOfViewRadians = 0.78539816339f;
	const auto narrowLensPointer = engine::render::RouteGuiPointer(
		world.Data, list, world.Display, router, windowPointer, &viewportLens, &viewportFrame, 1.0f
	);
	CHECK(narrowLensPointer.Collector == surface);
	CHECK(narrowLensPointer.Position.X < squarePointer.Position.X);
	windowPointer.Position.X -= 20.0f;
	viewportLens.FarPlane = 5.0f;
	CHECK_FALSE(
		engine::render::ResolveSpatialPointer(
			world.Data, list, world.Display, windowPointer, router, pointer, &viewportLens, &viewportFrame
		)
	);
	viewportLens.FarPlane = 20.0f;
	CHECK(
		engine::render::ResolveSpatialPointer(
			world.Data, list, world.Display, windowPointer, router, pointer, &viewportLens, &viewportFrame
		)
	);

	// The draw pass measures the canvas origin from the camera, not the ray
	// length to the point under the pointer.
	const auto originalCanvas = *world.Data.Get<engine::gui::SpatialCanvas>(surface);
	auto limitedCanvas = originalCanvas;
	limitedCanvas.MaxDistance = 9.6f;
	REQUIRE(limitedCanvas.Origin.Magnitude() > limitedCanvas.MaxDistance);
	world.Data.Set(surface, limitedCanvas);
	CHECK_FALSE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
	const CFrame geometryNear(Vector3{0.0f, 0.0f, -2.0f});
	CHECK(
		engine::render::ResolveSpatialPointer(
			world.Data,
			list,
			world.Display,
			windowPointer,
			router,
			pointer,
			nullptr,
			nullptr,
			0.0f,
			&geometryNear
		)
	);
	// A flat camera reaches what it draws from any distance: 7.1 metres here.
	engine::scene::Camera flatLens;
	flatLens.Projection = engine::scene::CameraProjection::Orthographic;
	flatLens.OrthographicSize = 10.0f;
	flatLens.FarPlane = 4000.0f;
	for (const float stand : {40.0f, 1990.0f}) {
		INFO("camera at " << stand);
		const CFrame flatFrame(Vector3{0.0f, 0.0f, stand});
		CHECK(
			engine::render::ResolveSpatialPointer(
				world.Data, list, world.Display, windowPointer, router, pointer, &flatLens, &flatFrame
			)
		);
	}
	world.Data.Set(surface, originalCanvas);
	const CFrame geometryBehind(Vector3{0.0f, 0.0f, -20.0f});
	CHECK_FALSE(
		engine::render::ResolveSpatialPointer(
			world.Data,
			list,
			world.Display,
			windowPointer,
			router,
			pointer,
			nullptr,
			nullptr,
			0.0f,
			&geometryBehind
		)
	);

	const Entity fartherSurface = world.Collector("SurfaceGui", part);
	const Entity fartherButton = world.Data.CreateInstance(engine::gui::GuiClass("TextButton"), "Farther");
	REQUIRE(world.Data.SetParent(fartherButton, fartherSurface));
	auto nearTop = originalCanvas;
	nearTop.AlwaysOnTop = true;
	world.Data.Set(surface, nearTop);
	auto farTop = nearTop;
	farTop.Origin.Z -= 1.0f;
	world.Data.Set(fartherSurface, farTop);
	auto fartherCommand = command;
	fartherCommand.Source = fartherButton;
	fartherCommand.Collector = fartherSurface;
	list.Commands.push_back(fartherCommand);
	REQUIRE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
	CHECK(pointer.Collector == fartherSurface);
	auto lateCommand = command;
	lateCommand.Bounds = engine::core::Rect{0.0f, 0.0f, 20.0f, 20.0f};
	list.Commands.push_back(lateCommand);
	REQUIRE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
	CHECK(pointer.Collector == fartherSurface);
	list.Commands.back().Bounds = command.Bounds;
	list.Commands.back().Clip = engine::core::Rect{0.0f, 0.0f, 20.0f, 20.0f};
	REQUIRE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
	CHECK(pointer.Collector == fartherSurface);
	list.Commands.back().Clip = command.Clip;
	list.Commands.back().Transparency = 1.0f;
	REQUIRE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
	CHECK(pointer.Collector == surface);
	list.Commands.pop_back();
	farTop.AlwaysOnTop = false;
	world.Data.Set(fartherSurface, farTop);
	REQUIRE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
	CHECK(pointer.Collector == surface);
	world.Data.DestroyInstance(fartherSurface);
	list.Commands.pop_back();
	world.Data.Set(surface, originalCanvas);

	// **And the same click misses once the surface stops taking input**, which
	// is Roblox's default and the reason `Active` is a property rather than an
	// assumption: a decorative sign must not intercept the shot aimed at what is
	// behind it.
	state.Active = false;
	world.Data.Set(surface, state);
	REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
	CHECK_FALSE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, pointer)
	);
}

// A lens far from the origin has no far plane, so a ray cannot end on one.
TEST_CASE("a pointer has a ray at any distance from the origin", "[render][canvas][input]") {
	World world("canvas-far-ray");
	engine::scene::Camera lens;
	engine::gui::Pointer pointer;
	pointer.Inside = true;
	const float width = world.Display.Width, height = world.Display.Height;
	for (const float away : {0.0f, 1.0e4f, 1.0e5f, 2.0e6f}) {
		CAPTURE(away);
		const CFrame eye(Vector3{away * 0.6f, away * -0.5f, away * 0.4f});
		engine::render::SpatialDepthFrameInfo frame;
		frame.ViewProjection = engine::scene::ResolveCamera(eye, lens, width / height).ViewProjection;
		frame.CameraFrame = frame.GeometryFrame = eye;
		frame.Width = uint32_t(width);
		frame.Height = uint32_t(height);
		engine::render::SpatialPickRay middle, aside;
		pointer.Position = {width * 0.5f, height * 0.5f};
		REQUIRE(engine::render::MakeSpatialPickRay(world.Display, pointer, frame, middle));
		pointer.Position = {width * 0.75f, height * 0.5f};
		REQUIRE(engine::render::MakeSpatialPickRay(world.Display, pointer, frame, aside));
		CHECK(middle.Direction.Dot(Vector3{0.0f, 0.0f, -1.0f}) > 0.99999f);
		const float slope = std::tan(lens.FieldOfViewRadians * 0.5f) * width / height * 0.5f;
		CHECK(aside.Direction.X / -aside.Direction.Z == Approx(slope).epsilon(0.001));
		CHECK((middle.Origin - eye.Position).Magnitude() < 1.0f + away * 1.0e-6f);
		CHECK(middle.Length > 100.0f);
	}
}

TEST_CASE("a spatial scrolling frame accepts its background drag and wheel", "[render][canvas][input]") {
	World world("render_canvas.scrolling");
	world.Camera(Vector3::Zero, 1.57079632679f);
	const Entity part = world.Part(Vector3{0.0f, 0.0f, -10.0f}, Vector3{2.0f, 1.0f, 0.5f});
	const Entity surface = world.Collector("SurfaceGui", part);
	engine::gui::Surface surfaceState;
	surfaceState.On = engine::gui::Face::Back;
	surfaceState.CanvasSize = Vector2{400.0f, 200.0f};
	surfaceState.Active = true;
	world.Data.Set(surface, surfaceState);

	const Entity frame = world.Data.CreateInstance(engine::gui::GuiClass("ScrollingFrame"), "Scroll");
	REQUIRE(world.Data.SetParent(frame, surface));
	engine::gui::Scrolling scrolling;
	scrolling.CanvasSize = UDim2{0.0f, 400.0f, 0.0f, 800.0f};
	world.Data.Set(frame, scrolling);
	engine::gui::ScrollState scrollState;
	scrollState.WindowSize = Vector2{400.0f, 200.0f};
	scrollState.CanvasSize = Vector2{400.0f, 800.0f};
	world.Data.Set(frame, scrollState);
	engine::gui::Resolved resolved;
	resolved.AbsoluteSize = scrollState.WindowSize;
	resolved.Clip = engine::core::Rect{0.0f, 0.0f, 400.0f, 200.0f};
	resolved.Rendered = true;
	world.Data.Set(frame, resolved);

	REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);
	engine::gui::DrawList list;
	engine::gui::DrawCommand command;
	command.Source = frame;
	command.Collector = surface;
	command.Bounds = resolved.Clip;
	command.Clip = resolved.Clip;
	list.Commands.push_back(command);

	engine::gui::Router router;
	engine::gui::Pointer windowPointer;
	windowPointer.Position = Vector2{world.Display.Width * 0.5f, world.Display.Height * 0.5f};
	engine::render::SpatialPointer spatial;
	SECTION("passive pointer") {
		CHECK_FALSE(
			engine::render::ResolveSpatialPointer(
				world.Data, list, world.Display, windowPointer, router, spatial
			)
		);
		return;
	}
	SECTION("press outside surface") {
		windowPointer.Down = true;
		windowPointer.Position.Y -= 110.0f;
		CHECK_FALSE(
			engine::render::ResolveSpatialPointer(
				world.Data, list, world.Display, windowPointer, router, spatial
			)
		);
		return;
	}
	SECTION("background press") {
		windowPointer.Down = true;
	}
	SECTION("wheel") {
		windowPointer.Wheel = -1.0f;
	}

	REQUIRE(
		engine::render::ResolveSpatialPointer(world.Data, list, world.Display, windowPointer, router, spatial)
	);
	CHECK(spatial.Collector == surface);
	const Vector2 windowStart = windowPointer.Position;
	windowPointer.Position = spatial.Position;
	windowPointer.Collector = spatial.Collector;
	router.Update(world.Data, list, windowPointer);
	if (windowPointer.Down) {
		REQUIRE(router.CanvasHeld() == frame);
		windowPointer.Position = windowStart + Vector2{0.0f, -10.0f};
		REQUIRE(
			engine::render::ResolveSpatialPointer(
				world.Data, list, world.Display, windowPointer, router, spatial
			)
		);
		windowPointer.Position = spatial.Position;
		windowPointer.Collector = spatial.Collector;
		router.Update(world.Data, list, windowPointer);
		CHECK(world.Data.Get<engine::gui::Scrolling>(frame)->CanvasPosition.Y > 0.0f);
		windowPointer.Position = windowStart + Vector2{0.0f, -110.0f};
		REQUIRE(
			engine::render::ResolveSpatialPointer(
				world.Data, list, world.Display, windowPointer, router, spatial
			)
		);
		CHECK(spatial.Position.Y < 0.0f);
		windowPointer.Position = spatial.Position;
		router.Update(world.Data, list, windowPointer);
		CHECK(router.CanvasHeld() == frame);
	} else {
		CHECK(world.Data.Get<engine::gui::Scrolling>(frame)->CanvasPosition.Y > 0.0f);
	}
}

TEST_CASE("an off-axis billboard pointer matches the drawn quad", "[render][canvas][input]") {
	World world("render_canvas.billboard_pointer");
	world.Camera(Vector3::Zero, 1.57079632679f);
	const Entity collector = world.Collector("BillboardGui", world.Workspace);
	const Entity button = world.Data.CreateInstance(engine::gui::GuiClass("TextButton"), "Button");
	REQUIRE(world.Data.SetParent(button, collector));
	engine::gui::SpatialCanvas canvas;
	canvas.Kind = engine::gui::SpatialCanvasKind::Billboard;
	canvas.Interactive = true;
	canvas.Origin = Vector3{6.0f, 1.0f, -10.0f};
	canvas.Size = Vector2{200.0f, 100.0f};
	canvas.BillboardStuds = Vector2{0.5f, 0.25f};
	canvas.BillboardPixels = Vector2{180.0f, 90.0f};
	canvas.WorldSize = Vector2{5.0f, 2.5f};
	world.Data.Set(collector, canvas);

	engine::gui::DrawList list;
	engine::gui::DrawCommand command;
	command.Source = button;
	command.Collector = collector;
	command.Bounds = engine::core::Rect{0.0f, 0.0f, canvas.Size.X, canvas.Size.Y};
	command.Clip = command.Bounds;
	list.Commands.push_back(command);

	engine::scene::Camera lens;
	lens.FieldOfViewRadians = 1.57079632679f;
	const CFrame frame(Vector3{1.0f, 0.0f, 0.0f});
	CFrame geometryFrame = CFrame::Angles(0.0f, 0.2f, 0.0f);
	geometryFrame.Position = Vector3{-1.0f, 0.0f, 0.0f};
	const float aspect = world.Display.Width / world.Display.Height;
	const auto matrix = engine::scene::ResolveCamera(frame, lens, aspect).ViewProjection;
	const Vector3 up = geometryFrame.UpVector();
	const auto quad = engine::render::BillboardQuad(
		canvas.Origin,
		geometryFrame.RightVector(),
		up,
		geometryFrame.Position - canvas.Origin,
		canvas.BillboardStuds,
		canvas.BillboardPixels,
		engine::render::CanvasPixelsPerStud(matrix, canvas.Origin, up, world.Display.Height),
		geometryFrame.LookVector() * -1.0f
	);
	const Vector3 target = quad.Origin + quad.AxisX * 0.8f + quad.AxisY * 0.25f;
	const glm::vec4 clip = matrix * glm::vec4{target.X, target.Y, target.Z, 1.0f};
	engine::gui::Pointer pointer;
	pointer.Position = Vector2{
		(clip.x / clip.w + 1.0f) * world.Display.Width * 0.5f,
		(1.0f - clip.y / clip.w) * world.Display.Height * 0.5f,
	};
	engine::gui::Router router;
	const auto routed = engine::render::RouteGuiPointer(
		world.Data, list, world.Display, router, pointer, &lens, &frame, aspect, &geometryFrame
	);
	REQUIRE(routed.Collector == collector);
	CHECK(routed.Position.X == Approx(canvas.Size.X * 0.8f).margin(0.1f));
	CHECK(routed.Position.Y == Approx(canvas.Size.Y * 0.25f).margin(0.1f));
	engine::render::SpatialDepthFrameInfo scaledFrame;
	scaledFrame.ViewProjection = matrix;
	scaledFrame.GeometryFrame = geometryFrame;
	scaledFrame.Width = static_cast<uint32_t>(world.Display.Width * 2.0f);
	scaledFrame.Height = static_cast<uint32_t>(world.Display.Height * 2.0f);
	engine::render::SpatialPickRay scaledRay;
	REQUIRE(engine::render::MakeSpatialPickRay(world.Display, pointer, scaledFrame, scaledRay));
	engine::render::SpatialPickCandidate scaledCandidate;
	REQUIRE(
		engine::render::ProjectSpatialCollector(
			{collector, canvas}, scaledFrame, scaledRay, false, scaledCandidate
		)
	);
	CHECK(scaledCandidate.Position.X == Approx(routed.Position.X).margin(0.1f));
	CHECK(scaledCandidate.Position.Y == Approx(routed.Position.Y).margin(0.1f));
}

TEST_CASE("a spatial drag detector accepts its inactive frame", "[render][canvas][input]") {
	World world("render_canvas.detector");
	world.Camera(Vector3::Zero, 1.57079632679f);
	const Entity part = world.Part(Vector3{0.0f, 0.0f, -10.0f}, Vector3{2.0f, 1.0f, 0.5f});
	const Entity surface = world.Collector("SurfaceGui", part);
	engine::gui::Surface surfaceState;
	surfaceState.On = engine::gui::Face::Back;
	surfaceState.CanvasSize = Vector2{400.0f, 200.0f};
	surfaceState.Active = true;
	world.Data.Set(surface, surfaceState);
	const Entity frame = world.Data.CreateInstance(engine::gui::GuiClass("Frame"), "DragTarget");
	REQUIRE(world.Data.SetParent(frame, surface));
	const Entity detector = world.Data.CreateInstance(engine::gui::GuiClass("UIDragDetector"), "Drag");
	REQUIRE(world.Data.SetParent(detector, frame));
	world.Data.Set(detector, engine::gui::DragDetector{});
	engine::gui::Resolved resolved;
	resolved.AbsoluteSize = Vector2{400.0f, 200.0f};
	resolved.Clip = engine::core::Rect{0.0f, 0.0f, 400.0f, 200.0f};
	resolved.Rendered = true;
	world.Data.Set(frame, resolved);
	REQUIRE(ResolveSpatialCanvases(world.Data, world.Display) == 1);

	engine::gui::DrawList list;
	engine::gui::DrawCommand command;
	command.Source = frame;
	command.Collector = surface;
	command.Bounds = resolved.Clip;
	command.Clip = resolved.Clip;
	list.Commands.push_back(command);
	engine::gui::Router router;
	engine::gui::Pointer pointer;
	pointer.Down = true;
	pointer.Position = Vector2{world.Display.Width * 0.5f, world.Display.Height * 0.5f};
	engine::render::SpatialPointer spatial;
	REQUIRE(engine::render::ResolveSpatialPointer(world.Data, list, world.Display, pointer, router, spatial));
	pointer.Position = spatial.Position;
	pointer.Collector = spatial.Collector;
	router.Update(world.Data, list, pointer);
	CHECK(router.DragHeld() == detector);
}
