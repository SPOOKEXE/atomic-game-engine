// The surface mask brush: strokes, their undo and their way to another editor,
// the panel driven through a backend-free ImGui frame, and the overlay.

#include "SurfaceMaskBrush.hpp"

#include "EditSession.hpp"
#include "EditorState.hpp"
#include "PanelPicture.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <studio/Editor.hpp>
#include <studio/Projection.hpp>

TEST_SUITE_ID("studio.surface_masks")
TEST_DEPENDS("engine.scene.surface-masks")
TEST_DEPENDS("studio.commands")
TEST_DEPENDS("studio.editstream")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

namespace studio {
	struct SurfaceMaskProbe {
		static void Open(Editor &editor, engine::world::WorldId world, Vector3 eye) {
			editor.RegisterOperators();
			editor.Active = world;
			editor.SelectionWorld = world;
			editor.Commands = std::make_unique<CommandLog>(*editor.Universe);
			auto &slot = editor.Overlays[0];
			slot.Presented = true;
			slot.PresentedWorld = world;
			slot.PresentedFrame = CFrame(eye) * CFrame::Angles(-1.5707963f, 0.0f, 0.0f);
			slot.PresentedLens.FieldOfViewRadians = 1.0f;
			slot.Width = ImGui::GetIO().DisplaySize.x;
			slot.Height = ImGui::GetIO().DisplaySize.y;
			slot.Drawn = true;
			editor.ViewportHovered = true;
		}
		static void DrawPanel(Editor &editor) {
			editor.ShowSurfaceMasks = true;
			editor.DrawSurfaceMasks();
		}
		static void Paint(Editor &editor, bool on) {
			editor.CurrentTool = on ? Editor::ToolMode::PaintMask : Editor::ToolMode::Select;
		}
		static bool Painting(const Editor &editor) {
			return editor.CurrentTool == Editor::ToolMode::PaintMask;
		}
		static void ClosePanel(Editor &editor) {
			editor.ShowSurfaceMasks = false;
		}
		// The whole overlay pass, as a frame runs it. A press begins the gesture
		// `DrawViewport` would begin.
		static void DrawViewport(Editor &editor, engine::world::WorldId world) {
			editor.Overlays[0].List = ImGui::GetBackgroundDrawList();
			if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
				const ImVec2 at = ImGui::GetIO().MousePos;
				editor.SurfaceGesture = {.Active = true, .World = world, .Start = {at.x, at.y}};
			}
			editor.DrawViewportOverlays();
		}
		static ImVec2 OnScreen(Editor &editor, Vector3 at) {
			glm::vec2 point{};
			REQUIRE(editor.ProjectionFor(0).WorldToPanel(at, point));
			return {point.x, point.y};
		}
		static CommandLog &Log(Editor &editor) {
			return *editor.Commands;
		}
		static SurfaceMaskPanel &Panel(Editor &editor) {
			return editor.State->SurfaceMasks;
		}
		static void Select(Editor &editor, engine::world::WorldId world, std::vector<Entity> chosen) {
			editor.SelectionWorld = world;
			editor.Selection = std::move(chosen);
		}
		static size_t SelectedCount(const Editor &editor) {
			return editor.Selection.size();
		}
		struct Shown {
			size_t Lines = 0;
			size_t Faces = 0;
		};
		static Shown Show(Editor &editor, engine::world::WorldId world, Vector3 eye) {
			std::vector<engine::render::AdornmentLine> lines;
			std::shared_ptr<const std::vector<engine::render::AdornmentFace>> faces;
			editor.Universe->Enter(world, [&](Store &store) {
				editor.ShowMaskPaint(0, store, eye, lines, faces);
			});
			return {lines.size(), faces != nullptr ? faces->size() : 0};
		}
	};
}

using studio::SurfaceMaskProbe;

namespace {
	const Vector3 UP{0.0f, 1.0f, 0.0f};
	const Name GRASS("Vegetation");

	Entity Floor(Store &store, const Vector3 &at, const Vector3 &size) {
		const Entity part = MakePart(store, {.Frame = CFrame(at), .Size = size, .Simulated = false});
		REQUIRE(store.SetParent(part, WorkspaceOf(store)));
		return part;
	}
	float WeightAt(const Store &store, Entity part, const Vector3 &at) {
		return SampleSurfaceMask(store, part, GRASS, at, UP);
	}
	Ray Down(float x, float z = 0.0f) {
		return Ray{{x, 50.0f, z}, UP * -1.0f};
	}
	studio::MaskBrushSettings Brush(float radius) {
		studio::MaskBrushSettings settings;
		settings.Mask = GRASS;
		settings.Radius = radius;
		return settings;
	}

