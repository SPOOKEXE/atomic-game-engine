// The lighting suite: one scene at a time and nothing of the last one in the next, a panel whose
// every row does what it says, and a server that takes no nonsense from a client.

#include "LightingSuite.hpp"

#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <map>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.lighting")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scene.raytrace-options")
TEST_DEPENDS("engine.scripthost.scripting")

namespace {
	using engine::core::Name;
	using engine::core::Vector2;
	using engine::ecs::Entity;
	using engine::ecs::NULL_ENTITY;
	using engine::examples::testing::LightingSuite;

	constexpr std::array SCENES{"ColourRoom", "MirrorRoom", "Courtyard", "NeonHall", "Causeway", "LampField"};

	// The panel, drawn and pointed at the way a client does it.
	struct Panel {
		LightingSuite &Suite;
		engine::gui::CompileRequest Request;
		engine::gui::Compiled Compiled;
		engine::gui::Router Router;
		Entity Screen = NULL_ENTITY;
		Vector2 Last;
		uint8_t Held = 0;
		uint32_t Contact = 0;
		Vector2 Landed;

		explicit Panel(LightingSuite &suite, float width = 1280.0f, float height = 5000.0f, bool open = true)
			: Suite(suite) {
			const auto *local = Suite.World.Resource<engine::scene::LocalPlayer>();
			REQUIRE(local != nullptr);
			Screen = Suite.World.FindFirstChild(
				Suite.World.FindFirstChild(local->Instance, "PlayerGui"), "LightingPanel"
			);
			REQUIRE(Screen != NULL_ENTITY);
			Request.ScreenGuis = engine::gui::ScreenGuiSource::PlayerGui;
			Request.Viewer = local->Instance;
			Request.Display.Width = width;
			Request.Display.Height = height;
			if (!open) return;
			// Every section open, so that each row is where a pointer reaches it.
			for (const char *section : {"Picture", "Sun and fog", "Lamps"})
				Click(Find("Head", Find(section)));
		}

		void Draw() {
			Request.Hovered = Router.Hovered();
			Request.Pressed = Router.Pressed();
			Compiled.Rebuild(Suite.World, Request);
		}

		Entity Find(std::string_view name, Entity under = NULL_ENTITY) const {
			return Suite.World.FindFirstChild(under == NULL_ENTITY ? Screen : under, name, true);
		}

		std::string Text(Entity entity) const {
			const auto *label = Suite.World.Get<engine::gui::Label>(entity);
			return label != nullptr ? label->Text : std::string{};
		}

		const engine::gui::Resolved &Box(Entity entity) {
			Draw();
			const auto *box = Suite.World.Get<engine::gui::Resolved>(entity);
			REQUIRE(box != nullptr);
			return *box;
		}

		// @param across How far along the control, from 0 to 1.
		void Point(Entity entity, float across, bool down) {
			const auto &box = Box(entity);
			engine::gui::Pointer pointer;
			pointer.Position = {
				box.AbsolutePosition.X + box.AbsoluteSize.X * across,
				box.AbsolutePosition.Y + box.AbsoluteSize.Y * 0.5f
			};
			pointer.Down = down;
			pointer.ScreenOnly = true;
			const auto events = Router.Update(Suite.World, Compiled.Commands(), pointer);
			std::vector<engine::gui::GuiEvent> copied(events.begin(), events.end());
			Suite.Runtime->DeliverGuiEvents(copied);
			// The device as well, which a drag past the control's edge goes by.
			engine::scene::InputState input;
			input.MouseDelta = pointer.Position - Last;
			input.MousePosition = Last = pointer.Position;
			input.PreviousButtons = Held;
			input.Buttons = Held = down ? 1 : 0;
			Suite.World.SetResource(input);
			Suite.Tick();
			input.MouseDelta = {};
			input.PreviousButtons = Held;
			Suite.World.SetResource(input);
		}

