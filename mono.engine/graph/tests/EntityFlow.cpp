// Which instances a pass draws, as a value that flows between nodes.
//
// **This is the half of a frame that was never in the graph**, and the whole
// point of putting it there is that it becomes arithmetic somebody can check.
// Culling and ordering used to be a fixed sequence inside the largest function
// in the engine; a suite could reach neither. Here every one of them is a
// function over spans.
//
// **What each case is defending is composition.** A filter that only worked on
// the whole world, or that quietly renumbered its output, would look correct in
// isolation and fall apart the moment two of them were wired in a row - which is
// exactly what a node editor invites somebody to do.

#include <engine/graph/EntityFlow.hpp>
#include <engine/graph/Shadow.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.graph.entityflow")

using engine::core::Name;
using engine::core::Vector3;
using engine::graph::AllEntities;
using engine::graph::EntityFlow;
using engine::graph::FilterByDistance;
using engine::graph::FilterByTag;
using engine::graph::Node;
using engine::graph::NodeParameter;
using engine::graph::OrderEntities;
using engine::graph::RenderGraph;
using engine::graph::ResourceKind;
using engine::graph::RunEntityNode;
using engine::graph::Viewpoint;
using engine::graph::Viewpoints;
using engine::scene::DrawInstance;

namespace {
	DrawInstance At(float x, uint32_t tags = 0, float transparency = 0.0f) {
		DrawInstance instance;
		instance.Frame.Position = Vector3{x, 0.0f, 0.0f};
		instance.TagMask = tags;
		instance.Transparency = transparency;
		return instance;
	}

	std::vector<uint32_t> Vec(std::span<const uint32_t> from) {
		return {from.begin(), from.end()};
	}
}

TEST_CASE("a flow carries named lists, tells absent from empty and clears between views", "[graph]") {
	{
		EntityFlow flow;
		CHECK(flow.Count() == 0);
		CHECK_FALSE(flow.Has(Name("visible")));

		const std::vector<uint32_t> some{3, 1, 2};
		flow.Set(Name("visible"), some);

		CHECK(flow.Has(Name("visible")));
		CHECK(Vec(flow.Get(Name("visible"))) == some);
		CHECK(flow.Count() == 1);

		// **Writing a name again replaces it rather than appending.** A node run
		// twice - which is every per-view node in a two-view frame - must not leave
		// the first run's contents in front of the second's.
		flow.Set(Name("visible"), std::vector<uint32_t>{9});
		CHECK(Vec(flow.Get(Name("visible"))) == std::vector<uint32_t>{9});
		CHECK(flow.Count() == 1);
	}
	{
		// **The behaviour a mis-wired pipeline gets.** A pass reading a list nothing
		// filled draws nothing, which reads as a black frame - visibly wrong and
		// obviously the pipeline's fault. The alternative, treating absent as "draw
		// everything", is a frame that looks right and is not.
		const EntityFlow flow;

		CHECK(flow.Get(Name("nobody")).empty());
		CHECK_FALSE(flow.Has(Name("nobody")));
	}
	{
		// Same picture, different fault: "nothing filled this" is a wiring mistake
		// and "the filter rejected everything" is a scene. A diagnostic that could
		// not tell them apart would send somebody to the wrong place.
		EntityFlow flow;
		flow.Set(Name("visible"), std::vector<uint32_t>{});

		CHECK(flow.Has(Name("visible")));
		CHECK(flow.Get(Name("visible")).empty());
		CHECK_FALSE(flow.Has(Name("other")));
	}
	{
		EntityFlow flow;
		flow.Set(Name("a"), std::vector<uint32_t>{1, 2, 3});
		flow.Set(Name("b"), std::vector<uint32_t>{4});
		REQUIRE(flow.Count() == 2);

		flow.Clear();

		// **Cleared between views, because an index means nothing without the draw
		// list it indexes.** Two views of one world have the same geometry and
		// different frustums, so view two must not inherit view one's survivors.
		CHECK(flow.Count() == 0);
		CHECK_FALSE(flow.Has(Name("a")));
		CHECK(flow.Get(Name("a")).empty());

		// And it is usable again immediately.
		flow.Set(Name("a"), std::vector<uint32_t>{7});
		CHECK(Vec(flow.Get(Name("a"))) == std::vector<uint32_t>{7});
	}
	{
		std::vector<uint32_t> all;
		AllEntities(4, all);
		CHECK(all == std::vector<uint32_t>{0, 1, 2, 3});

		AllEntities(0, all);
		CHECK(all.empty());
	}
}