	// Finishes a stroke the way the editor does: one recording round it.
	bool Finish(
		engine::world::Universe &worlds,
		engine::world::WorldId world,
		studio::CommandLog &log,
		studio::MaskStroke &stroke
	) {
		stroke.World = world;
		const auto recording = log.TryBeginRecording(studio::NameOfStroke(stroke));
		REQUIRE(recording);
		bool changed = false;
		worlds.Enter(world, [&](Store &store) { changed = studio::FinishMaskStroke(store, stroke, &log); });
		REQUIRE(log.FinishRecording(
			*recording, changed ? studio::FinishOperation::Commit : studio::FinishOperation::Cancel
		));
		return changed;
	}
}

TEST_CASE(
	"a stroke is even however fast it was, and one undo step over two parts", "[studio][surface-masks]"
) {
	editsession::Fixture fixture;
	editsession::Editor editor;
	Entity left, right;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		left = Floor(store, {-10.0f, 0.0f, 0.0f}, {20.0f, 1.0f, 10.0f});
		right = Floor(store, {10.0f, 1.0f, 0.0f}, {20.0f, 1.0f, 10.0f});
	});
	studio::MaskStroke stroke;
	// One move of the pointer right across both.
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		REQUIRE(BeginMaskStroke(store, stroke, Brush(2.0f), false, Down(-15.0f)));
		ExtendMaskStroke(store, stroke, [](float at) { return Down(-15.0f + 30.0f * at); });
		for (float x = -15.0f; x <= 15.0f; x += 0.5f)
			CHECK(WeightAt(store, x < 0.0f ? left : right, {x, x < 0.0f ? 0.5f : 1.5f, 0.0f}) > 0.95f);
	});
	const auto painted = [&](Entity part) {
		bool wears = false;
		editor.Worlds.Enter(editor.Scene, [&](Store &store) { wears = store.Has<SurfaceMasks>(part); });
		return wears;
	};
	REQUIRE(Finish(editor.Worlds, editor.Scene, editor.Log, stroke));
	CHECK_FALSE(stroke.Active);
	REQUIRE(editor.Log.Undo());
	CHECK_FALSE(painted(left));
	CHECK_FALSE(painted(right));
	REQUIRE(editor.Log.Redo());
	CHECK(painted(left));
	CHECK(painted(right));

	// Held to one surface, and erasing by the modifier.
	studio::MaskBrushSettings only = Brush(2.0f);
	only.OnlyThisSurface = true;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		REQUIRE(BeginMaskStroke(store, stroke, only, true, Down(-15.0f)));
		ExtendMaskStroke(store, stroke, [](float at) { return Down(-15.0f + 30.0f * at); });
		// The pointer went off the part in one move, and the part is erased up to
		// its edge all the same.
		for (float x = -15.0f; x < 0.0f; x += 0.5f)
			CHECK(WeightAt(store, left, {x, 0.5f, 0.0f}) < 0.05f);
		CHECK(WeightAt(store, right, {1.0f, 1.5f, 0.0f}) > 0.95f);
		CHECK(WeightAt(store, right, {12.0f, 1.5f, 0.0f}) > 0.95f);

		// Given up, it leaves what was there.
		CancelMaskStroke(store, stroke);
		CHECK(WeightAt(store, left, {-12.0f, 0.5f, 0.0f}) > 0.95f);
		CHECK_FALSE(stroke.Active);

		// Off the part and back on in one move each, it is even on the way in too.
		REQUIRE(BeginMaskStroke(store, stroke, only, true, Down(-1.0f)));
		ExtendMaskStroke(store, stroke, [](float at) { return Down(-1.0f + 11.0f * at); });
		ExtendMaskStroke(store, stroke, [](float at) { return Down(10.0f - 25.0f * at); });
		for (float x = -15.0f; x < 0.0f; x += 0.5f)
			CHECK(WeightAt(store, left, {x, 0.5f, 0.0f}) < 0.05f);
		CancelMaskStroke(store, stroke);

		// Nothing under the pointer begins nothing.
		CHECK_FALSE(BeginMaskStroke(store, stroke, only, false, Down(200.0f)));
	});
	// A stroke that changes nothing is no step.
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		REQUIRE(BeginMaskStroke(store, stroke, Brush(1.0f), false, Down(-10.0f)));
	});
	CHECK_FALSE(Finish(editor.Worlds, editor.Scene, editor.Log, stroke));
}