		// A finger, which the router and the input service both hear of.
		void Finger(Vector2 at, engine::scene::TouchEventKind kind) {
			using engine::scene::TouchEventKind;
			Draw();
			if (kind == TouchEventKind::Started) {
				++Contact;
				Landed = at;
			}
			engine::gui::Pointer pointer;
			pointer.Position = at;
			pointer.Down = kind != TouchEventKind::Ended;
			pointer.Finger = Contact;
			pointer.Tapped = !pointer.Down && (at - Landed).Magnitude() < 4.0f;
			pointer.ScreenOnly = true;
			const auto events = Router.Update(Suite.World, Compiled.Commands(), pointer);
			std::vector<engine::gui::GuiEvent> copied(events.begin(), events.end());
			Suite.Runtime->DeliverGuiEvents(copied);
			engine::scene::TouchEvent event;
			event.Kind = kind;
			event.Contact = Contact;
			event.Position = at;
			event.StartPosition = Landed;
			Suite.World.ResourceMutable<engine::scene::TouchState>()->Push(event);
			Suite.Tick();
		}

		void Swipe(Vector2 from, Vector2 to) {
			using engine::scene::TouchEventKind;
			Finger(from, TouchEventKind::Started);
			for (int step = 1; step <= 6; ++step)
				Finger(from + (to - from) * (static_cast<float>(step) / 6.0f), TouchEventKind::Moved);
			Finger(to, TouchEventKind::Ended);
			Suite.Tick(50);
		}

		Vector2 Middle(Entity entity) {
			REQUIRE(entity != NULL_ENTITY);
			const auto &box = Box(entity);
			return box.AbsolutePosition + box.AbsoluteSize * 0.5f;
		}

		void Click(Entity entity) {
			REQUIRE(entity != NULL_ENTITY);
			Point(entity, 0.5f, true);
			Point(entity, 0.5f, false);
			// The server hears of it and the panel looks again.
			Suite.Tick(50);
		}

		void Drag(Entity entity, float from, float to) {
			REQUIRE(entity != NULL_ENTITY);
			Point(entity, from, true);
			Point(entity, to, true);
			Point(entity, to, false);
			Suite.Tick(50);
		}

		// All that a row shows, so two of these differ when the row does.
		std::string Look(Entity row) {
			Draw();
			std::string look;
			Suite.World.EachDescendant(row, [&](Entity entity) {
				look += Text(entity);
				if (const auto *back = Suite.World.Get<engine::gui::Background>(entity))
					look += std::to_string(back->Color.R) + "," + std::to_string(back->Color.B) + ";";
				if (const auto *box = Suite.World.Get<engine::gui::Resolved>(entity))
					look += std::to_string(static_cast<int>(box->AbsolutePosition.X)) + "|";
			});
			return look;
		}

		std::string Look(std::string_view row) {
			return Look(Find(row));
		}

		// "Print settings": what the scene is lit by, as Luau.
		std::string Printed() {
			Click(Find("Print"));
			engine::ecs::AttributeValue text;
			REQUIRE(engine::ecs::GetAttribute(Suite.World, Screen, Name("Printed"), text));
			return text.String;
		}

		void Choose(const std::string &scene) {
			const Entity row = Find("Scene");
			Click(Find("Open", row));
			Click(Find(scene, row));
			REQUIRE(Suite.Scene(scene) != NULL_ENTITY);
		}
	};

	// How many instances of each class the world holds.
	std::map<std::string, size_t> Census(engine::ecs::Store &store) {
		std::map<std::string, size_t> counts;
		store.EachRoot([&](Entity root) {
			store.EachDescendant(root, [&](Entity entity) {
				counts[std::string(engine::ecs::Classes::Describe(store.ClassOf(entity)).Name.Text())]++;
			});
		});
		return counts;
	}

	// The causeway's sun moves until it is told to stand still.
	std::string WithoutHour(std::string text) {
		if (const size_t at = text.find("Lighting.ClockTime"); at != std::string::npos)
			text.erase(at, text.find('\n', at) - at);
		return text;
	}
}

