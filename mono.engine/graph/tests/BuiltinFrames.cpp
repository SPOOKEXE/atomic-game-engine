// The frames the engine ships for a world to select by name: that each runs, what it
// leaves out, how its camera and order can be set, and which frame a name means.

#include <engine/graph/FrameLayers.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/graph/RenderGraph.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/RenderingProfile.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.graph.builtinframes")
TEST_DEPENDS("engine.graph.framelayers")

using namespace engine;
using namespace engine::graph;
using core::Name;

namespace {
	RenderGraph Built(const PipelineDocument &document, const PipelineSet *library = nullptr) {
		RenderGraph graph;
		PipelineDocumentError error;
		const PipelineDocumentStatus status = Build(document, library, graph, error);
		INFO(error.Reason);
		REQUIRE(status == PipelineDocumentStatus::Ok);
		return graph;
	}

	const Node *OfKind(const RenderGraph &graph, std::string_view kind) {
		for (uint32_t value = 1; value <= graph.Count(); ++value)
			if (graph.Find({value})->Kind.Text() == kind) return graph.Find({value});
		return nullptr;
	}

	std::string Setting(const RenderGraph &graph, std::string_view kind, const char *key) {
		const Node *node = OfKind(graph, kind);
		REQUIRE(node != nullptr);
		const std::string *value = node->Parameter(Name(key));
		return value == nullptr ? "" : *value;
	}
}

TEST_CASE("every way of looking at a world has a frame that runs", "[graph][pipeline]") {
	const std::span<const Name> names = BuiltinFrames();
	CHECK(std::ranges::is_sorted(names, {}, &Name::Text));
	REQUIRE(names.size() == 8);
	// Every member of `RenderingProfile` but `WorldSetting` is a frame, and no frame is without one.
	REQUIRE(names.size() == static_cast<size_t>(world::RenderingProfile::Count) - 1);
	for (size_t index = 0; index < names.size(); index++)
		CHECK(names[index] == world::FrameName(static_cast<world::RenderingProfile>(index + 1)));

	PipelineSet effects;
	PipelineDocument grey;
	PipelineDocumentError refused;
	REQUIRE(
		Read(
			"renderpipeline 4\nresource \"in\" colour RGBA16F\ninput \"in\"\noutput \"out\"\n"
			"node \"drain\" \"hsv\" view\nset \"saturation\" \"0\"\nreads \"in\" \"source\"\n"
			"writes \"out\" \"colour\"\n",
			grey,
			refused
		) == PipelineDocumentStatus::Ok
	);
	effects.Set(Name("my.grey"), grey);

	for (const Name name : names) {
		INFO(name.Text());
		const PipelineDocument *frame = BuiltinFrame(name);
		REQUIRE(frame != nullptr);
		CHECK_FALSE(IsSubgraph(*frame));
		CHECK(BuiltinDocument(name) == frame);
		PipelineDocument again;
		REQUIRE(Read(Write(*frame), again, refused) == PipelineDocumentStatus::Ok);
		CHECK(Write(again) == Write(*frame));

		const RenderGraph graph = Built(*frame);
		CompiledGraph compiled;
		Name offender;
		CHECK(graph.Compile(compiled, offender) == GraphStatus::Ok);

		// The same seven layers, so an effect for one goes into any of them. A frame that
		// draws small has one more, where its picture grows.
		std::string layers;
		for (const FrameLayer &layer : LayersOf(*frame))
			layers += std::string(layer.Name.Text()) + " ";
		const std::string small = name.Text().starts_with("Default") ? "" : "upscale ";
		CHECK(
			layers ==
			"prepare world-opaque background world-transparent " + small + "post world-overlay interface "
		);
		for (const char *layer : {"world-opaque", "background", "world-transparent"}) {
			INFO(layer);
			PipelineDocument changed = *frame;
			std::string error;
			REQUIRE(AddEffect(
				changed, &effects, {Name("grey"), Name(layer), LayerPoint::End, {}}, Name("my.grey"), error
			));
			CHECK(Built(changed, &effects).Count() == graph.Count() + 1);
		}
		// Each layer that draws over the world can be left out of each.
		for (const char *layer : {"background", "world-transparent", "post", "world-overlay"}) {
			INFO(layer);
			PipelineDocument plain = *frame;
			std::string error;
			REQUIRE(HideLayer(plain, Name(layer), true, error));
			const RenderGraph without = Built(plain);
			CHECK(without.Compile(compiled, offender) == GraphStatus::Ok);
		}
	}
}