TEST_CASE("a whole draw list is every row in order, whatever stood under its name", "[graph]") {
	EntityFlow flow;
	flow.Open(Name("all")) = {7, 3};
	flow.OpenWhole(Name("all"), 4);
	CHECK(Vec(flow.Get(Name("all"))) == std::vector<uint32_t>{0, 1, 2, 3});
	CHECK(flow.Count() == 1);
	// Two lengths at once, and a list opened again is a plain one.
	flow.OpenWhole(Name("more"), 6);
	CHECK(flow.Get(Name("all")).size() == 4);
	CHECK(Vec(flow.Get(Name("more"))) == std::vector<uint32_t>{0, 1, 2, 3, 4, 5});
	flow.OpenWhole(Name("none"), 0);
	CHECK(flow.Has(Name("none")));
	CHECK(flow.Get(Name("none")).empty());
	flow.Open(Name("all")).push_back(2);
	CHECK(Vec(flow.Get(Name("all"))) == std::vector<uint32_t>{2});
	flow.Clear();
	CHECK_FALSE(flow.Has(Name("more")));
	flow.Open(Name("more"));
	CHECK(flow.Get(Name("more")).empty());
}

TEST_CASE("a tag filter keeps what matches and everything when unset", "[graph]") {
	const std::vector<DrawInstance> instances{At(0.0f, 0b001), At(1.0f, 0b010), At(2.0f, 0b011)};
	std::vector<uint32_t> all;
	AllEntities(instances.size(), all);

	std::vector<uint32_t> matched;
	CHECK(FilterByTag(instances, all, 0b010, matched) == 2);
	CHECK(matched == std::vector<uint32_t>{1, 2});

	// **Zero keeps everything**, because an unset filter is a node somebody
	// dropped in and has not configured. Reading it as "match nothing" turns
	// that into a black frame with no explanation.
	CHECK(FilterByTag(instances, all, 0, matched) == 3);
	CHECK(matched == all);
}

TEST_CASE("filters compose, and each sees only what the last one left", "[graph]") {
	// **The property the whole design turns on.** A node editor invites somebody
	// to wire two filters in a row; if either renumbered its output or looked at
	// the world rather than at its input, the second would silently undo the
	// first.
	const std::vector<DrawInstance> instances{At(0.0f, 0b1), At(10.0f, 0b1), At(1.0f, 0b10), At(2.0f, 0b1)};

	std::vector<uint32_t> all;
	AllEntities(instances.size(), all);

	std::vector<uint32_t> tagged;
	REQUIRE(FilterByTag(instances, all, 0b1, tagged) == 3);
	CHECK(tagged == std::vector<uint32_t>{0, 1, 3});

	// Now distance, over the survivors only. Index 2 is within the radius and
	// must not come back - the tag filter already rejected it.
	std::vector<uint32_t> near;
	CHECK(FilterByDistance(instances, tagged, Vector3{0.0f, 0.0f, 0.0f}, 5.0f, near) == 2);
	CHECK(near == std::vector<uint32_t>{0, 3});
}