TEST_CASE("each lighting scene leaves nothing behind for the next", "[examples][scene][lighting]") {
	LightingSuite suite;
	const bool loaded = suite.Load("");
	INFO(suite.Error);
	REQUIRE(loaded);
	suite.Tick(5);
	Panel panel(suite);
	// The room of the picture is what a visitor sees first.
	REQUIRE(suite.Scene("ColourRoom") != NULL_ENTITY);

	std::map<std::string, std::map<std::string, size_t>> counts;
	std::map<std::string, std::string> settings;
	for (int round = 0; round < 2; ++round) {
		for (const char *scene : SCENES) {
			INFO(scene << " in round " << round);
			panel.Choose(scene);
			for (const char *other : SCENES)
				CHECK((suite.Scene(other) != NULL_ENTITY) == (std::string_view(other) == scene));
			// Its lights stand still from here, so that two looks at it are of the same thing.
			panel.Click(panel.Find("Hit", panel.Find("Moving")));
			if (round == 0) {
				counts[scene] = Census(suite.World);
				settings[scene] = WithoutHour(panel.Printed());
				CHECK(settings[scene].find(scene) != std::string::npos);
			} else {
				CHECK(counts[scene] == Census(suite.World));
				CHECK(settings[scene] == WithoutHour(panel.Printed()));
			}
			// Now change the lot, for the scene after it to be untouched by.
			for (const char *part : {"Shadows", "Fog"})
				panel.Click(panel.Find("Hit", panel.Find(part)));
			for (const char *part : {"Bloom", "Brightness", "Exposure", "LampPower"})
				panel.Drag(panel.Find("Track", panel.Find(part)), 0.2f, 0.9f);
			CHECK(suite.Runtime->LastError().empty());
		}
	}
}

TEST_CASE("every row of the lighting panel changes what it says", "[examples][scene][lighting]") {
	LightingSuite suite;
	// A scene with lamps to count, lit in the way that leaves no row idle.
	const bool loaded = suite.Load("Scene=LampField,Mode=Quality,RaytraceUpscaler=FSR1,Fog=true");
	INFO(suite.Error);
	REQUIRE(loaded);
	suite.Tick(5);
	Panel panel(suite);

	size_t switches = 0, sliders = 0, choices = 0;
	std::vector<Entity> rows;
	const Entity list = panel.Find("List");
	for (const char *section : {"Light", "Rays", "Picture", "Sun and fog", "Lamps"}) {
		const Entity holder = panel.Find("Rows", panel.Find(section, list));
		REQUIRE(holder != NULL_ENTITY);
		suite.World.EachChild(holder, [&](Entity row) { rows.push_back(row); });
	}
	for (const Entity row : rows) {
		const std::string name(suite.World.InstanceNameOf(row).Text());
		INFO(name);
		if (const Entity cells = panel.Find("Cells", row); cells != NULL_ENTITY) {
			++choices;
			std::vector<Entity> each;
			suite.World.EachChild(cells, [&](Entity cell) { each.push_back(cell); });
			REQUIRE(each.size() >= 2);
			for (const Entity cell : each) {
				panel.Click(cell);
				for (const Entity other : each) {
					const bool lit = suite.World.Get<engine::gui::Background>(other)->Color.R > 0.9f;
					CHECK(lit == (other == cell));
				}
			}
			if (name == "RaytraceMode") panel.Click(each[0]);
		} else if (const Entity track = panel.Find("Track", row); track != NULL_ENTITY) {
			++sliders;
			panel.Drag(track, 0.5f, 0.25f);
			const std::string low = panel.Look(row);
			panel.Drag(track, 0.5f, 0.75f);
			CHECK(panel.Look(row) != low);
		} else if (const Entity box = panel.Find("Box", row); box != NULL_ENTITY) {
			++switches;
			const std::string before = panel.Look(row);
			panel.Click(panel.Find("Hit", row));
			CHECK(panel.Look(row) != before);
			panel.Click(panel.Find("Hit", row));
			CHECK(panel.Look(row) == before);
		}
		CHECK(suite.Runtime->LastError().empty());
	}
	CHECK(switches == 8);
	CHECK(choices == 6);
	CHECK(sliders == 19);

	// What the rows say is what the engine draws with.
	const auto rays = engine::scene::RaytraceOptionsOf(suite.World);
	REQUIRE(rays);
	CHECK(rays->Upscaler == engine::scene::RaytraceUpscaler::FSR2);
	CHECK(rays->ResolutionScale == Catch::Approx(0.8f).margin(0.03));
	CHECK(rays->Bounces == 6);
	size_t lit = 0;
	suite.World.Each<const engine::scene::Light>([&](Entity, const engine::scene::Light &light) {
		lit += light.Enabled ? 1 : 0;
	});
	CHECK(lit == 2 * 192);
	const auto *active = suite.World.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);

	// The engine's own frames are all in the list.
	panel.Click(panel.Find("Open", panel.Find("Mode")));
	for (const Name frame : engine::graph::BuiltinFrames()) {
		INFO(frame.Text());
		if (frame.Text().starts_with("Default") && frame != Name("Default PBR")) continue;
		bool found = false;
		for (const char *key :
			 {"Raster", "RasterUpscaled", "FramePerformance", "FrameQuality", "FramePaths"}) {
			panel.Click(panel.Find(key, panel.Find("Mode")));
			found = found || engine::scene::RenderingProfileOf(suite.World) == frame;
			panel.Click(panel.Find("Open", panel.Find("Mode")));
		}
		CHECK(found);
	}
}

