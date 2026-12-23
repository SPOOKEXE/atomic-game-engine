// Subgraphs as assets: what a composite may set, which version it was wired for, what
// replacing one set with another touches, and what a published copy promises.

#include "HostileSets.hpp"

#include <engine/graph/SubgraphAssets.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.graph.subgraphassets")
TEST_DEPENDS("engine.graph.pipelineexpansion")

using namespace engine::graph;
using engine::core::Name;

namespace {
	using Status = PipelineDocumentStatus;

	PipelineDocument Parse(const std::string &body) {
		PipelineDocument document;
		PipelineDocumentError error;
		const Status read = Read("renderpipeline 4\n" + body, document, error);
		INFO(body);
		INFO(error.Reason);
		REQUIRE(read == Status::Ok);
		return document;
	}

	RenderGraph Built(const PipelineDocument &document, const PipelineSet &set) {
		RenderGraph graph;
		PipelineDocumentError error;
		const Status built = Build(document, &set, graph, error);
		INFO(error.Reason);
		REQUIRE(built == Status::Ok);
		return graph;
	}

	std::string Why(const PipelineDocument &document, const PipelineSet &set, Status expected) {
		RenderGraph graph;
		PipelineDocumentError error;
		const Status built = Build(document, &set, graph, error);
		INFO(error.Reason);
		CHECK(built == expected);
		return error.Reason;
	}

	// A setting of a flat node, or empty for one no line gives.
	std::string Setting(const RenderGraph &graph, const char *node, const char *key) {
		for (uint32_t index = 1; index <= graph.Count(); ++index) {
			const Node &held = *graph.Find({index});
			if (held.Name != Name(node)) continue;
			std::string value;
			for (const NodeParameter &parameter : held.Parameters)
				if (parameter.Key == Name(key)) value = parameter.Value;
			return value;
		}
		FAIL("no node " << node);
		return {};
	}

	// What a node writes, by its first output.
	Name Target(const RenderGraph &graph, const char *node) {
		for (uint32_t index = 1; index <= graph.Count(); ++index)
			if (const Node &held = *graph.Find({index}); held.Name == Name(node))
				return graph.FindResourceDesc(held.Writes.front())->Name;
		return {};
	}

	bool Says(const std::string &text, const char *part) {
		return text.find(part) != std::string::npos;
	}

	// The host in these tests: a document may run when it builds.
	bool Runs(const PipelineDocument &document, const PipelineSet &set, std::string &reason) {
		RenderGraph graph;
		PipelineDocumentError error;
		const Status status = IsSubgraph(document) ? ReplayDocument(document, &set, graph, error)
												   : Build(document, &set, graph, error);
		reason = error.Reason;
		return status == Status::Ok;
	}

	constexpr const char *GLOW = R"(resource "in" colour RGBA16F
input "in"
output "out"
node "soften" "blur" view
reads "in" "source"
writes "out" "colour"
set "radius" "6"
parameter "spread" "soften" "radius"
)";

	// Two effects of one subgraph, the second with its own spread.
	constexpr const char *FRAME = R"(resource "lit" colour RGBA16F external=yes
node "near" "composite" view
set "graph" "my.glow"
reads "lit" "in"
writes "a" "out"
node "far" "composite" view
set "graph" "my.glow"
set "spread" "20"
reads "a" "in"
writes "b" "out"
)";
}