TEST_CASE("every filter reads its input and not the world", "[graph]") {
	// **Found by mutation.** The composition case above wires tag-then-distance,
	// and the tag filter's input there is *everything* - so a version of it that
	// ignored its input and walked the world gave the same answer and the case
	// stayed green. Every filter needs one of these with a genuine subset going
	// in, or "reads its input" is only checked for whichever runs second.
	const std::vector<DrawInstance> instances{At(0.0f, 0b1), At(1.0f, 0b1), At(2.0f, 0b1), At(3.0f, 0b1)};

	// A subset that is not the whole world and not a prefix of it.
	const std::vector<uint32_t> some{1, 3};

	std::vector<uint32_t> out;

	CHECK(FilterByTag(instances, some, 0b1, out) == 2);
	CHECK(out == some);

	CHECK(FilterByDistance(instances, some, Vector3{}, 100.0f, out) == 2);
	CHECK(out == some);

	// And the unconfigured shortcuts must copy the input rather than the world,
	// which is the other half of the same mistake.
	CHECK(FilterByTag(instances, some, 0, out) == 2);
	CHECK(out == some);

	CHECK(FilterByDistance(instances, some, Vector3{}, 0.0f, out) == 2);
	CHECK(out == some);
}

TEST_CASE("a distance filter keeps everything when it is not configured", "[graph]") {
	const std::vector<DrawInstance> instances{At(0.0f), At(100.0f)};
	std::vector<uint32_t> all;
	AllEntities(instances.size(), all);

	std::vector<uint32_t> near;
	CHECK(FilterByDistance(instances, all, Vector3{}, 0.0f, near) == 2);
	CHECK(near == all);

	CHECK(FilterByDistance(instances, all, Vector3{}, -1.0f, near) == 2);
	CHECK(near == all);
}

TEST_CASE("ordering a list puts the opaque first and the blended back to front", "[graph]") {
	// Two opaque and two blended, the blended ones deliberately given in the
	// wrong order so the sort has something to do.
	const std::vector<DrawInstance> instances{
		At(0.0f, 0, 0.0f),
		At(1.0f, 0, 0.5f),
		At(2.0f, 0, 0.0f),
		At(9.0f, 0, 0.5f),
	};

	std::vector<uint32_t> all;
	AllEntities(instances.size(), all);

	std::vector<uint32_t> ordered;
	const size_t opaque = OrderEntities(instances, all, Vector3{}, ordered);

	REQUIRE(opaque == 2);
	REQUIRE(ordered.size() == 4);

	// Opaque head, in the order the world gave it - which is what makes an
	// opaque scene replay.
	CHECK(ordered[0] == 0);
	CHECK(ordered[1] == 2);

	// Blended tail, farthest first.
	CHECK(ordered[2] == 3);
	CHECK(ordered[3] == 1);
}

TEST_CASE("ordering a filtered list orders only what it was given", "[graph]") {
	// The composition case again, for the node that is not a filter: the sort
	// must not reach past its input and re-add what a filter removed.
	const std::vector<DrawInstance> instances{At(0.0f, 0b1, 0.0f), At(1.0f, 0b10, 0.5f), At(2.0f, 0b1, 0.5f)};

	const std::vector<uint32_t> tagged{0, 2};

	std::vector<uint32_t> ordered;
	const size_t opaque = OrderEntities(instances, tagged, Vector3{}, ordered);

	CHECK(opaque == 1);
	CHECK(ordered == std::vector<uint32_t>{0, 2});
}

TEST_CASE("a list naming an instance that is gone loses an object, not the process", "[graph]") {
	// **A list is whatever a chain of filter nodes produced.** One of them naming
	// an index past the end is a mis-wired pipeline, and the honest failure is a
	// missing object rather than a read off the end of the draw list.
	const std::vector<DrawInstance> instances{At(0.0f, 0b1)};
	const std::vector<uint32_t> stale{0, 99};

	std::vector<uint32_t> matched;
	CHECK(FilterByTag(instances, stale, 0b1, matched) == 1);
	CHECK(matched == std::vector<uint32_t>{0});

	std::vector<uint32_t> near;
	CHECK(FilterByDistance(instances, stale, Vector3{}, 100.0f, near) == 1);

	// The sort keeps it rather than dropping it, and puts it last: dropping
	// silently would make a count disagree with a draw.
	std::vector<uint32_t> ordered;
	OrderEntities(instances, stale, Vector3{}, ordered);
	CHECK(ordered.size() == 2);
	CHECK(ordered[0] == 0);
}