TEST_CASE("printed lighting settings light another world the same way", "[examples][scene][lighting]") {
	std::string printed;
	engine::scene::RaytraceOptions wanted;
	{
		LightingSuite suite;
		REQUIRE(suite.Load(
			"Scene=NeonHall,Mode=Performance,RaytraceBounces=5,RaytraceUpscaler=FSR2,Bloom=1.5,"
			"Exposure=-2,Shadows=false"
		));
		suite.Tick(5);
		Panel panel(suite);
		printed = panel.Printed();
		const auto rays = engine::scene::RaytraceOptionsOf(suite.World);
		REQUIRE(rays);
		wanted = *rays;
		CHECK(wanted.Bounces == 5);
		// What a player has for their own picture is in it too.
		CHECK(printed.find("Exposure -2 stops") != std::string::npos);
		CHECK(printed.find("RenderFeatureDisableMask = 1") != std::string::npos);
	}
	INFO(printed);
	LightingSuite other;
	REQUIRE(other.Load("Panel=false"));
	REQUIRE(other.Runtime->Run(printed, "printed"));
	CHECK(engine::scene::RaytraceOptionsOf(other.World) == wanted);
}

TEST_CASE("the lighting suite's server takes only what the panel can send", "[examples][scene][lighting]") {
	LightingSuite suite;
	REQUIRE(suite.Load("Scene=Courtyard,Panel=false"));
	suite.Tick(5);
	const auto before = Census(suite.World);
	const auto send = [&](std::string_view arguments) {
		const std::string code = "game:GetService(\"ReplicatedStorage\").LightingControl:FireServer(" +
								 std::string(arguments) + ")";
		INFO(code);
		const bool ran = suite.Runtime->Run(code, "sender");
		INFO(suite.Runtime->LastError());
		REQUIRE(ran);
		suite.Tick(3);
		CHECK(suite.Runtime->LastError().empty());
	};
	for (const char *bad :
		 {"",
		  "nil, nil",
		  "\"Scene\", \"Nowhere\"",
		  "\"Scene\", {}",
		  "\"Set\", \"Mode\", \"Fast\"",
		  "\"Set\", \"Mode\", 3",
		  "\"Set\", \"RaytraceBounces\", 0/0",
		  "\"Set\", \"RaytraceBounces\", \"9\"",
		  "\"Set\", \"Shadows\", false",
		  "\"Set\", \"Source\", \"x\"",
		  "\"Destroy\", \"World\""})
		send(bad);
	CHECK(engine::scene::RenderingProfileOf(suite.World) == Name("Ray Traced Quality"));
	CHECK(before == Census(suite.World));

	// Too far is held to the end of the range, and a flood of scenes is work for a few only.
	send("\"Set\", \"Mode\", \"Quality\"");
	send("\"Set\", \"RaytraceBounces\", 1e9");
	const auto rays = engine::scene::RaytraceOptionsOf(suite.World);
	REQUIRE(rays);
	CHECK(rays->Bounces == 8);
	const auto built = [&] {
		engine::ecs::AttributeValue count;
		const Entity state =
			suite.World.FindFirstChild(suite.World.FindFirstRoot("ReplicatedStorage"), "LightingSuite");
		REQUIRE(engine::ecs::GetAttribute(suite.World, state, Name("Built"), count));
		return count.Double;
	};
	const double start = built();
	REQUIRE(suite.Runtime->Run(
		"for _ = 1, 40 do game:GetService(\"ReplicatedStorage\").LightingControl:FireServer(\"Scene\", "
		"\"ColourRoom\") end",
		"flood"
	));
	suite.Tick(3);
	CHECK(built() > start);
	// The second may turn while they come in.
	CHECK(built() <= start + 8);
}