TEST_CASE("two editors painting one part keep each other's strokes", "[studio][surface-masks]") {
	editsession::Fixture fixture;
	editsession::Session session;
	REQUIRE(session.Connect());
	const Entity made = session.Host.Insert(session.Host.Workspace(), "Ground");
	session.Host.Resize(made, 40.0f);
	session.Settle();
	const studio::InstancePath path = [&] {
		studio::InstancePath found;
		session.Host.Worlds.Enter(session.Host.Scene, [&](Store &store) {
			found = studio::PathOf(store, made);
		});
		return found;
	}();
	const Entity theirs = session.Guest.Find(path);
	REQUIRE(theirs != engine::ecs::NULL_ENTITY);

	const auto paint = [](editsession::Editor &editor, float x) {
		studio::MaskStroke stroke;
		editor.Worlds.Enter(editor.Scene, [&](Store &store) {
			REQUIRE(BeginMaskStroke(store, stroke, Brush(2.0f), false, Down(x)));
		});
		REQUIRE(Finish(editor.Worlds, editor.Scene, editor.Log, stroke));
	};
	const auto weight = [](editsession::Editor &editor, Entity part, float x) {
		float read = 0.0f;
		editor.Worlds.Enter(editor.Scene, [&](Store &store) {
			read = WeightAt(store, part, {x, 20.0f, 0.0f});
		});
		return read;
	};
	// Both at once, before either has heard of the other.
	paint(session.Host, -10.0f);
	paint(session.Guest, 10.0f);
	session.Settle(32);
	for (const float x : {-10.0f, 10.0f}) {
		CHECK(weight(session.Host, made, x) > 0.95f);
		CHECK(weight(session.Guest, theirs, x) > 0.95f);
	}
	// The guest takes its own stroke back, and the host's stays on both.
	REQUIRE(session.Guest.Log.Undo());
	session.Settle(32);
	CHECK(weight(session.Host, made, 10.0f) == 0.0f);
	CHECK(weight(session.Guest, theirs, 10.0f) == 0.0f);
	CHECK(weight(session.Host, made, -10.0f) > 0.95f);
	CHECK(weight(session.Guest, theirs, -10.0f) > 0.95f);
}