TEST_CASE("what a filter leaves is what a pass would draw", "[graph]") {
	// **The end of the chain, as arithmetic.** The renderer builds its camera
	// range from whatever list the geometry pass is wired to: the survivors in
	// the order they were left, `DrawOrder` the identity, and the opaque count
	// taken by walking until the first blended instance. That last step is the
	// one worth pinning - it replaces a sort that already ran, and it is only
	// correct because `order-draw` puts the opaque head first.
	const std::vector<DrawInstance> instances{
		At(0.0f, 0b1, 0.0f),
		At(5.0f, 0b10, 0.0f),
		At(1.0f, 0b1, 0.5f),
		At(2.0f, 0b1, 0.0f),
	};

	std::vector<uint32_t> all;
	AllEntities(instances.size(), all);

	std::vector<uint32_t> tagged;
	REQUIRE(FilterByTag(instances, all, 0b1, tagged) == 3);

	std::vector<uint32_t> ordered;
	const size_t opaque = OrderEntities(instances, tagged, Vector3{}, ordered);

	// Instance 1 is gone: the tag filter rejected it, and nothing downstream
	// brings it back. That is the whole point - a filter changes the frame.
	CHECK(ordered.size() == 3);
	CHECK(std::find(ordered.begin(), ordered.end(), 1u) == ordered.end());

	// Opaque head first, so counting up to the first blended instance gives the
	// same answer the sort did.
	size_t counted = 0;
	for (const uint32_t index : ordered) {
		if (engine::scene::IsTransparent(instances[index])) {
			break;
		}
		counted++;
	}
	CHECK(counted == opaque);
	CHECK(counted == 2);
}