// A frame without the surface shows a world with a sea as if it had none.
TEST_CASE("every frame draws water once the solid world is lit and before the sky", "[graph][pipeline]") {
	std::vector<std::pair<std::string, PipelineDocument>> frames{
		{"no compute", DefaultPbrTierBDocument()}, {"data capture", DefaultPbrDataCaptureDocument()}
	};
	for (const Name name : BuiltinFrames())
		frames.emplace_back(std::string(name.Text()), *BuiltinFrame(name));
	for (const auto &[name, document] : frames) {
		INFO(name);
		const RenderGraph graph = Built(document);
		const Node *water = OfKind(graph, "water-surface"), *sky = OfKind(graph, "sky");
		REQUIRE(water != nullptr);
		REQUIRE(sky != nullptr);
		CHECK(OfKind(graph, "water-simulate") != nullptr);
		// It draws on what lit the world, and the sky goes behind it: over the same
		// picture, by the depth the surface is in.
		CHECK(sky->Reads.front() == water->Writes.front());
		CHECK(std::ranges::find(sky->Reads, water->Writes[1]) != sky->Reads.end());
		// An upscaler hears where the water moves, and nobody else pays to find out.
		const Node *upscale = OfKind(graph, "upscale"), *motion = OfKind(graph, "water-motion");
		REQUIRE((upscale != nullptr) == (motion != nullptr));
		if (motion != nullptr) {
			CHECK(motion->Reads.front() == water->Writes[2]);
			const auto mark = std::ranges::find(upscale->ReadPorts, Name("mark"));
			REQUIRE(mark != upscale->ReadPorts.end());
			CHECK(upscale->Reads[size_t(mark - upscale->ReadPorts.begin())] == motion->Writes.front());
			// The motion it follows has the water in it.
			const auto velocity = std::ranges::find(upscale->ReadPorts, Name("velocity"));
			REQUIRE(velocity != upscale->ReadPorts.end());
			REQUIRE(motion->Writes.size() == 2);
			CHECK(upscale->Reads[size_t(velocity - upscale->ReadPorts.begin())] == motion->Writes.back());
		}
		CompiledGraph compiled;
		Name offender;
		REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
	}
	// One pass that lights what it draws has no picture for water to bend or mirror.
	CHECK(OfKind(Built(DefaultForwardTierCDocument()), "water-surface") == nullptr);
}

