// `Highlight`: its class and properties, which instance it covers, whether it
// draws, what `CollectHighlights` hands a renderer, and that it survives a save.
//
// The pixels are `render`'s, and `render/tests/HighlightGpu.cpp` checks them.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Highlights.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.gui.highlights")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Color3;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

using namespace engine::gui;

namespace {
	struct World {
		Store Data;
		Entity Workspace;

		explicit World(std::string_view name) : Data(name) {
			RegisterGuiClasses();
			Workspace = Bare(std::string(WORKSPACE));
		}

		Entity Bare(const std::string &name, Entity parent = NULL_ENTITY) {
			const Entity made = Data.CreateInstance(Classes::Find(Name("Instance")), name);
			if (parent != NULL_ENTITY) Data.SetParent(made, parent);
			return made;
		}

		Entity Highlighted(Entity parent) {
			const Entity made = Data.CreateInstance(GuiClass("Highlight"), "Highlight");
			Data.SetParent(made, parent);
			return made;
		}
	};
}

TEST_CASE("a Highlight is an Instance with Roblox's properties and defaults", "[gui][highlights]") {
	World world("highlights.class");
	const Entity highlight = world.Highlighted(world.Workspace);

	CHECK(world.Data.IsA(highlight, Classes::Find(Name("Instance"))));
	CHECK_FALSE(world.Data.IsA(highlight, GuiClass("GuiBase3d")));
	CHECK(Classes::Describe(GuiClass("Highlight")).Creatable);

	Color3 fill;
	REQUIRE(world.Data.GetProperty(highlight, Name("FillColor"), &fill, sizeof(fill)));
	CHECK(fill.R == 1.0f);
	CHECK(fill.G == 0.0f);
	Color3 outline;
	REQUIRE(world.Data.GetProperty(highlight, Name("OutlineColor"), &outline, sizeof(outline)));
	CHECK(outline.B == 1.0f);
	float fillTransparency = 0.0f;
	REQUIRE(world.Data.GetProperty(highlight, Name("FillTransparency"), &fillTransparency, sizeof(float)));
	CHECK(fillTransparency == 0.5f);
	float outlineTransparency = 1.0f;
	REQUIRE(
		world.Data.GetProperty(highlight, Name("OutlineTransparency"), &outlineTransparency, sizeof(float))
	);
	CHECK(outlineTransparency == 0.0f);
	bool enabled = false;
	REQUIRE(world.Data.GetProperty(highlight, Name("Enabled"), &enabled, sizeof(enabled)));
	CHECK(enabled);
	Name depth;
	REQUIRE(world.Data.GetProperty(highlight, Name("DepthMode"), &depth, sizeof(depth)));
	CHECK(depth == Name("AlwaysOnTop"));
	Entity adornee{99};
	REQUIRE(world.Data.GetProperty(highlight, Name("Adornee"), &adornee, sizeof(adornee)));
	CHECK(adornee == NULL_ENTITY);

	// An enum property refuses a member the set does not have.
	const Name occluded("Occluded");
	REQUIRE(world.Data.SetProperty(highlight, Name("DepthMode"), &occluded, sizeof(occluded)));
	CHECK(world.Data.Get<Highlight>(highlight)->DepthMode == HighlightDepthMode::Occluded);
	const Name wrong("Behind");
	CHECK_FALSE(world.Data.SetProperty(highlight, Name("DepthMode"), &wrong, sizeof(wrong)));
}

TEST_CASE("a highlight covers its adornee, else its parent, and never a dead target", "[gui][highlights]") {
	World world("highlights.adornee");
	const Entity model = world.Bare("Model", world.Workspace);
	const Entity parented = world.Highlighted(model);
	CHECK(HighlightAdornee(world.Data, parented) == model);
	CHECK(HighlightDrawn(world.Data, parented));

	const Entity target = world.Bare("Target", world.Workspace);
	const Entity aimed = world.Highlighted(world.Workspace);
	world.Data.GetMutable<Highlight>(aimed)->Adornee = target;
	CHECK(HighlightAdornee(world.Data, aimed) == target);

	world.Data.Destroy(target);
	CHECK(HighlightAdornee(world.Data, aimed) == NULL_ENTITY);
	CHECK_FALSE(HighlightDrawn(world.Data, aimed));
}