TEST_CASE("the lighting panel is worked with a finger", "[examples][scene][lighting]") {
	LightingSuite suite;
	engine::scene::TouchState touches;
	touches.Enabled = true;
	REQUIRE(suite.Load("Scene=LampField,Mode=Quality"));
	// As on a device that says what it is after the first frame.
	suite.World.SetResource(engine::scene::InputState{});
	suite.Tick(2);
	suite.World.SetResource(touches);
	suite.Tick(2);
	Panel panel(suite, 844.0f, 390.0f, false);

	// The picture first, and the panel for a tap.
	const auto *shown = suite.World.Get<engine::gui::Element>(panel.Find("List"));
	REQUIRE(shown != nullptr);
	CHECK_FALSE(shown->Visible);
	const Vector2 fold = panel.Middle(panel.Find("Fold"));
	panel.Swipe(fold, fold);
	CHECK(suite.World.Get<engine::gui::Element>(panel.Find("List"))->Visible);
	const auto frame = panel.Box(panel.Find("Panel"));
	CHECK(frame.AbsolutePosition.X > 844.0f * 0.5f);
	CHECK(frame.AbsolutePosition.Y + frame.AbsoluteSize.Y <= 390.0f);
	CHECK(panel.Box(panel.Find("Hit", panel.Find("Shadows"))).AbsoluteSize.Y >= 36.0f);
	CHECK(panel.Box(panel.Find("Print")).AbsoluteSize.Y >= 36.0f);

	// Up over the rows moves the list, until the slider is there.
	const Entity track = panel.Find("Track", panel.Find("RaytraceBounces"));
	const auto reached = [&] {
		const float y = panel.Middle(track).Y;
		return y > 120.0f && y < 300.0f;
	};
	const Vector2 list = panel.Middle(panel.Find("List"));
	for (int swipe = 0; swipe < 20 && !reached(); ++swipe)
		panel.Swipe(list + Vector2{0.0f, 40.0f}, list - Vector2{0.0f, 40.0f});
	REQUIRE(reached());
	const auto bounces = [&] {
		const auto rays = engine::scene::RaytraceOptionsOf(suite.World);
		REQUIRE(rays);
		return static_cast<int>(rays->Bounces);
	};
	CHECK(bounces() == 4);
	// A finger that lands on a slider and goes up is still scrolling.
	Vector2 at = panel.Middle(track);
	panel.Swipe(at, at - Vector2{0.0f, 30.0f});
	CHECK(bounces() == 4);
	at = panel.Middle(track);
	panel.Swipe(at, at + Vector2{400.0f, 0.0f});
	CHECK(bounces() == 8);
	CHECK(suite.Runtime->LastError().empty());
}