TEST_CASE("a flat frame pays only for a flat world, and says how it snaps and sorts", "[graph][pipeline]") {
	const RenderGraph solid = Built(*BuiltinFrame(Name("DefaultPBR")));
	const RenderGraph flat = Built(*BuiltinFrame(Name("Default2D")));
	const RenderGraph parallel = Built(*BuiltinFrame(Name("DefaultOrthographic")));
	const RenderGraph pseudo = Built(*BuiltinFrame(Name("DefaultPseudo3D")));
	CHECK(flat.Count() * 5 < solid.Count() * 3);
	for (const char *kind :
		 {"shadow",
		  "local-shadows",
		  "rain-exposure",
		  "skybox-compute",
		  "surface-capture",
		  "ssao",
		  "bounced-light",
		  "screen-space-reflections",
		  "fog",
		  "wormholes",
		  "dof"}) {
		INFO(kind);
		CHECK(OfKind(solid, kind) != nullptr);
		CHECK(OfKind(flat, kind) == nullptr);
		CHECK((OfKind(parallel, kind) == nullptr) == (std::string_view(kind) == "dof"));
	}
	// Parts that hold a mirror are drawn by this node alone, picture or not.
	for (const RenderGraph *frame : {&solid, &flat, &parallel, &pseudo})
		CHECK(OfKind(*frame, "mirror-overlay") != nullptr);
	for (const char *kind : {"weather-integrate", "god-rays", "dof"}) {
		INFO(kind);
		CHECK(OfKind(solid, kind) != nullptr);
		CHECK(OfKind(parallel, kind) == nullptr);
		CHECK(OfKind(pseudo, kind) == nullptr);
	}
	CHECK(pseudo.Count() == parallel.Count());

	CHECK(Setting(solid, "camera", "snap") != "yes");
	CHECK(Setting(parallel, "camera", "snap") != "yes");
	CHECK(Setting(pseudo, "camera", "snap") == "yes");
	CHECK(Setting(flat, "camera", "snap") == "yes");
	CHECK(Setting(flat, "order-draw", "sort") != "y");

	// Seen from above, one line turns the order.
	std::string text = Write(*BuiltinFrame(Name("Default2D")));
	const std::string snap = "set \"snap\" \"yes\"\n";
	const size_t at = text.find(snap);
	REQUIRE(at != std::string::npos);
	text.insert(at, "set \"sort\" \"y\"\n");
	PipelineDocument above;
	PipelineDocumentError refused;
	REQUIRE(Read(text, above, refused) == PipelineDocumentStatus::Ok);
	CHECK(Setting(Built(above), "order-draw", "sort") == "y");
	text.replace(text.find("\"sort\" \"y\""), 10, "\"sort\" \"x\"");
	REQUIRE(Read(text, above, refused) == PipelineDocumentStatus::Ok);
	RenderGraph graph;
	CHECK(Build(above, nullptr, graph, refused) != PipelineDocumentStatus::Ok);
}

TEST_CASE("the costly traced frames give render cameras the light one", "[graph][pipeline][recursion]") {
	const Name light("RayTracedPerformance");
	const auto cameras = [](const PipelineDocument &document) {
		const RenderGraph graph = Built(document);
		const Node *node = OfKind(graph, "gbuffer");
		REQUIRE(node != nullptr);
		return RecursionOf(*node, RecursionSource::Camera).Graph;
	};
	CHECK(cameras(*BuiltinFrame(Name("PathTraced"))) == light);
	CHECK(cameras(*BuiltinFrame(Name("RayTracedQuality"))) == light);
	CHECK(cameras(*BuiltinFrame(light)) == Name());
	CHECK(cameras(*BuiltinFrame(Name("DefaultPBR"))) == Name());

	// A game that saves such a frame need not save the light one beside it.
	PipelineSet before;
	PipelineSet after;
	REQUIRE(after.Set(Name("Main"), *BuiltinFrame(Name("PathTraced"))));
	const auto runs = [](const PipelineDocument &document, const PipelineSet &within, std::string &reason) {
		RenderGraph graph;
		PipelineDocumentError refused;
		if (Build(document, &within, graph, refused) == PipelineDocumentStatus::Ok) return true;
		reason = refused.Reason;
		return false;
	};
	const ReplacementPlan plan = PlanReplacement(before, after, runs);
	INFO(plan.Reason);
	CHECK(plan);
}

TEST_CASE("a name means the set's frame before the engine's", "[graph][pipeline]") {
	PipelineSet set;
	const Name flat("Default2D");
	CHECK(FindFrame(set, flat) == BuiltinFrame(flat));
	CHECK(FindFrame(set, Name("nowhere")) == nullptr);
	CHECK(FindFrame(set, Name()) == nullptr);
	CHECK(FindFrame(set, Name("engine.scene")) == nullptr);
	CHECK(BuiltinDocument(Name("engine.scene")) == BuiltinSubgraph(Name("engine.scene")));
	set.Set(flat, DefaultForwardTierCDocument());
	CHECK(FindFrame(set, flat) == set.Find(flat));
	// A subgraph under a frame's name is no frame.
	set.Set(flat, *BuiltinSubgraph(Name("engine.image")));
	CHECK(FindFrame(set, flat) == nullptr);
}