TEST_CASE("authored entity nodes execute as one composable flow", "[graph][entity-flow]") {
	RenderGraph graph;
	const auto resource = [&graph](const char *name, ResourceKind kind) {
		return graph.AddResource({.Name = Name(name), .Kind = kind});
	};
	const auto camera = resource("camera", ResourceKind::Camera);
	const auto all = resource("all", ResourceKind::Entities);
	const auto tagged = resource("tagged", ResourceKind::Entities);
	const auto culled = resource("culled", ResourceKind::Entities);
	const auto near = resource("near", ResourceKind::Entities);
	const auto ordered = resource("ordered", ResourceKind::Entities);

	const std::vector<DrawInstance> instances{
		At(1.0f, 0b01, 0.0f),
		At(10.0f, 0b01, 0.0f),
		At(2.0f, 0b10, 0.0f),
		At(2.0f, 0b01, 0.5f),
	};
	EntityFlow entities;
	Viewpoints viewpoints;
	Viewpoint fallback;

	Node cameraNode{.Name = Name("camera"), .Kind = Name("camera"), .Writes = {camera}};
	CHECK(RunEntityNode(graph, cameraNode, instances, fallback, 1.0f, entities, viewpoints).Handled);

	Node source{.Name = Name("entities"), .Kind = Name("entities"), .Writes = {all}};
	CHECK(RunEntityNode(graph, source, instances, fallback, 1.0f, entities, viewpoints).Count == 4);
	CHECK(entities.IsWholeDrawList(Name("all")));

	Node frustum{
		.Name = Name("frustum"),
		.Kind = Name("cull-frustum"),
		.Reads = {all, camera},
		.Writes = {culled},
	};
	const engine::graph::EntityNodeRun culledRun =
		RunEntityNode(graph, frustum, instances, fallback, 1.0f, entities, viewpoints);
	CHECK(culledRun.BoundedAll);
	CHECK(culledRun.Bounds == engine::graph::BoundsOfAll(instances));
	CHECK_FALSE(entities.IsWholeDrawList(Name("culled")));

	Node tag{
		.Name = Name("characters"),
		.Kind = Name("filter-tag"),
		.Reads = {all},
		.Writes = {tagged},
		.Parameters = {NodeParameter{Name("mask"), "0x1"}},
	};
	CHECK(RunEntityNode(graph, tag, instances, fallback, 1.0f, entities, viewpoints).Count == 3);
	CHECK(Vec(entities.Get(Name("tagged"))) == std::vector<uint32_t>{0, 1, 3});
	frustum.Name = Name("filtered-frustum");
	frustum.Reads = {tagged, camera};
	const engine::graph::EntityNodeRun filteredCull =
		RunEntityNode(graph, frustum, instances, fallback, 1.0f, entities, viewpoints);
	CHECK_FALSE(filteredCull.BoundedAll);
	CHECK_FALSE(entities.IsWholeDrawList(Name("culled")));

	// A picture of a known height leaves out what is too small in it, from either kind of
	// list, unless the node asks for everything.
	{
		std::vector<DrawInstance> crumbs = instances;
		for (DrawInstance &row : crumbs) {
			row.Frame.Position.Z = -50.0f;
			row.HalfExtent = {1e-5f, 1e-5f, 1e-5f};
		}
		crumbs[2].EmissiveStrength = 1.0f;
		for (const auto input : {all, tagged}) {
			frustum.Reads = {input, camera};
			const auto left = [&](float height, const char *smallest) {
				Viewpoint viewpoint;
				viewpoint.Height = height;
				viewpoints.Set(Name("camera"), viewpoint);
				frustum.Parameters.clear();
				if (smallest != nullptr) frustum.Parameters = {NodeParameter{Name("smallest"), smallest}};
				RunEntityNode(graph, frustum, crumbs, viewpoint, 1.0f, entities, viewpoints);
				return Vec(entities.Get(Name("culled")));
			};
			const std::vector<uint32_t> plain = left(0.0f, nullptr);
			CHECK(plain.size() >= 3);
			CHECK(left(720.0f, "0") == plain);
			CHECK(
				left(720.0f, nullptr) == (input == all ? std::vector<uint32_t>{2} : std::vector<uint32_t>{})
			);
		}
		viewpoints.Set(Name("camera"), fallback);
		frustum.Parameters.clear();
	}

	// A camera's own tags narrow what it draws and nothing else: the bounds its
	// shadows are fitted to still hold the whole world.
	frustum.Name = Name("camera-tags");
	frustum.Reads = {all};
	const std::vector<uint32_t> everything = [&] {
		RunEntityNode(graph, frustum, instances, fallback, 1.0f, entities, viewpoints);
		return Vec(entities.Get(Name("culled")));
	}();
	const auto drawnWith = [&](uint32_t show, uint32_t hide, bool cull) {
		Viewpoint viewpoint;
		viewpoint.Lens.ShowTags = show;
		viewpoint.Lens.HideTags = hide;
		frustum.Parameters.clear();
		if (!cull) frustum.Parameters = {NodeParameter{Name("culling"), "none"}};
		const auto run = RunEntityNode(graph, frustum, instances, viewpoint, 1.0f, entities, viewpoints);
		CHECK(run.BoundedAll == cull);
		if (cull) CHECK(run.Bounds == engine::graph::BoundsOfAll(instances));
		CHECK_FALSE(entities.IsWholeDrawList(Name("culled")));
		return Vec(entities.Get(Name("culled")));
	};
	for (const bool cull : {true, false}) {
		std::vector<uint32_t> source(4);
		for (uint32_t index = 0; index < 4; ++index)
			source[index] = index;
		if (cull) source = everything;
		const auto keeping = [&](auto keep) {
			std::vector<uint32_t> kept;
			for (const uint32_t index : source)
				if (keep(instances[index].TagMask)) kept.push_back(index);
			return kept;
		};
		CHECK(drawnWith(0b10, 0, cull) == keeping([](uint32_t tags) { return (tags & 0b10) != 0; }));
		CHECK(drawnWith(0, 0b10, cull) == keeping([](uint32_t tags) { return (tags & 0b10) == 0; }));
		// A hidden tag wins over a shown one.
		CHECK(drawnWith(0b11, 0b01, cull) == keeping([](uint32_t tags) { return (tags & 0b01) == 0; }));
	}
	frustum.Parameters.clear();

	// Reading and writing one list is legal and must not clear the source before
	// the filter sees it.
	tag.Name = Name("characters-again");
	tag.Reads = {tagged};
	tag.Writes = {tagged};
	CHECK(RunEntityNode(graph, tag, instances, fallback, 1.0f, entities, viewpoints).Count == 3);

	Node distance{
		.Name = Name("nearby"),
		.Kind = Name("cull-distance"),
		.Reads = {tagged, camera},
		.Writes = {near},
		.Parameters = {NodeParameter{Name("radius"), "5"}},
	};
	CHECK(RunEntityNode(graph, distance, instances, fallback, 1.0f, entities, viewpoints).Count == 2);
	CHECK(Vec(entities.Get(Name("near"))) == std::vector<uint32_t>{0, 3});

	Node order{
		.Name = Name("order"),
		.Kind = Name("order-draw"),
		.Reads = {near, camera},
		.Writes = {ordered},
	};
	const engine::graph::EntityNodeRun result =
		RunEntityNode(graph, order, instances, fallback, 1.0f, entities, viewpoints);
	CHECK(result.Handled);
	CHECK(result.Ordered);
	CHECK(result.Opaque == 1);
	CHECK(result.Count == 2);
	CHECK(Vec(entities.Get(Name("ordered"))) == std::vector<uint32_t>{0, 3});
}