TEST_CASE("a highlight draws only when enabled and inside a drawn container", "[gui][highlights]") {
	World world("highlights.containment");
	const Entity part = world.Bare("Part", world.Workspace);
	const Entity highlight = world.Highlighted(part);
	CHECK(HighlightDrawn(world.Data, highlight));

	world.Data.GetMutable<Highlight>(highlight)->Enabled = false;
	CHECK_FALSE(HighlightDrawn(world.Data, highlight));
	world.Data.GetMutable<Highlight>(highlight)->Enabled = true;

	// A plugin keeps its world visuals under PluginGuiService with an Adornee.
	const Entity plugins = world.Bare(std::string(PLUGIN_GUI_SERVICE));
	const Entity folder = world.Bare("Tags", plugins);
	const Entity fromPlugin = world.Highlighted(folder);
	world.Data.GetMutable<Highlight>(fromPlugin)->Adornee = part;
	CHECK(HighlightDrawn(world.Data, fromPlugin));

	// Storage is not a drawn container.
	const Entity storage = world.Bare("ReplicatedStorage");
	const Entity stored = world.Highlighted(storage);
	world.Data.GetMutable<Highlight>(stored)->Adornee = part;
	CHECK_FALSE(HighlightDrawn(world.Data, stored));
}

TEST_CASE("collected highlights list every covered instance once, sorted", "[gui][highlights]") {
	World world("highlights.collect");
	const Entity model = world.Bare("Model", world.Workspace);
	const Entity first = world.Bare("A", model);
	const Entity nested = world.Bare("B", first);
	const Entity outside = world.Bare("C", world.Workspace);
	const Entity whole = world.Highlighted(model);
	Highlight &style = *world.Data.GetMutable<Highlight>(whole);
	style.FillTransparency = 0.25f;
	style.OutlineTransparency = 1.0f;
	style.DepthMode = HighlightDepthMode::Occluded;

	// A second highlight on one descendant takes it over, being drawn later.
	const Entity inner = world.Highlighted(world.Workspace);
	world.Data.GetMutable<Highlight>(inner)->Adornee = nested;

	HighlightFrame frame;
	const Name worldName("highlights.collect");
	CollectHighlights(world.Data, worldName, frame);
	REQUIRE(frame.Styles.size() == 2);
	CHECK(frame.Styles[0].FillOpacity == 0.75f);
	CHECK(frame.Styles[0].OutlineOpacity == 0.0f);
	CHECK(frame.Styles[0].DepthMode == HighlightDepthMode::Occluded);

	const auto indexOf = [&](Entity entity) -> int {
		for (const HighlightSource &source : frame.Sources)
			if (source.Source == entity.Id) return static_cast<int>(source.Highlight);
		return -1;
	};
	CHECK(indexOf(model) == 0);
	CHECK(indexOf(first) == 0);
	CHECK(indexOf(whole) == 0);
	CHECK(indexOf(nested) == 1);
	CHECK(indexOf(outside) == -1);
	for (size_t index = 1; index < frame.Sources.size(); ++index)
		CHECK(frame.Sources[index - 1].Source < frame.Sources[index].Source);
	for (const HighlightSource &source : frame.Sources)
		CHECK(source.World == worldName);

	// Past the limit, the later highlights are left out rather than shuffled in.
	for (size_t index = 0; index < MAX_HIGHLIGHTS + 4; ++index)
		(void)world.Highlighted(outside);
	CollectHighlights(world.Data, worldName, frame);
	CHECK(frame.Styles.size() == MAX_HIGHLIGHTS);

	HighlightFrame merged;
	CollectHighlights(world.Data, Name("other"), merged);
	AppendHighlights(merged, frame);
	CHECK(merged.Styles.size() == MAX_HIGHLIGHTS);
}

TEST_CASE("a highlight survives a save with its adornee", "[gui][highlights]") {
	World world("highlights.save");
	const Entity target = world.Bare("Target", world.Workspace);
	const Entity highlight = world.Highlighted(world.Workspace);
	Highlight &state = *world.Data.GetMutable<Highlight>(highlight);
	state.Adornee = target;
	state.FillColor = Color3{0.1f, 0.2f, 0.3f};
	state.FillTransparency = 0.6f;
	state.OutlineColor = Color3{0.4f, 0.5f, 0.6f};
	state.OutlineTransparency = 0.7f;
	state.Enabled = false;
	state.DepthMode = HighlightDepthMode::Occluded;

	ByteWriter writer;
	REQUIRE(world.Data.Save(writer));
	Store restored("highlights.save.restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const Highlight *loaded = restored.Get<Highlight>(highlight);
	REQUIRE(loaded != nullptr);
	CHECK(loaded->Adornee == target);
	CHECK(loaded->FillColor.B == 0.3f);
	CHECK(loaded->FillTransparency == 0.6f);
	CHECK(loaded->OutlineColor.R == 0.4f);
	CHECK(loaded->OutlineTransparency == 0.7f);
	CHECK_FALSE(loaded->Enabled);
	CHECK(loaded->DepthMode == HighlightDepthMode::Occluded);
	CHECK(restored.IsA(highlight, GuiClass("Highlight")));
}