TEST_CASE(
	"two effects follow an update of the subgraph they share, and a bad one changes nothing",
	"[graph][subgraph]"
) {
	PipelineSet set;
	set.Set(Name("my.glow"), Parse(GLOW));
	set.Set(Name("main"), Parse(FRAME));
	set.Set(Name("plain"), Parse("resource \"lit\" colour RGBA16F external=yes\n"));
	const RenderGraph first = Built(*set.Find(Name("main")), set);
	CHECK(Setting(first, "soften", "radius") == "6");
	CHECK(Setting(first, "far/soften", "radius") == "20");

	// A new default reaches the effect that kept it. A new pass reaches both.
	PipelineSet edited = set;
	std::string better = GLOW;
	better.replace(better.find("\"6\""), 3, "\"9\"");
	better.replace(better.find("writes \"out\""), 12, "writes \"soft\"");
	better += "node \"tint\" \"hsv\" view\nreads \"soft\" \"source\"\nwrites \"out\" \"colour\"\n";
	edited.Set(Name("my.glow"), Parse(better));
	const ReplacementPlan plan = PlanReplacement(set, edited, Runs);
	INFO(plan.Reason);
	REQUIRE(plan);
	CHECK(plan.Changed == std::vector<Name>{Name("my.glow")});
	CHECK(plan.Frames == std::vector<Name>{Name("main")});
	REQUIRE(plan.Touched.size() == 2);
	CHECK(plan.Touched[0].Path == Name("near"));
	CHECK(plan.Touched[1].Path == Name("far"));
	CHECK(plan.Touched[1].Document == Name("main"));
	CHECK(plan.Summary() == "2 instances in 1 frame");
	const RenderGraph second = Built(*edited.Find(Name("main")), edited);
	CHECK(second.Count() == 4);
	CHECK(Setting(second, "soften", "radius") == "9");
	CHECK(Setting(second, "far/soften", "radius") == "20");

	// Bad updates, each with a reason that leads to the line at fault.
	struct Bad {
		const char *What;
		std::string Text;
		Name Refused;
		std::vector<const char *> Says;
	};
	std::string unread = GLOW;
	unread.replace(unread.find("reads \"in\""), 10, "reads \"no\"");
	std::string renamed = GLOW;
	for (size_t at = renamed.find("\"in\""); at != std::string::npos; at = renamed.find("\"in\"", at + 1))
		renamed.replace(at, 4, "\"colour\"");
	std::string unspread = GLOW;
	unspread.resize(unspread.find("parameter"));
	for (const Bad &bad : {
			 Bad{"a read of nothing", unread, Name("my.glow"), {"soften", "\"no\""}},
			 Bad{"a renamed port", renamed, Name("main"), {"near", "\"in\"", "\"colour\""}},
			 Bad{"a parameter that went", unspread, Name("main"), {"far", "spread"}},
		 }) {
		INFO(bad.What);
		PipelineSet broken = edited;
		broken.Set(Name("my.glow"), Parse(bad.Text));
		const ReplacementPlan refused = PlanReplacement(edited, broken, Runs);
		INFO(refused.Reason);
		CHECK_FALSE(refused);
		CHECK(refused.Refused == bad.Refused);
		for (const char *said : bad.Says)
			CHECK(Says(refused.Reason, said));
	}
	// What was there still builds, node for node.
	const RenderGraph after = Built(*edited.Find(Name("main")), edited);
	CHECK(after.Count() == second.Count());
	CHECK(UnchangedResources(second, after).size() == after.ResourceCount());

	// A frame that was broken before does not block an edit elsewhere, and one the
	// edit does not reach is not asked about.
	PipelineSet stale = set;
	stale.Set(Name("old"), Parse("node \"x\" \"composite\" view\nset \"graph\" \"gone\"\n"));
	PipelineSet staleEdited = stale;
	staleEdited.Set(Name("my.glow"), Parse(better));
	std::vector<Name> asked;
	CHECK(PlanReplacement(stale, staleEdited, [&](const auto &document, const auto &within, auto &reason) {
		for (const Name name : within.Names())
			if (within.Find(name) == &document) asked.push_back(name);
		return Runs(document, within, reason);
	}));
	CHECK(std::find(asked.begin(), asked.end(), Name("plain")) == asked.end());

	// The error of a node deep inside names the document that holds its line.
	PipelineSet nested = set;
	nested.Set(Name("my.glow"), Parse(unread));
	nested.Set(Name("my.outer"), Parse(R"(resource "in" colour RGBA16F
input "in"
output "out"
node "inner" "composite" view
set "graph" "my.glow"
reads "in"
writes "out"
)"));
	const std::string deep =
		Why(Parse(R"(resource "lit" colour RGBA16F external=yes
node "top" "composite" view
set "graph" "my.outer"
reads "lit" "in"
writes "a" "out"
)"),
			nested,
			Status::UnknownName);
	CHECK(Says(deep, "(in subgraph \"my.glow\")"));
	CHECK_FALSE(Says(deep, "(in subgraph \"my.outer\")"));
}

TEST_CASE("a parameter reaches its nodes typed, nested and once", "[graph][subgraph]") {
	PipelineSet set;
	set.Set(Name("my.glow"), Parse(GLOW));
	const std::vector<SubgraphParameter> parameters = ParametersOf(*set.Find(Name("my.glow")), &set);
	REQUIRE(parameters.size() == 1);
	CHECK(parameters[0].Spec.Name == Name("spread"));
	CHECK(parameters[0].Spec.Widget == ParameterWidget::Number);
	CHECK(parameters[0].Spec.Default == "6");
	CHECK(parameters[0].Spec.HasRange);
	REQUIRE(parameters[0].Targets.size() == 1);
	CHECK(parameters[0].Targets[0].Node == Name("soften"));
	CHECK(parameters[0].Targets[0].Setting == Name("radius"));

	// Two passes on one name, one of them inside another subgraph.
	set.Set(Name("my.pair"), Parse(R"(resource "in" colour RGBA16F
input "in"
output "out"
node "inner" "composite" view
set "graph" "my.glow"
reads "in"
writes "half" "out"
node "own" "blur" view
reads "half" "source"
writes "out" "colour"
parameter "width" "inner" "spread"
parameter "width" "own" "radius"
parameter "kernel" "own" "kernel"
)"));
	const std::string use = R"(resource "lit" colour RGBA16F external=yes
node "p" "composite" view
set "graph" "my.pair"
reads "lit" "in"
writes "o" "out"
)";
	RenderGraph graph = Built(Parse(use + "set \"width\" \"11\"\nset \"kernel\" \"box\"\n"), set);
	CHECK(Setting(graph, "soften", "radius") == "11");
	CHECK(Setting(graph, "own", "radius") == "11");
	CHECK(Setting(graph, "own", "kernel") == "box");
	// A line further down reaches it by the composite's name, and one aimed at the
	// node itself is the more exact of the two.
	graph = Built(
		Parse(
			use + "set \"width\" \"11\"\nenable \"p\" yes\nset \"width\" \"12\" \"p\"\n"
				  "set \"radius\" \"13\" \"own\"\n"
		),
		set
	);
	CHECK(Setting(graph, "soften", "radius") == "12");
	CHECK(Setting(graph, "own", "radius") == "13");

	struct Case {
		std::string Lines;
		std::vector<const char *> Says;
	};
	for (const Case &refused : {
			 Case{"set \"width\" \"wide\"\n", {"\"p\"", "width", "wide", "radius"}},
			 Case{"set \"width\" \"99\"\n", {"\"p\"", "width", "99"}},
			 Case{"set \"kernel\" \"round\"\n", {"\"p\"", "kernel", "round"}},
			 Case{"set \"spread\" \"2\"\n", {"\"p\"", "spread", "width", "kernel"}},
		 }) {
		INFO(refused.Lines);
		const std::string reason = Why(Parse(use + refused.Lines), set, Status::BadSetting);
		for (const char *said : refused.Says)
			CHECK(Says(reason, said));
	}

	// Lines that no composite could use are refused in the subgraph itself.
	for (const auto &[line, said] : std::vector<std::pair<std::string, const char *>>{
			 {"parameter \"x\" \"gone\" \"radius\"\n", "gone"},
			 {"parameter \"graph\" \"soften\" \"sigma\"\n", "composite uses it"},
			 {"parameter \"enabled\" \"soften\" \"sigma\"\n", "composite uses it"},
			 {"parameter \"again\" \"soften\" \"radius\"\n", "already"},
		 }) {
		INFO(line);
		std::string reason;
		CHECK_FALSE(Runs(Parse(GLOW + line), set, reason));
		INFO(reason);
		CHECK(Says(reason, said));
	}
}

TEST_CASE("a composite wired for an older version still binds, or says why not", "[graph][subgraph]") {
	// Version 2 swapped two inputs, renamed the output and the parameter, and dropped
	// another. Version 3 renamed the output again.
	PipelineSet set;
	set.Set(Name("my.mix"), Parse(R"(version 3
resource "first" colour RGBA16F
resource "second" colour RGBA16F
input "first"
input "second"
output "picture"
node "one" "blur" view
reads "first" "source"
writes "scratch" "colour"
node "two" "blur" view
reads "second" "source"
writes "picture" "colour"
parameter "width" "two" "radius"
migrate 1 input "first" "second"
migrate 1 input "second" "first"
migrate 1 output "out" "image"
migrate 1 parameter "spread" "width"
migrate 1 parameter "gone"
migrate 2 output "image" "picture"
)"));
	CHECK(VersionOf(*set.Find(Name("my.mix"))) == 3);
	const std::string lit = "resource \"a\" colour RGBA16F external=yes\n"
							"resource \"b\" colour RGBA16F external=yes\n";
	const PipelineDocument old = Parse(lit + R"(node "m" "composite" view
set "graph" "my.mix"
set "version" "1"
set "spread" "7"
set "gone" "1"
reads "a" "first"
reads "b" "second"
writes "o" "out"
)");
	const auto readOf = [](const RenderGraph &graph, uint32_t node) {
		return graph.FindResourceDesc(graph.Find({node})->Reads.front())->Name;
	};
	const RenderGraph graph = Built(old, set);
	CHECK(readOf(graph, 1) == Name("b"));
	CHECK(readOf(graph, 2) == Name("a"));
	CHECK(Target(graph, "two") == Name("o"));
	CHECK(Setting(graph, "two", "radius") == "7");

	// Written down, it is the same frame and needs no migration.
	PipelineDocument now = old;
	std::string error;
	REQUIRE(MigrateComposite(now, &set, Name("m"), error));
	const std::string text = Write(now);
	INFO(text);
	CHECK(CompositesOf(now)[0].WiredFor == 3);
	CHECK(Says(text, "\"width\" \"7\""));
	CHECK_FALSE(Says(text, "gone"));
	CHECK(UnchangedResources(graph, Built(now, set)).size() == graph.ResourceCount());
	const std::string once = text;
	REQUIRE(MigrateComposite(now, &set, Name("m"), error));
	CHECK(Write(now) == once);

	// A line outside the composite's block still uses the old name.
	const RenderGraph late = Built(Parse(Write(old).substr(17) + "set \"spread\" \"8\" \"m\"\n"), set);
	CHECK(Setting(late, "two", "radius") == "8");

	// A newer one is never guessed at, and what was dropped is named with both versions.
	const auto wired = [&](const char *version, const char *output) {
		return Parse(
			lit + "node \"m\" \"composite\" view\nset \"graph\" \"my.mix\"\nset \"version\" \"" + version +
			"\"\nreads \"a\" \"first\"\nreads \"b\" \"second\"\nwrites \"o\" \"" + output + "\"\n"
		);
	};
	const std::string newer = Why(wired("4", "picture"), set, Status::NewerVersion);
	CHECK(Says(newer, "version 4"));
	CHECK(Says(newer, "version 3"));
	const std::string unknown = Why(wired("2", "never"), set, Status::UnknownPort);
	CHECK(Says(unknown, "never"));
	CHECK(Says(unknown, "wired for version 2"));
	Why(wired("two", "picture"), set, Status::BadSetting);

	// A migration has to end at something the subgraph has, and start before it.
	const std::string body = "output \"x\"\nnode \"camera\" view\nwrites \"x\"\n";
	for (const char *line : {
			 "version 2\nmigrate 1 output \"y\" \"z\"\n",
			 "version 2\nmigrate 2 output \"y\" \"x\"\n",
			 "migrate 1 output \"y\" \"x\"\n",
			 "version 2\nmigrate 1 output \"y\" \"x\"\nmigrate 1 output \"y\"\n",
		 }) {
		INFO(line);
		std::string reason;
		CHECK_FALSE(Runs(Parse(line + body), set, reason));
		CHECK(Says(reason, "migration"));
	}
}

TEST_CASE("renames are noted against the version before, however often they change", "[graph][subgraph]") {
	const auto migrations = [](const PipelineDocument &document) {
		std::vector<std::string> lines;
		for (const Edit &edit : document.Edits())
			if (edit.Kind == EditKind::Migrate)
				lines.push_back(
					std::to_string(edit.Number) + ' ' + std::string(edit.Key.Text()) + ' ' +
					std::string(edit.Name.Text()) + '>' + std::string(edit.Target.Text())
				);
		return lines;
	};
	PipelineDocument document = Parse(GLOW);
	const Renamed out{Name("out"), Name("image")};
	RecordRenames(document, "output", {&out, 1});
	CHECK(migrations(document).empty());

	document = Parse(std::string("version 2\n") + GLOW);
	RecordRenames(document, "output", {&out, 1});
	const Renamed again{Name("image"), Name("picture")};
	RecordRenames(document, "output", {&again, 1});
	CHECK(migrations(document) == std::vector<std::string>{"1 output out>picture"});
	// A swap is one step, not two in a row.
	const Renamed swap[] = {{Name("a"), Name("b")}, {Name("b"), Name("a")}};
	RecordRenames(document, "input", swap);
	CHECK(
		migrations(document) == std::vector<std::string>{"1 output out>picture", "1 input a>b", "1 input b>a"}
	);
	RecordRenames(document, "input", swap);
	const Renamed gone{Name("picture"), {}};
	RecordRenames(document, "output", {&gone, 1});
	CHECK(migrations(document) == std::vector<std::string>{"1 output out>"});
}

TEST_CASE("a published subgraph keeps its content whatever happens around it", "[graph][subgraph]") {
	PipelineSet set;
	set.Set(Name("my.glow"), Parse(GLOW));
	set.Set(Name("my.outer"), Parse(R"(version 2
resource "in" colour RGBA16F
input "in"
output "out"
node "inner" "composite" view
set "graph" "my.glow"
reads "in"
writes "out"
parameter "amount" "inner" "spread"
)"));
	std::string error;
	const Name published = PublishSubgraph(set, Name("my.outer"), error);
	INFO(error);
	REQUIRE(published == Name("my.outer@2"));
	CHECK(IsPublishedName(published));
	CHECK_FALSE(IsPublishedName(Name("my.outer")));
	CHECK_FALSE(IsPublishedName(Name("me@home")));
	CHECK_FALSE(IsPublishedName(Name("my.outer@0")));
	CHECK(PublishSubgraph(set, Name("my.outer"), error) == published);
	const uint64_t kept = RevisionOf(*set.Find(published), &set);

	// The subgraph inside it changes; the copy holds that one's nodes and does not.
	PipelineSet later = set;
	std::string wider = GLOW;
	wider.replace(wider.find("\"6\""), 3, "\"30\"");
	later.Set(Name("my.glow"), Parse(wider));
	CHECK(RevisionOf(*later.Find(Name("my.outer")), &later) != RevisionOf(*set.Find(Name("my.outer")), &set));
	CHECK(RevisionOf(*later.Find(published), &later) == kept);
	CHECK_FALSE(PublishSubgraph(later, Name("my.outer"), error).IsValid());
	CHECK(Says(error, "raise the version"));
	CHECK(PlanReplacement(set, later, Runs));

	const auto frame = [](const std::string &graph) {
		return Parse(
			"resource \"lit\" colour RGBA16F external=yes\nnode \"o\" \"composite\" view\nset \"graph\" \"" +
			graph + "\"\nset \"amount\" \"3\"\nreads \"lit\" \"in\"\nwrites \"x\" \"out\"\n"
		);
	};
	CHECK(Setting(Built(frame("my.outer@2"), later), "soften", "radius") == "3");

	// It cannot be edited or taken away, and a frame never publishes.
	PipelineSet tampered = set;
	tampered.Set(published, Parse(GLOW));
	const ReplacementPlan changed = PlanReplacement(set, tampered, Runs);
	CHECK(changed.Refused == published);
	CHECK(Says(changed.Reason, "never changes"));
	tampered.Remove(published);
	CHECK_FALSE(PlanReplacement(set, tampered, Runs));
	set.Set(Name("main"), frame("my.outer@2"));
	CHECK_FALSE(PublishSubgraph(set, Name("main"), error).IsValid());
	CHECK_FALSE(PublishSubgraph(set, published, error).IsValid());

	// A composite moves from one published version to the next through its migrations.
	set.Set(Name("my.outer"), Parse(R"(version 3
resource "source" colour RGBA16F
input "source"
output "out"
node "inner" "composite" view
set "graph" "my.glow"
reads "source" "in"
writes "out"
parameter "strength" "inner" "spread"
migrate 2 input "in" "source"
migrate 2 parameter "amount" "strength"
)"));
	const Name next = PublishSubgraph(set, Name("my.outer"), error);
	INFO(error);
	REQUIRE(next == Name("my.outer@3"));
	PipelineDocument moved = *set.Find(Name("main"));
	REQUIRE(MigrateComposite(moved, &set, Name("o"), error, next));
	CHECK(CompositesOf(moved)[0].Graph == next);
	CHECK(CompositesOf(moved)[0].WiredFor == 3);
	CHECK(Setting(Built(moved, set), "soften", "radius") == "3");
}

TEST_CASE(
	"a revision is the content, and history survives exactly what did not change", "[graph][subgraph]"
) {
	PipelineSet set;
	set.Set(Name("my.glow"), Parse(GLOW));
	const PipelineDocument glow = Parse(GLOW);
	const uint64_t revision = RevisionOf(glow, &set);
	CHECK(RevisionText(revision).size() == 16);
	// The same text on another machine is the same revision.
	CHECK(RevisionText(revision) == RevisionText(RevisionOf(Parse(GLOW), &set)));
	CHECK(
		RevisionOf(Parse(std::string(GLOW) + "move \"soften\" 10 20\ncomment \"soften\" \"mine\"\n"), &set) ==
		revision
	);
	CHECK(RevisionOf(Parse(std::string(GLOW) + "enable \"soften\" no\n"), &set) != revision);

	// Two chains into two history targets. An edit of one leaves the other.
	const auto frame = [](const char *radius) {
		return Parse(
			std::string(R"(resource "lit" colour RGBA16F external=yes
resource "held-a" colour RGBA16F lifetime=history
resource "held-b" colour RGBA16F lifetime=history
node "a" "blur" view
reads "lit" "source"
writes "held-a" "colour"
node "mid" "blur" view
reads "lit" "source"
writes "between" "colour"
set "radius" ")") +
			radius + R"("
node "b" "blur" view
reads "between" "source"
writes "held-b" "colour"
)"
		);
	};
	const RenderGraph before = Built(frame("2"), set);
	const RenderGraph after = Built(frame("3"), set);
	const std::vector<Name> same = UnchangedResources(before, after);
	const auto holds = [&](const char *name) {
		return std::find(same.begin(), same.end(), Name(name)) != same.end();
	};
	CHECK(holds("lit"));
	CHECK(holds("held-a"));
	CHECK_FALSE(holds("between"));
	CHECK_FALSE(holds("held-b"));
}

TEST_CASE("version, parameter and migrate lines survive a round trip", "[graph][subgraph]") {
	const std::string text = R"(version 4
output "x"
node "soften" "blur" view
writes "x" "colour"
parameter "spread wide" "soften" "radius"
migrate 1 parameter "old \"one\"" "spread wide"
migrate 2 input "gone"
)";
	const PipelineDocument document = Parse(text);
	CHECK(Write(Parse(Write(document).substr(17))) == Write(document));
	size_t seen = 0;
	for (const Edit &edit : document.Edits()) {
		if (edit.Kind == EditKind::Version) CHECK(edit.Number == 4);
		if (edit.Kind == EditKind::Parameter) CHECK(edit.Key == Name("radius"));
		if (edit.Kind == EditKind::Migrate && edit.Number == 1) CHECK(edit.Name == Name("old \"one\""));
		if (edit.Kind == EditKind::Migrate && edit.Number == 2) CHECK_FALSE(edit.Target.IsValid());
		seen += edit.Kind == EditKind::Version || edit.Kind == EditKind::Parameter ||
						edit.Kind == EditKind::Migrate
					? 1
					: 0;
	}
	CHECK(seen == 4);
	for (const char *line :
		 {"version\n",
		  "version x\n",
		  "parameter \"a\"\n",
		  "migrate 1 node \"a\"\n",
		  "migrate \"a\" \"b\"\n"}) {
		INFO(line);
		PipelineDocument ignored;
		PipelineDocumentError error;
		CHECK(Read(std::string("renderpipeline 4\n") + line, ignored, error) != Status::Ok);
	}
}

TEST_CASE(
	"the instances of a hostile set are counted no further than a frame holds", "[graph][subgraph][hostile]"
) {
	const PipelineSet before = test::MultiplyingSubgraphs(test::Handing::Nothing);
	PipelineSet after = before;
	after.Set(Name("main"), test::MultiplyingFrame(test::Handing::Nothing));
	const auto instances = InstancesIn(after, Name("main"), *after.Find(Name("main")));
	REQUIRE(instances.size() == RenderGraph::MAXIMUM_NODES);
	CHECK(instances.front().Path == Name("t"));

	const ReplacementPlan plan = PlanReplacement(before, after, Runs);
	CHECK(plan.Changed == std::vector{Name("main")});
	CHECK(plan.Refused == Name("main"));
}