TEST_CASE(
	"blended rows sort by depth for every projection, or by height when asked", "[graph][entity-flow]"
) {
	using engine::scene::CameraProjection;
	RenderGraph graph;
	const auto all = graph.AddResource({.Name = Name("all"), .Kind = ResourceKind::Entities});
	const auto ordered = graph.AddResource({.Name = Name("ordered"), .Kind = ResourceKind::Entities});
	Node order{.Name = Name("order"), .Kind = Name("order-draw"), .Reads = {all}, .Writes = {ordered}};
	const auto drawn = [&](const std::vector<DrawInstance> &instances, const Viewpoint &from) {
		EntityFlow entities;
		Viewpoints viewpoints;
		std::vector<uint32_t> &source = entities.Open(Name("all"), true);
		for (uint32_t index = 0; index < instances.size(); ++index)
			source.push_back(index);
		CHECK(RunEntityNode(graph, order, instances, from, 1.0f, entities, viewpoints).Ordered);
		return Vec(entities.Get(Name("ordered")));
	};
	const auto pane = [](Vector3 at) {
		DrawInstance instance = At(0.0f, 0, 0.5f);
		instance.Frame.Position = at;
		return instance;
	};

	// Layers a hundredth apart, the front one far off to the side: only the depth
	// along the parallel rays may count, however far away their viewer stands.
	const std::vector<DrawInstance> layers{
		pane({40.0f, 3.0f, 0.02f}), pane({0.0f, 5.0f, 0.0f}), pane({-30.0f, -4.0f, 0.01f})
	};
	Viewpoint viewpoint;
	viewpoint.Frame.Position = {0.0f, 0.0f, 10.0f};
	viewpoint.Lens.OrthographicSize = 60.0f;
	for (const auto projection : {CameraProjection::Orthographic, CameraProjection::Oblique}) {
		viewpoint.Lens.Projection = projection;
		CHECK(drawn(layers, viewpoint) == std::vector<uint32_t>{1, 2, 0});
	}
	// Through one eye the one off to the side is farther.
	viewpoint.Lens.Projection = CameraProjection::Perspective;
	CHECK(drawn(layers, viewpoint) == std::vector<uint32_t>{0, 2, 1});

	// Higher on the screen first. Rows at one height keep their order, and what is
	// opaque stays ahead of every blended row.
	order.Parameters = {NodeParameter{Name("sort"), "y"}};
	std::vector<DrawInstance> yard = layers;
	yard.push_back(pane({9.0f, 5.0f, 3.0f}));
	yard.push_back(At(0.0f));
	for (const auto projection : {CameraProjection::Orthographic, CameraProjection::Perspective}) {
		viewpoint.Lens.Projection = projection;
		CHECK(drawn(yard, viewpoint) == std::vector<uint32_t>{4, 1, 3, 0, 2});
	}
	// Seen from above, up the screen is away along the ground.
	viewpoint.Frame = engine::core::CFrame::LookAt({0, 50, 0}, {0, 0, 0}, {0, 0, -1});
	CHECK(
		drawn({pane({0, 9, 2}), pane({0, 0, -5}), pane({0, 4, 0})}, viewpoint) ==
		std::vector<uint32_t>{1, 2, 0}
	);
}