TEST_CASE("the panel and the brush paint a part in the viewport", "[studio][surface-masks]") {
	editsession::Fixture fixture;
	panelpicture::Context context({420.0f, 420.0f});
	studio::Editor editor;
	editor.Universe = std::make_unique<engine::world::Universe>();
	const auto world = editor.Universe->Create({.Name = Name("studio.surface-masks")});
	const Vector3 eye{0.0f, 30.0f, 0.0f};
	SurfaceMaskProbe::Open(editor, world, eye);
	Entity ground;
	editor.Universe->Enter(world, [&](Store &store) {
		InstallServices(store);
		ground = Floor(store, {0.0f, -0.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
	});
	auto &panel = SurfaceMaskProbe::Panel(editor);
	studio::CommandLog &log = SurfaceMaskProbe::Log(editor);
	const auto read = [&](const std::function<void(Store &)> &body) { editor.Universe->Enter(world, body); };
	const auto weight = [&](const Vector3 &at) {
		float held = 0.0f;
		read([&](Store &store) { held = WeightAt(store, ground, at); });
		return held;
	};

	// --- the panel ------------------------------------------------------------
	const auto draw = [&] { SurfaceMaskProbe::DrawPanel(editor); };
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	panel.NewMask = "Vegetation";
	panel.NewColour = {1.0f, 0.0f, 0.0f};
	panel.Brush.Radius = 3.0f;
	// Finds a widget by its label and presses it.
	const auto press = [&](const char *label) {
		panelpicture::Frame(draw);
		ImGuiWindow *window = ImGui::FindWindowByName("Surface Masks");
		REQUIRE(window != nullptr);
		const ImGuiID wanted = window->GetID(label);
		for (float y = 0.0f; y < 420.0f; y += 6.0f)
			for (float x = 4.0f; x < 420.0f; x += 12.0f) {
				panelpicture::Frame(draw, {x, y});
				if (GImGui->HoveredId != wanted) continue;
				panelpicture::Click(draw, {x, y});
				return;
			}
		FAIL("no widget " << label);
	};
	press("Add");
	CHECK(panel.Brush.Mask == GRASS);
	CHECK(panel.NewMask.empty());
	read([&](Store &store) {
		CHECK(NamedSurfaceMasks(store) == std::vector<Name>{GRASS});
		CHECK(SurfaceMaskColour(store, GRASS) == engine::core::Color3{1.0f, 0.0f, 0.0f});
	});
	press("Paint");
	CHECK(SurfaceMaskProbe::Painting(editor));

	// --- the brush ------------------------------------------------------------
	const auto viewport = [&](Vector3 at, bool down) {
		panelpicture::Frame(
			[&] { SurfaceMaskProbe::DrawViewport(editor, world); },
			SurfaceMaskProbe::OnScreen(editor, at),
			down
		);
	};
	viewport({-8.0f, 0.0f, 0.0f}, false);
	REQUIRE(panel.Pointed);
	CHECK((panel.Pointed->At.Position - Vector3{-8.0f, 0.0f, 0.0f}).Magnitude() < 0.1f);
	CHECK(SurfaceMaskProbe::Show(editor, world, eye).Lines > 0);
	viewport({-8.0f, 0.0f, 0.0f}, true);
	CHECK(panel.Stroke.Active);
	for (const float x : {-4.0f, 0.0f, 4.0f, 8.0f})
		viewport({x, 0.0f, 0.0f}, true);
	viewport({8.0f, 0.0f, 0.0f}, false);
	CHECK_FALSE(panel.Stroke.Active);
	for (float x = -8.0f; x <= 8.0f; x += 1.0f)
		CHECK(weight({x, 0.0f, 0.0f}) > 0.95f);
	CHECK(weight({0.0f, 0.0f, 8.0f}) == 0.0f);

	// Escape takes back the stroke under way and nothing before it.
	viewport({0.0f, 0.0f, 9.0f}, false);
	viewport({0.0f, 0.0f, 9.0f}, true);
	CHECK(weight({0.0f, 0.0f, 9.0f}) > 0.95f);
	ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
	viewport({0.0f, 0.0f, 9.0f}, true);
	ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
	viewport({0.0f, 0.0f, 9.0f}, false);
	CHECK(weight({0.0f, 0.0f, 9.0f}) == 0.0f);
	CHECK(weight({0.0f, 0.0f, 0.0f}) > 0.95f);

	// Ctrl erases.
	ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, true);
	viewport({0.0f, 0.0f, 0.0f}, false);
	viewport({0.0f, 0.0f, 0.0f}, true);
	viewport({0.0f, 0.0f, 0.0f}, false);
	ImGui::GetIO().AddKeyEvent(ImGuiMod_Ctrl, false);
	viewport({0.0f, 0.0f, 0.0f}, false);
	CHECK(weight({0.0f, 0.0f, 0.0f}) == 0.0f);
	REQUIRE(log.Undo());
	CHECK(weight({0.0f, 0.0f, 0.0f}) > 0.95f);
	REQUIRE(log.Undo());
	CHECK(weight({-8.0f, 0.0f, 0.0f}) == 0.0f);
	REQUIRE(log.Redo());
	CHECK(weight({-8.0f, 0.0f, 0.0f}) > 0.95f);

	// --- the overlay ----------------------------------------------------------
	const auto shown = SurfaceMaskProbe::Show(editor, world, eye);
	CHECK(shown.Faces > 100);
	const auto *kept = panel.Overlays[0].Faces.get();
	const auto first = panel.Overlays[0].Faces->front().Corners[0];
	CHECK(SurfaceMaskProbe::Show(editor, world, eye).Faces == shown.Faces);
	CHECK(panel.Overlays[0].Faces.get() == kept);
	CHECK(first.Y > 0.0f);
	CHECK(first.Y < 0.2f);
	panel.ShowPaint = false;
	CHECK(SurfaceMaskProbe::Show(editor, world, eye).Faces == 0);
	panel.ShowPaint = true;
	SurfaceMaskProbe::Paint(editor, false);
	SurfaceMaskProbe::ClosePanel(editor);
	const auto hidden = SurfaceMaskProbe::Show(editor, world, eye);
	CHECK(hidden.Faces == 0);
	CHECK(hidden.Lines == 0);

	// --- the selection and the list -------------------------------------------
	SurfaceMaskProbe::Select(editor, world, {ground});
	press("Fill selection");
	CHECK(weight({15.0f, 0.0f, 15.0f}) == Catch::Approx(1.0f));
	panelpicture::Frame(draw);
	panelpicture::SavePanelPicture("surface-masks");
	press("Clear selection");
	read([&](Store &store) { CHECK_FALSE(store.Has<SurfaceMasks>(ground)); });
	REQUIRE(log.Undo());
	CHECK(weight({15.0f, 0.0f, 15.0f}) == Catch::Approx(1.0f));
	REQUIRE(log.Undo());
	CHECK(weight({15.0f, 0.0f, 15.0f}) == 0.0f);
	CHECK(weight({-8.0f, 0.0f, 0.0f}) > 0.95f);
}

TEST_CASE("the overlay stays within what a viewport draws", "[studio][surface-masks]") {
	editsession::Fixture fixture;
	editsession::Editor editor;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		const Entity ground = Floor(store, {0.0f, -0.5f, 0.0f}, {300.0f, 1.0f, 300.0f});
		REQUIRE(FillSurface(store, ground, GRASS, 1.0f, UP).Surfaces == 1);
		studio::MaskOverlay overlay;
		overlay.Build(store, {0.0f, 10.0f, 0.0f}, GRASS);
		CHECK(overlay.Partial);
		CHECK(overlay.Reach >= 16.0f);
		CHECK(overlay.Faces->size() <= studio::MAXIMUM_OVERLAY_CELLS);
		CHECK(overlay.Faces->size() > 1000);
		for (const auto &face : *overlay.Faces)
			CHECK(std::abs(face.Corners[0].X) <= overlay.Reach + 1.0f);
	});
}