TEST_CASE("a flat camera keeps by distance the same rows wherever it stands", "[graph][entity-flow]") {
	using engine::scene::CameraProjection;
	RenderGraph graph;
	const auto all = graph.AddResource({.Name = Name("all"), .Kind = ResourceKind::Entities});
	const auto near = graph.AddResource({.Name = Name("near"), .Kind = ResourceKind::Entities});
	Node keep{.Name = Name("keep"), .Kind = Name("cull-distance"), .Reads = {all}, .Writes = {near}};
	const auto kept = [&](const char *radius, const Viewpoint &from) {
		keep.Parameters = {NodeParameter{Name("radius"), radius}};
		EntityFlow entities;
		Viewpoints viewpoints;
		std::vector<uint32_t> &source = entities.Open(Name("all"), true);
		source = {0, 1};
		const std::vector<DrawInstance> instances{At(0.0f), At(9.0f)};
		CHECK(RunEntityNode(graph, keep, instances, from, 1.0f, entities, viewpoints).Handled);
		return entities.Get(Name("near")).size();
	};
	// 24 metres of picture are what a lens of 70 degrees sees from 17.1.
	Viewpoint viewpoint;
	viewpoint.Lens.OrthographicSize = 24.0f;
	for (const auto projection : {CameraProjection::Orthographic, CameraProjection::Oblique}) {
		viewpoint.Lens.Projection = projection;
		for (const float stand : {50.0f, 2000.0f}) {
			INFO("camera " << stand << " metres away");
			viewpoint.Frame.Position = {0.0f, 0.0f, stand};
			CHECK(kept("18.5", viewpoint) == 2);
			CHECK(kept("16", viewpoint) == 0);
		}
	}
	// Through one eye it is the way to each.
	viewpoint.Lens.Projection = CameraProjection::Perspective;
	viewpoint.Frame.Position = {0.0f, 0.0f, 18.0f};
	CHECK(kept("18.5", viewpoint) == 1);
}

TEST_CASE("a GPU-only node is outside the entity flow", "[graph][entity-flow]") {
	RenderGraph graph;
	const auto previous = graph.AddResource({.Name = Name("last-frame"), .Kind = ResourceKind::Colour});
	const Node node{.Name = Name("last-frame"), .Kind = Name("last-frame"), .Writes = {previous}};
	EntityFlow entities;
	Viewpoints viewpoints;

	// The renderer handles this node later. The CPU entity walk sees every
	// per-view node, so "not mine" must be a quiet result rather than a warning
	// repeated once per viewport per frame.
	CHECK_FALSE(RunEntityNode(graph, node, {}, Viewpoint{}, 1.0f, entities, viewpoints).Handled);
}