TEST_CASE("a kept overlay is the one made anew after every edit", "[studio][surface-masks]") {
	editsession::Fixture fixture;
	editsession::Editor editor;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		const Entity ground = Floor(store, {0.0f, -0.5f, 0.0f}, {40.0f, 1.0f, 40.0f});
		const Entity crate = Floor(store, {30.0f, 0.0f, 0.0f}, {4.0f, 4.0f, 4.0f});
		const Entity bystander = Floor(store, {0.0f, 20.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
		REQUIRE(FillSurface(store, ground, GRASS, 1.0f, UP).Surfaces == 1);
		REQUIRE(FillSurface(store, crate, GRASS, 0.5f).Surfaces == 1);

		Vector3 eye{0.0f, 10.0f, 0.0f};
		studio::MaskOverlay kept;
		const auto matches = [&] {
			kept.Build(store, eye, GRASS);
			studio::MaskOverlay fresh;
			fresh.Build(store, eye, GRASS);
			CHECK(kept.Reach == fresh.Reach);
			CHECK(kept.Partial == fresh.Partial);
			REQUIRE(kept.Faces->size() == fresh.Faces->size());
			bool same = true;
			for (size_t at = 0; at < fresh.Faces->size(); at++) {
				const auto &a = (*kept.Faces)[at], &b = (*fresh.Faces)[at];
				same = same && std::ranges::equal(a.Corners, b.Corners) && a.Colour == b.Colour &&
					   a.Transparency == b.Transparency && a.AlwaysOnTop == b.AlwaysOnTop;
			}
			CHECK(same);
		};
		const auto place = [&](Entity part, const Vector3 &at) { store.Set(part, Transform{CFrame(at)}); };
		matches();
		CHECK(kept.Faces->size() > 6400);

		// A part without paint moves and the camera drifts within its block.
		const auto *faces = kept.Faces.get();
		place(bystander, {0.0f, 25.0f, 0.0f});
		eye.X += 1.0f;
		kept.Build(store, eye, GRASS);
		CHECK(kept.Faces.get() == faces);

		eye = {60.0f, 10.0f, 3.0f};
		matches();
		CHECK(kept.Faces.get() != faces);
		place(crate, {30.0f, 3.0f, 9.0f});
		matches();
		store.Set(crate, Bounds{{3.0f, 2.0f, 1.0f}});
		matches();
		const MaskStamp stamp{{3.0f, 0.0f, 3.0f}, UP};
		MaskBrush brush;
		brush.Mask = GRASS;
		brush.Mode = MaskBrushMode::Erase;
		REQUIRE(PaintSurfaces(store, brush, {&stamp, 1}).Surfaces == 1);
		matches();
		REQUIRE(SetSurfaceMaskColour(store, GRASS, {0.0f, 0.0f, 1.0f}));
		matches();
		store.DestroyInstance(crate);
		matches();
		REQUIRE(ClearSurface(store, ground, GRASS));
		matches();
		CHECK(kept.Faces->empty());

		// More paint than is drawn, with the search beginning from another reach.
		const Entity wide = Floor(store, {0.0f, -0.5f, 0.0f}, {300.0f, 1.0f, 300.0f});
		REQUIRE(FillSurface(store, wide, GRASS, 1.0f, UP).Surfaces == 1);
		eye = {0.0f, 10.0f, 0.0f};
		matches();
		CHECK(kept.Partial);
		eye = {500.0f, 10.0f, 0.0f};
		matches();
	});
}
