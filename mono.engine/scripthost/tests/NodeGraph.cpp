// The NodeGraph script library, through both VMs: define, build, run, hooks,
// refusals, limits, the read-only guard and views.

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/script/NodeGraphService.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

TEST_SUITE_ID("engine.scripthost.nodegraph")
TEST_DEPENDS("engine.ang.runner")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;

namespace {
	// Crosses one simulation tick, so waiting script threads resume.
	void Beat(Store &store, Runtime &runtime) {
		store.ClearChanges();
		store.AdvanceTick(store.Time().Delta);
		runtime.Heartbeat(store.Time().Delta);
		store.FlushSignals();
	}

	void MustRun(Runtime &runtime, const std::string &source) {
		INFO(source);
		const bool ok = runtime.Run(source.c_str());
		INFO(runtime.LastError());
		REQUIRE(ok);
	}

	std::unique_ptr<Runtime> Make(Store &store, Language language) {
		engine::scene::EnsureClassTree();
		engine::gui::RegisterGuiClasses();
		return MakeRuntime(store, language);
	}

	constexpr const char *LUAU_SETUP = R"(
local NG = NodeGraph
local reg = NG.Registry.new()
reg:DefineType("text", { Wire = Color3.new(1, 0, 0) })
reg:DefineNode({
	Id = "math.add",
	Inputs = { { Name = "a", Type = "number" }, { Name = "b", Type = "number", Default = 0 } },
	Outputs = { { Name = "sum", Type = "number" } },
	Evaluate = function(ctx, i) return { sum = i.a + i.b } end,
})
reg:DefineNode({
	Id = "text.make",
	Outputs = { { Name = "out", Type = "text" } },
	Evaluate = function() return { out = "hi" } end,
})
reg:DefineNode({
	Id = "boom",
	Outputs = { { Name = "out", Type = "number" } },
	Evaluate = function() error("kaboom") end,
})
reg:DefineNode({
	Id = "writer",
	Outputs = { { Name = "out", Type = "number" } },
	Evaluate = function() Instance.new("Folder").Parent = workspace return { out = 1 } end,
})
reg:DefineNode({
	Id = "impure.writer",
	Pure = false,
	Outputs = { { Name = "out", Type = "number" } },
	Evaluate = function() Instance.new("Folder").Parent = workspace return { out = 1 } end,
})
)";

	constexpr const char *JS_SETUP = R"(
const NG = NodeGraph;
const reg = new NG.Registry();
reg.DefineType("text", {});
reg.DefineNode({
	Id: "math.add",
	Inputs: [{ Name: "a", Type: "number" }, { Name: "b", Type: "number", Default: 0 }],
	Outputs: [{ Name: "sum", Type: "number" }],
	Evaluate: (ctx, i) => ({ sum: i.a + i.b }),
});
reg.DefineNode({ Id: "text.make", Outputs: [{ Name: "out", Type: "text" }], Evaluate: () => ({ out: "hi" }) });
reg.DefineNode({ Id: "boom", Outputs: [{ Name: "out", Type: "number" }], Evaluate: () => { throw new Error("kaboom"); } });
)";
}

TEST_CASE("Luau builds, runs and caches a graph", "[scripthost][nodegraph]") {
	Store store("nodegraph_luau");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, std::string(LUAU_SETUP) + R"(
local g = NG.Graph.new(reg)
local a = g:AddNode("math.add", { b = 2 })
local b = g:AddNode("math.add")
g:Link(a, "sum", b, "a")
local runner = NG.Runner.new(g, "Tick")
local visits = 0
local connection = runner.PreNode:Connect(function(info) visits += 1 end)
local report = runner:Run({ [a] = { a = 1 } })
assert(runner:Output(b, "sum") == 3, "sum")
assert(report.Ran == 2, "ran " .. report.Ran)
assert(visits == 2, "hooks " .. visits)
local again = runner:Run({ [a] = { a = 1 } })
assert(again.Cached == 2, "cached")
connection:Disconnect()
runner:Run({ [a] = { a = 5 } })
assert(visits == 4, "disconnect")
assert(runner:Output(b, "sum") == 7)
assert(#g:GetNodes() == 2 and #g:GetLinks() == 1)
)");
}

TEST_CASE("Luau refusals, failures and the read-only guard", "[scripthost][nodegraph]") {
	Store store("nodegraph_luau_refusals");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, std::string(LUAU_SETUP) + R"(
local g = NG.Graph.new(reg)
local t = g:AddNode("text.make")
local s = g:AddNode("math.add")
local ok, err = pcall(function() g:Link(t, "out", s, "a") end)
assert(not ok and string.find(tostring(err), "does not connect"), tostring(err))
local boom = g:AddNode("boom")
local pure = g:AddNode("writer")
local impure = g:AddNode("impure.writer")
local report = NG.Runner.new(g):Run({ [s] = { a = 1 } })
assert(report.Nodes[boom].Status == "failed", "boom")
assert(string.find(report.Nodes[boom].Note, "kaboom"), report.Nodes[boom].Note)
assert(report.Nodes[pure].Status == "failed", "pure writer must fail")
assert(string.find(report.Nodes[pure].Note, "read%-only"), report.Nodes[pure].Note)
assert(report.Nodes[impure].Status == "ran", "impure writer runs")
local okTick, tickErr = pcall(function() NG.Runner.new(g, "Later") end)
assert(not okTick)
local big = NG.Graph.new(reg)
local okLimit = pcall(function() for i = 1, 4100 do big:AddNode("math.add") end end)
assert(not okLimit, "node limit")
)");
}

TEST_CASE("Luau views paint through a function or onto a NodeCanvas", "[scripthost][nodegraph]") {
	Store store("nodegraph_luau_view");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, std::string(LUAU_SETUP) + R"(
local g = NG.Graph.new(reg)
local a = g:AddNode("math.add", nil, Vector2.new(0, 0))
local b = g:AddNode("math.add", nil, Vector2.new(300, 0))
g:Link(a, "sum", b, "a")
local view = NG.View.new(g, { Theme = "Blueprint" })
local painted = 0
view.Paint = function(commands, graph)
	painted = #commands
	assert(graph == g)
end
assert(painted > 0, "paint")
view.Paint = nil
local canvas = Instance.new("NodeCanvas")
view.Parent = canvas
local nodes, links = 0, 0
for _, child in canvas:GetChildren() do
	if child:IsA("NodeCanvasNode") then nodes += 1 end
	if child:IsA("NodeCanvasLink") then links += 1 end
end
assert(nodes == 2 and links == 1, nodes .. " " .. links)
-- A player removing the wire on the canvas reaches the graph on the next run.
for _, child in canvas:GetChildren() do
	if child:IsA("NodeCanvasLink") then child:Destroy() end
end
NG.Runner.new(g):Run({ [a] = { a = 1 }, [b] = { a = 1 } })
assert(#g:GetLinks() == 0, "pulled unlink")
)");
}

TEST_CASE(
	"a view reads nodes removed and copied on its canvas back into the graph", "[scripthost][nodegraph]"
) {
	Store store("nodegraph_luau_canvas_edits");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, std::string(LUAU_SETUP) + R"(
local g = NG.Graph.new(reg)
local a = g:AddNode("math.add", { b = 5 }, Vector2.new(0, 0))
local b = g:AddNode("math.add", nil, Vector2.new(300, 0))
local view = NG.View.new(g)
local canvas = Instance.new("NodeCanvas")
view.Parent = canvas
local node = canvas:FindFirstChild(a)
assert(node.NodeType == "math.add", "drawn with its def")
-- What the canvas editor does for a duplicate: a clone with a fresh id.
local copy = node:Clone()
copy.NodeId = a .. "_2"
copy.Name = a .. "_2"
copy.Parent = canvas
canvas:FindFirstChild(b):Destroy()
view:Refresh()
local ids = {}
for _, n in g:GetNodes() do
	ids[n.Id] = n
end
assert(ids[b] == nil, "removed on the canvas")
assert(ids[a .. "_2"] ~= nil, "copied on the canvas")
assert(ids[a .. "_2"].Params.b == 5, "the copy keeps its params")
-- The insert menu's rows, filtered by name and by what a dropped wire could reach.
local rows = NodeGraphService:InsertMatches(view._handle, "add", nil)
assert(#rows == 1 and rows[1].Id == "math.add", "matched by name")
local output = canvas:FindFirstChild(a):FindFirstChild("out:sum")
assert(#NodeGraphService:InsertMatches(view._handle, "", output) == 1, "only math.add takes a number")
local made = g:AddNode("math.add", nil, Vector2.new(0, 200))
assert(NodeGraphService:LinkInserted(view._handle, made, output), "wired to the new node")
assert(#g:GetLinks() == 1)
-- A script node reads its params, defaults filled in, from ctx.Params.
reg:DefineNode({
	Id = "value.number",
	Params = { { Name = "value", Type = "number", Default = 7 } },
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(ctx) return { value = ctx.Params.value } end,
})
local p = NG.Graph.new(reg)
local seven = p:AddNode("value.number")
local nine = p:AddNode("value.number", { value = 9 })
local run = NG.Runner.new(p)
run:Run()
assert(run:Output(seven, "value") == 7 and run:Output(nine, "value") == 9, "params")
)");
}

TEST_CASE("a canvas node's Enabled and bypass reach the graph's run", "[scripthost][nodegraph]") {
	Store store("nodegraph_luau_canvas_policy");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, std::string(LUAU_SETUP) + R"(
local g = NG.Graph.new(reg)
local a = g:AddNode("math.add", nil, Vector2.new(0, 0))
local view = NG.View.new(g)
local canvas = Instance.new("NodeCanvas")
view.Parent = canvas
local node = canvas:FindFirstChild(a)
assert(node.Enabled, "drawn enabled")
node.Enabled = false
local report = NG.Runner.new(g):Run({ [a] = { a = 1, b = 2 } })
assert(g:GetNodes()[1].Disabled, "pulled disabled")
assert(report.Nodes[a].Status == "skipped", report.Nodes[a].Status)
g:SetDisabled(a, false)
report = NG.Runner.new(g):Run({ [a] = { a = 1, b = 2 } })
assert(report.Nodes[a].Status == "ran", report.Nodes[a].Status)
)");
}

TEST_CASE("a view gives params widgets and labels wires with what ran", "[scripthost][nodegraph]") {
	Store store("nodegraph_luau_view_widgets");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, std::string(LUAU_SETUP) + R"(
reg:DefineNode({
	Id = "value.number",
	Icon = "number",
	Color = Color3.new(0, 0, 1),
	Params = {
		{ Name = "value", Type = "number", Default = 2, Minimum = 0, Maximum = 10 },
		{ Name = "mode", Type = "string", Default = "a", Choices = { "a", "b" } },
	},
	Outputs = { { Name = "value", Type = "number" } },
	Evaluate = function(ctx) return { value = ctx.Params.value } end,
})
local g = NG.Graph.new(reg)
local n = g:AddNode("value.number", nil, Vector2.new(0, 0))
local s = g:AddNode("math.add", nil, Vector2.new(300, 0))
g:Link(n, "value", s, "a")
local view = NG.View.new(g)
local canvas = Instance.new("NodeCanvas")
view.Parent = canvas
local node = canvas:FindFirstChild(n)
assert(node.InputPortLayout == Enum.InputPortLayout.Rows, "rows")
assert(node.Icon == "number" and node.AccentColor3 == Color3.new(0, 0, 1), "the type's look")
assert(node:FindFirstChild("Header") == nil and node:FindFirstChild("Title") == nil, "no generated labels")
local slider = node:FindFirstChild("param:value")
assert(slider and slider.Kind == Enum.NodeWidgetKind.Slider and slider.Value == 2, "a slider for a ranged number")
assert(slider.Maximum == 10, "its range")
local mode = node:FindFirstChild("param:mode")
assert(mode and mode.Kind == Enum.NodeWidgetKind.Dropdown and mode.Options == "a\nb", "a dropdown for choices")
assert(canvas:FindFirstChild(s):FindFirstChild("in:a").Label == "a", "ports are labelled")
-- A person moving the slider reaches the graph's next run, and the wire shows it.
slider.Value = 6
local runner = NG.Runner.new(g)
runner:Run()
assert(runner:Output(s, "sum") == 6, "the widget's value ran")
local link
for _, child in canvas:GetChildren() do
	if child:IsA("NodeCanvasLink") then link = child end
end
assert(link.ValueText == "6", "the wire's value: " .. link.ValueText)
-- A script's own edit wins over what the canvas last showed.
g:SetParam(n, "value", 1)
assert(node:FindFirstChild("param:value").Value == 1, "pushed to the widget")
)");
}

TEST_CASE("a manager builds, wires, edits, saves and loads canvas nodes", "[scripthost][nodegraph]") {
	Store store("nodegraph_luau_manager");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, R"(
local NG = NodeGraph
assert(table.find(NG.Icons, "robot"), "icons")
local canvas = Instance.new("NodeCanvas")
local manager = NG.Manager.new(canvas)
manager:DefineType("number", { Color = Color3.new(0, 1, 0), Shape = "Diamond" })
manager:DefineNode({
	Id = "num", Title = "Number", Icon = "number", Color = Color3.new(1, 0, 0),
	Outputs = { { Name = "out", Type = "number" } },
	Widgets = { { Kind = "Slider", Key = "v", Min = 0, Max = 5, Value = 2 } },
})
manager:DefineNode({
	Id = "sink", Title = "Sink",
	Inputs = { { Name = "in", Type = "number", Label = "value" } },
	Widgets = {
		{ Kind = "Toggle", Key = "on", Checked = true },
		{ Kind = "Dropdown", Key = "mode", Options = { "x", "y" }, Value = "y" },
		{ Kind = "Color", Key = "tint", Color = Color3.new(1, 1, 0) },
	},
})
local added = 0
manager.NodeAdded:Connect(function() added += 1 end)
local a = manager:AddNode("num", Vector2.new(10, 20))
local b = manager:AddNode("sink", Vector2.new(300, 20), "sink")
assert(added == 2, "NodeAdded")
assert(a.Title == "Number" and a.Icon == "number" and a.AccentColor3 == Color3.new(1, 0, 0), "template look")
local out = manager:GetPort(a, "out", "Output")
assert(out.Shape == Enum.NodePortShape.Diamond and out.BackgroundColor3 == Color3.new(0, 1, 0), "type look")
assert(manager:GetPort(b, "in").Label == "value", "port label")
assert(manager:GetValue(a, "v") == 2 and manager:GetValue(b, "mode") == "y" and manager:GetValue(b, "on") == true, "values")
local link = manager:Connect(a, "out", "sink", "in")
assert(#manager:GetLinks() == 1 and #manager:GetLinksOf(b) == 1, "linked")
manager:SetValue(a, "v", 4)
assert(manager:GetValues(a).v == 4, "set")
manager:SetStatus("sink", { State = "Running", Progress = 0.5, Subtitle = "busy", Badge = "2ms", Text = "half" })
assert(b.State == Enum.NodeState.Running and b.Progress == 0.5 and b.Subtitle == "busy" and b.Badge == "2ms", "status")
manager:StyleLink(link, { Dashed = true, Route = "Orthogonal", Thickness = 3 })
assert(link.Dashed and link.Route == Enum.NodeLinkRoute.Orthogonal and link.LineThickness == 3, "link style")
manager:SetOutputValue(a, "out", 4)
assert(link.ValueText == "4", "wire value")
local waypoint = manager:AddWaypoint(link, Vector2.new(150, 200), true)
assert(waypoint.ShowValue and #manager:GetWaypoints(link) == 1, "waypoint")
local saved = manager:Serialize()
assert(#saved.Nodes == 2 and #saved.Links == 1 and #saved.Links[1].Waypoints == 1, "serialized")
manager:Load(saved)
assert(#manager:GetNodes() == 2 and #manager:GetLinks() == 1, "loaded")
assert(manager:GetValue(manager:GetNodes()[1], "v") == 4, "values reloaded")
manager:RemoveNode("sink")
assert(#manager:GetLinks() == 0 and manager:GetNode("sink") == nil, "removed with its wires")
manager:Destroy()
)");
}

TEST_CASE("a manager groups, steps, compresses and expands nodes", "[scripthost][nodegraph]") {
	Store store("nodegraph_luau_manager_custom");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, R"(
local NG = NodeGraph
local canvas = Instance.new("NodeCanvas")
local m = NG.Manager.new(canvas, { Palette = false })
m:DefineType("number", { Color = Color3.new(0, 0, 1) })
m:DefineNode({ Id = "src", Title = "Source", Outputs = { { Name = "out", Type = "number" } } })
m:DefineNode({
	Id = "op", Title = "Op",
	Inputs = { { Name = "in", Type = "number" } }, Outputs = { { Name = "out", Type = "number" } },
	Widgets = { { Kind = "Slider", Key = "gain", Min = 0, Max = 4, Value = 1 }, { Kind = "Color", Key = "tint", Color = Color3.new(1, 0, 0) } },
})
m:DefineNode({ Id = "sink", Title = "Sink", Inputs = { { Name = "in", Type = "number" } } })
local src = m:AddNode("src", Vector2.new(0, 0), "src")
local a = m:AddNode("op", Vector2.new(300, 0), "a")
local b = m:AddNode("op", Vector2.new(600, 0), "b")
local sink = m:AddNode("sink", Vector2.new(900, 0), "sink")
m:Connect(src, "out", a, "in")
local inner = m:Connect(a, "out", b, "in")
m:AddWaypoint(inner, Vector2.new(450, 100), true)
m:Connect(b, "out", sink, "in")

-- Step rows: one per step, the extra ones go, and they are not values.
m:SetSteps(a, { { Label = "read", State = "Done", Note = "1.2s" }, { Label = "write", State = "Running" }, { Label = "check" } })
assert(a:FindFirstChild("step:3") ~= nil and a["step:2"].Value == 1, "steps")
m:SetSteps(a, { { Label = "read", State = "Done" } })
assert(a:FindFirstChild("step:2") == nil, "fewer steps")
assert(m:GetValues(a)["step:1"] == nil, "a step is not a value")

-- A group holds its nodes where they were.
local group = m:Group({ a, b }, "Stage")
assert(a.Parent == group and b.Parent == group, "grouped")
m:Ungroup(group)
assert(a.Parent == canvas and a.Position.X.Offset == 300, "ungrouped in place")

-- Compress: one node with proxy ports and promoted widgets, outside wires moved.
m:SetValue(b, "gain", 3)
local custom = m:Compress({ a, b }, "Pair")
assert(m:GetNode("a") == nil and m:GetNode("b") == nil, "inner nodes gone")
assert(m:GetPort(custom, "a/in", "Input") ~= nil and m:GetPort(custom, "b/out", "Output") ~= nil, "proxy ports")
assert(m:GetValue(custom, "b/gain") == 3, "promoted value")
assert(#m:GetLinks() == 2 and #m:GetLinksOf(custom) == 2, "outside wires on the custom node")
m:SetValue(custom, "a/gain", 2)

-- Saved as a template, it builds fresh copies.
m:SaveAsTemplate(custom, "pair")
local copy = m:AddNode("pair", Vector2.new(0, 300))
assert(m:GetCustomSpec(copy) ~= nil and m:GetPort(copy, "a/in", "Input") ~= nil, "template copy")
local copyId = copy.NodeId

-- Serialize and Load keep custom nodes and groups.
local customId = custom.NodeId
m:Group({ src }, "Inputs")
local saved = m:Serialize()
m:Load(saved)
assert(#m:GetGroups() == 1, "group reloaded")
assert(m:GetCustomSpec(copyId) ~= nil, "custom reloaded")
custom = m:GetNode(customId)
assert(custom ~= nil and m:GetValue(custom, "a/gain") == 2, "custom values reloaded")

-- Expand puts the pair back, edited values and all, with every wire, even
-- where the templates the inner nodes came from are not defined.
local other = NG.Manager.new(canvas, { Palette = false })
local made = other:Expand(custom)
assert(made[1].Title == "Op" and other:GetPort(made[1], "in", "Input") ~= nil, "built from its own spec")
assert(#made == 2, "two inner nodes")
assert(other:GetValue("a", "gain") == 2 and other:GetValue("b", "gain") == 3, "values back")
assert(other:GetValue("a", "tint") == Color3.new(1, 0, 0), "colour back")
local wires = 0
for _, link in other:GetLinks() do
	if (link.FromNode == "src" and link.ToNode == "a") or (link.FromNode == "a" and link.ToNode == "b") or (link.FromNode == "b" and link.ToNode == "sink") then
		wires += 1
	end
	if link.FromNode == "a" and link.ToNode == "b" then
		assert(#other:GetWaypoints(link) == 1, "inner waypoint kept")
	end
end
assert(wires == 3, "every wire back: " .. wires)
)");
}

TEST_CASE("a JavaScript manager builds and wires canvas nodes like Luau", "[scripthost][nodegraph]") {
	Store store("nodegraph_js_manager");
	const auto runtime = Make(store, Language::JavaScript);
	MustRun(*runtime, R"(
const canvas = Instance.new("NodeCanvas");
const manager = new NodeGraph.Manager(canvas);
manager.DefineNode({ Id: "num", Title: "Number", Outputs: [{ Name: "out", Type: "number" }],
	Widgets: [{ Kind: "Number", Key: "v", Value: 3 }] });
manager.DefineNode({ Id: "sink", Inputs: [{ Name: "in", Type: "number" }] });
const a = manager.AddNode("num", Vector2.new(0, 0));
const b = manager.AddNode("sink", Vector2.new(300, 0), "sink");
if (a.Title !== "Number") throw new Error("title");
const link = manager.Connect(a, "out", "sink", "in");
if (manager.GetLinks().length !== 1) throw new Error("linked");
if (manager.GetValue(a, "v") !== 3) throw new Error("value");
manager.SetOutputValue(a, "out", "three");
if (link.ValueText !== "three") throw new Error("wire value");
manager.AddWaypoint(link, Vector2.new(100, 100), true);
const saved = manager.Serialize();
manager.Load(saved);
if (manager.GetNodes().length !== 2 || manager.GetLinks().length !== 1) throw new Error("reload");
if (NodeGraph.Icons.indexOf("eye") < 0) throw new Error("icons");
// Steps, groups and a compress and expand round trip, as in Luau.
manager.DefineNode({ Id: "op", Inputs: [{ Name: "in", Type: "number" }], Outputs: [{ Name: "out", Type: "number" }],
	Widgets: [{ Kind: "Slider", Key: "gain", Min: 0, Max: 4, Value: 1 }] });
const op = manager.AddNode("op", Vector2.new(150, 0), "op");
manager.Disconnect(manager.GetLinks()[0]);
manager.Connect(manager.GetNode("num_1") || manager.GetNodes().find((n) => n.NodeType === "num"), "out", op, "in");
manager.Connect(op, "out", "sink", "in");
manager.SetSteps(op, [{ Label: "read", State: "Done" }, { Label: "write", State: "Running" }]);
if (!op.FindFirstChild("step:2")) throw new Error("steps");
const group = manager.Group([op], "Stage");
if (op.Parent !== group && !op.Parent.Equals(group)) throw new Error("grouped");
manager.Ungroup(group);
manager.SetValue(op, "gain", 3);
const custom = manager.Compress([op], "Wrapped");
if (manager.GetValue(custom, "op/gain") !== 3) throw new Error("promoted");
if (manager.GetLinksOf(custom).length !== 2) throw new Error("outside wires moved");
manager.SetValue(custom, "op/gain", 2);
const back = manager.Expand(custom);
if (back.length !== 1 || manager.GetValue("op", "gain") !== 2) throw new Error("expanded");
if (manager.GetLinksOf("op").length !== 2) throw new Error("wires back");
manager.Destroy();
)");
}

TEST_CASE("JavaScript builds, runs, hooks and refuses", "[scripthost][nodegraph]") {
	Store store("nodegraph_js");
	const auto runtime = Make(store, Language::JavaScript);
	MustRun(*runtime, std::string(JS_SETUP) + R"(
const g = new NG.Graph(reg);
const a = g.AddNode("math.add", { b: 2 });
const b = g.AddNode("math.add");
g.Link(a, "sum", b, "a");
const runner = new NG.Runner(g, "Tick");
let visits = 0;
runner.PostNode.Connect(() => { visits++; });
const report = runner.Run({ [a]: { a: 1 } });
if (runner.Output(b, "sum") !== 3) throw new Error("sum");
if (report.Ran !== 2 || visits !== 2) throw new Error("report");
let refused = false;
const t = g.AddNode("text.make");
try { g.Link(t, "out", b, "b"); } catch (e) { refused = String(e).includes("does not connect"); }
if (!refused) throw new Error("type refusal");
const boom = g.AddNode("boom");
const failed = runner.Run({ [a]: { a: 1 } });
if (failed.Nodes[boom].Status !== "failed" || !failed.Nodes[boom].Note.includes("kaboom")) throw new Error("failure");
const view = new NG.View(g, { Theme: "Minimal" });
let painted = 0;
view.Paint = (commands) => { painted = commands.length; };
if (painted === 0) throw new Error("paint");
)");
}

TEST_CASE("a script run is stopped at its byte limit", "[scripthost][nodegraph]") {
	Store store("nodegraph_limits");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, std::string(LUAU_SETUP) + R"(
local runs = 0
reg:DefineNode({
	Id = "big",
	Outputs = { { Name = "out", Type = "string" } },
	Evaluate = function() runs += 1 return { out = string.rep("x", 3 * 1024 * 1024) } end,
})
local g = NG.Graph.new(reg)
for _ = 1, 4 do g:AddNode("big", { n = 1 }) end
local ok, err = pcall(function() NG.Runner.new(g):Run() end)
assert(not ok and string.find(tostring(err), "output bytes"), tostring(err))
)");
}

namespace {
	// Workers for the host's async nodes. Without any, a beat runs the work on
	// the script's own thread, and a node that waits for `Release` never returns.
	struct Workers {
		Workers() {
			engine::parallel::Jobs::Start(2);
		}
		~Workers() {
			engine::parallel::Jobs::Stop();
		}
	};

	// A host graph of two nodes: an async one that makes an opaque value once
	// `Release` is set, and one that counts what it is given.
	struct HostGraph {
		std::shared_ptr<std::atomic<bool>> Release = std::make_shared<std::atomic<bool>>(true);

		engine::script::RuntimeLimits Limits() const {
			engine::script::RuntimeLimits limits;
			limits.NodeGraphs = std::make_shared<engine::script::NodeGraphHost>(engine::script::NodeGraphHost{
				.Names = [] { return std::vector<std::string>{"pictures"}; },
				.Open =
					[release = Release](
						std::string_view name,
						engine::ang::Registry &types,
						engine::ang::Graph &graph,
						std::string &error
					) {
						if (name != "pictures") {
							error = "no such graph";
							return false;
						}
						types = engine::ang::Registry::WithScalars();
						types.DefineType({.Id = "picture"});
						types.DefineNode(
							{.Id = "make",
							 .Outputs =
								 {{.Name = "out", .Type = "picture", .Dir = engine::ang::Direction::Output}},
							 .Mode = engine::ang::ExecMode::Async,
							 .Evaluate = [release](engine::ang::EvalContext &context) {
								 while (!release->load() && !context.Cancelled()) {
									 std::this_thread::yield();
								 }
								 context.SetOutput(
									 "out",
									 engine::ang::Value::FromBlob(
										 "picture",
										 {.Data = std::make_shared<int>(7), .Bytes = 64, .Identity = 9}
									 )
								 );
								 return engine::ang::NodeResult::Success();
							 }}
						);
						types.DefineNode(
							{.Id = "read",
							 .Inputs = {{.Name = "in", .Type = "picture", .Optional = true}},
							 .Outputs =
								 {{.Name = "value", .Type = "number", .Dir = engine::ang::Direction::Output}},
							 .Evaluate = [](engine::ang::EvalContext &context) {
								 const auto *blob = context.Input("in").Get<engine::ang::Blob>();
								 context.SetOutput(
									 "value",
									 engine::ang::Value(
										 blob != nullptr ? double(*static_cast<const int *>(blob->Data.get()))
														 : -1.0
									 )
								 );
								 return engine::ang::NodeResult::Success();
							 }}
						);
						return graph.Load({{.Id = "make", .Def = "make"}, {.Id = "read", .Def = "read"}}, {})
							.Ok;
					},
			});
			return limits;
		}
	};

	std::unique_ptr<Runtime> Make(Store &store, Language language, const HostGraph &host) {
		engine::scene::EnsureClassTree();
		engine::gui::RegisterGuiClasses();
		return MakeRuntime(store, language, host.Limits());
	}
}

TEST_CASE("RunAsync yields on async work and a host value is an opaque handle", "[scripthost][nodegraph]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		const Workers workers;
		Store store("nodegraph_async");
		HostGraph host;
		host.Release->store(false);
		const auto runtime = Make(store, language, host);
		MustRun(
			*runtime,
			language == Language::Luau ? R"(
assert(NodeGraph.Graph.hostNames()[1] == "pictures")
local g = NodeGraph.Graph.fromHost("pictures")
assert(not pcall(function() g:RemoveNode("make") end), "read-only")
assert(not pcall(function() g.Registry:DefineType("mine") end), "locked")
assert(not pcall(function() NodeGraph.Graph.fromHost("other") end))
assert(not pcall(function() NodeGraph.Runner.new(g, "Tick"):RunAsync() end))
local runner = NodeGraph.Runner.new(g)
local computed = 0
runner.PostCompute:Connect(function(info) if info.Node == "make" then computed += 1 end end)
local marker = Instance.new("Folder")
marker.Name = "Marker"
marker.Parent = workspace
task.spawn(function()
	local report = runner:RunAsync()
	local picture = runner:Output("make", "out")
	assert(picture.Type == "picture" and picture.Bytes == 64, "handle")
	assert(runner:Output("make", "out").NodeGraphBlob == picture.NodeGraphBlob, "stable handle")
	runner:Run({ read = { ["in"] = picture } })
	assert(runner:Output("read", "value") == 7, "handle resolves")
	assert(not pcall(function()
		runner:Run({ read = { ["in"] = { NodeGraphBlob = 99, Type = "picture" } } })
	end), "forged handle")
	assert(computed == 1, "hooks " .. computed)
	marker:SetAttribute("done", report.Complete)
end)
assert(marker:GetAttribute("done") == nil, "yielded")
)"
									   : R"(
if (NodeGraph.Graph.hostNames()[0] !== "pictures") throw new Error("names");
const g = NodeGraph.Graph.fromHost("pictures");
const refused = (body) => { try { body(); return false; } catch (_) { return true; } };
if (!refused(() => g.RemoveNode("make"))) throw new Error("read-only");
if (!refused(() => g.Registry.DefineType("mine"))) throw new Error("locked");
const runner = new NodeGraph.Runner(g);
const marker = Instance.new("Folder");
marker.Name = "Marker";
marker.Parent = workspace;
task.spawn(async () => {
	const report = await runner.RunAsync();
	const picture = runner.Output("make", "out");
	if (picture.Type !== "picture") throw new Error("handle");
	runner.Run({ read: { in: picture } });
	if (runner.Output("read", "value") !== 7) throw new Error("resolves");
	marker.SetAttribute("done", report.Complete);
});
)"
		);
		const auto marker = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Marker");
		REQUIRE(marker != engine::ecs::NULL_ENTITY);
		engine::ecs::AttributeValue done;
		Beat(store, *runtime);
		CHECK(!engine::ecs::GetAttribute(store, marker, engine::core::Name("done"), done));
		host.Release->store(true);
		// The host's work finishes on another thread, so beats are polled until
		// it lands. The bound only limits how long a failure takes to report, and
		// is ten seconds so a loaded machine starving that thread still passes.
		for (int beat = 0; beat < 5000 && runtime->LastError().empty(); ++beat) {
			Beat(store, *runtime);
			if (engine::ecs::GetAttribute(store, marker, engine::core::Name("done"), done)) {
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		INFO(runtime->LastError());
		CHECK(engine::ecs::GetAttribute(store, marker, engine::core::Name("done"), done));
	}
}

TEST_CASE("a published graph is followed through its instance", "[scripthost][nodegraph]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		Store store("nodegraph_publish");
		const auto runtime = Make(store, language);
		MustRun(
			*runtime,
			language == Language::Luau ? std::string(LUAU_SETUP) + R"(
local carrier = Instance.new("Folder")
carrier.Name = "Carrier"
carrier.Parent = workspace
local g = NG.Graph.new(reg)
local a = g:AddNode("math.add", { a = 3, b = 4 }, Vector2.new(5, 6))
local copy = NG.Graph.load(reg, g:Save())
assert(#copy:GetNodes() == 1 and copy:GetNodes()[1].X == 5)
assert(not pcall(function() copy:Load("nonsense") end))
assert(#copy:GetNodes() == 1)
g:PublishTo(carrier)
local follower = NG.Graph.subscribe(reg, carrier)
assert(#follower:GetNodes() == 1)
local canvas = Instance.new("NodeCanvas")
local view = NG.View.new(follower)
view.Parent = canvas
local b = g:AddNode("math.add")
g:Link(a, "sum", b, "a")
g:SetCollapsed(b, true)
task.defer(function()
	task.wait()
	assert(#follower:GetNodes() == 2 and #follower:GetLinks() == 1, "followed")
	assert(follower:GetNodes()[2].Collapsed)
	local runner = NG.Runner.new(follower)
	runner:Run()
	assert(runner:Output(b, "sum") == 7)
	g:Unlink(a, "sum", b, "a")
	task.wait()
	task.wait()
	-- The canvas the follower drew must not write the old wire back.
	assert(#follower:GetLinks() == 0, "unlinked")
	carrier:SetAttribute("done", true)
end)
)"
									   : std::string(JS_SETUP) + R"(
const carrier = Instance.new("Folder");
carrier.Name = "Carrier";
carrier.Parent = workspace;
const g = new NG.Graph(reg);
const a = g.AddNode("math.add", { a: 3, b: 4 });
g.PublishTo(carrier);
const follower = NG.Graph.subscribe(reg, carrier);
const b = g.AddNode("math.add");
g.Link(a, "sum", b, "a");
task.spawn(async () => {
	await task.wait(0);
	await task.wait(0);
	const runner = new NG.Runner(follower);
	runner.Run();
	if (runner.Output(b, "sum") !== 7) throw new Error("followed");
	carrier.SetAttribute("done", true);
});
)"
		);
		for (int beat = 0; beat < 6; ++beat) {
			Beat(store, *runtime);
		}
		INFO(runtime->LastError());
		const auto carrier = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Carrier");
		engine::ecs::AttributeValue done;
		CHECK(engine::ecs::GetAttribute(store, carrier, engine::core::Name("done"), done));
	}
}

TEST_CASE("an image graph is edited as a node graph and committed", "[scripthost][nodegraph]") {
	const std::string document =
		R"({"version": 2, "parameters": [], "bindings": [], "nodes": [)"
		R"({"id": "base", "kind": "image.solid", "inputs": [], "position": [0, 0], "properties": {)"
		R"("width": 4, "height": 4, "colour": [255, 0, 0, 255]}}],)"
		R"("outputs": [{"name": "albedo", "node": "base", "space": "srgb"}]})";
	engine::scene::RegisterSceneClasses();
	Store store("nodegraph_image");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, "local DOCUMENT = [==[" + document + R"(]==]
local image = Instance.new("ImageGraph")
image.Parent = workspace
image.InstanceKey = "skin"
assert(not pcall(function() NodeGraph.Graph.fromImageGraph(image) end), "no document")
image:SetGraphDocument(DOCUMENT)
local g = NodeGraph.Graph.fromImageGraph(image)
assert(#g:GetNodes() == 1)
g:SetParam("base", "colour", { X = 0, Y = 1, Z = 0, W = 1 })
g:Commit()
local pixels = image:ReadImage("albedo")
assert(buffer.readu8(pixels, 0) == 0 and buffer.readu8(pixels, 1) == 255, "committed colour")
g:RemoveNode("base")
assert(not pcall(function() g:Commit() end), "an output lost its node")
assert(buffer.readu8(image:ReadImage("albedo"), 1) == 255)
assert(not pcall(function() NodeGraph.Graph.fromProcedural() end))
)");
}

TEST_CASE("the built-in geometry nodes build what math.mesh builds", "[scripthost][nodegraph]") {
	Store store("nodegraph_geometry");
	const auto runtime = Make(store, Language::Luau);
	engine::scene::RegisterSceneClasses();
	MustRun(*runtime, R"(
local NG = NodeGraph
local reg = NG.Registry.new()
reg:AddGeometryNodes()
local profile = {}
for i = 0, 6 do table.insert(profile, Vector3.new(0.5 + 0.3 * math.sin(i), i * 0.4, 0)) end
local g = NG.Graph.new(reg)
local lathe = g:AddNode("geometry.lathe", { sides = 12 })
local mirror = g:AddNode("geometry.mirror", { axis = "Y" })
local weld = g:AddNode("geometry.weld")
g:Link(lathe, "mesh", mirror, "mesh")
g:Link(mirror, "mesh", weld, "mesh")
local runner = NG.Runner.new(g, "Tick")
runner:Run({ [lathe] = { profile = profile } })
local built = Instance.new("EditableMesh")
assert(built:SetGeometryFromMesh(runner:Output(weld, "mesh")), "graph mesh applies")
local direct = Instance.new("EditableMesh")
direct:SetGeometryFromMesh(math.mesh.weld(math.mesh.mirror(math.mesh.lathe(profile, 12), "Y"), 1e-4))
assert(built.VertexCount == direct.VertexCount and built.TriangleCount == direct.TriangleCount,
	`graph {built.VertexCount}/{built.TriangleCount} direct {direct.VertexCount}/{direct.TriangleCount}`)
assert(built.VertexCount > 0)
)");
}

TEST_CASE(
	"a script builds exports imports steps and reads an image graph", "[scripthost][nodegraph][imagegraph]"
) {
	engine::scene::RegisterSceneClasses();
	Store store("nodegraph_image_build");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, R"(
local NG = NodeGraph
-- Catalogue: every kind, with its properties.
local kinds = NG.ImageKinds()
assert(#kinds == 27, `kinds {#kinds}`)
local blur
for _, kind in kinds do
	if kind.Id == "image.blur" then blur = kind end
end
assert(blur and blur.Inputs[1].Name == "Image" and blur.Properties[1].Key == "radius", "blur described")

-- Build from nothing: noise -> blur -> invert, plus a solid on its own.
local g = NG.Graph.newImage()
assert(#g:GetOutputs() == 0)
local noise = g:AddNode("image.noise", { width = 8, height = 8, seed = 3 })
local blurred = g:AddNode("image.blur", { radius = 1 })
local inverted = g:AddNode("image.invert")
local solid = g:AddNode("image.solid", { width = 4, height = 4 })
g:Link(noise, "Image", blurred, "Image")
g:Link(blurred, "Image", inverted, "Image")
assert(not pcall(function() g:ToImageDocument() end), "no outputs yet")
g:SetOutput("albedo", inverted)
g:SetOutput("mask", solid, { Space = "linear" })
assert(#g:GetOutputs() == 2 and g:GetOutputs()[2].Space == "linear")

-- Named inputs and bindings; refusals leave the graph as it was.
g:Bind(blurred, "radius", "softness")
assert(g:GetParameters()[1].Name == "softness" and g:GetParameters()[1].Default == 1, "input made from the property")
g:SetParameter("softness", 2)
g:SetParameter("tint", Color3.new(1, 0, 0))
g:Bind(solid, "colour", "tint")
assert(#g:GetBindings() == 2)
assert(not pcall(function() g:SetParameter("tint", 5) end), "bound colour cannot become a number")
assert(not pcall(function() g:Bind(solid, "nonsense", "x") end), "unknown property")
assert(not pcall(function() g:Bind(solid, "width", "tint") end), "type mismatch")
assert(not pcall(function() g:SetOutput("bad name!", solid) end), "output token")
assert(not pcall(function() g:SetOutput("x", "absent") end), "output node")
assert(not pcall(function() g:SetPrecision("huge") end), "precision")
assert(#g:GetBindings() == 2 and #g:GetOutputs() == 2 and #g:GetParameters() == 2, "refusals changed nothing")
g:SetPrecision("wide")
assert(g:GetPrecision() == "wide")
g:SetPrecision("byte")
assert(not pcall(function() g:Commit() end), "a new graph commits with CommitTo")

-- Export, import, and the import evaluates the same.
local document = g:ToImageDocument()
local imported = NG.Graph.fromImageDocument(document)
assert(imported:ToImageDocument() == document, "import then export is stable")
local pixels, width, height = g:ReadImage("albedo")
assert(width == 8 and height == 8 and buffer.len(pixels) == 256)
local again = imported:ReadImage("albedo")
assert(buffer.tostring(again) == buffer.tostring(pixels), "imported graph gives the same bytes")
local red = g:ReadImage("mask")
assert(buffer.readu8(red, 0) == 255 and buffer.readu8(red, 1) == 0, "bound colour reaches the solid")

-- Step one node at a time and watch progress.
local run = g:BeginImage("albedo")
local progress = run:Progress()
assert(progress.Total == 3 and progress.Done == 0 and progress.Next == noise, "nothing ran yet")
progress = run:Step(1)
assert(progress.Done == 1 and progress.Next == blurred and not progress.Finished)
local noisePixels, noiseWidth = run:ReadNode(noise)
assert(noiseWidth == 8 and buffer.len(noisePixels) == 256)
assert(not pcall(function() run:ReadNode(inverted) end), "not run yet")
assert(not pcall(function() run:Result() end), "not finished")
progress = run:Finish()
assert(progress.Finished and progress.Done == 3 and progress.Next == nil)
assert(progress.Nodes[2].Kind == "image.blur" and progress.Nodes[2].Done)
assert(buffer.tostring((run:Result())) == buffer.tostring(pixels), "stepped run matches a whole run")
local blurPixels = g:ReadNode(blurred)
assert(buffer.tostring(blurPixels) == buffer.tostring((run:ReadNode(blurred))), "node read matches the run")

-- ClearCache drops the runs and their images.
g:ClearCache()
assert(not pcall(function() run:Progress() end), "run is gone")

-- Commit into an instance; the instance reads back what the graph read.
local image = Instance.new("ImageGraph")
image.InstanceKey = "built"
image.Parent = workspace
g:CommitTo(image)
assert(buffer.tostring(image:ReadImage("albedo")) == buffer.tostring(pixels), "committed graph draws the same")
image:SetInput("tint", Color3.new(0, 0, 1))
assert(buffer.readu8(image:ReadImage("mask"), 2) == 255, "instance input reaches the bound solid")
image:ClearCache()

-- A second instance reads the first one's output as a source.
local chained = NG.Graph.newImage()
local source = chained:AddNode("image.source", { path = "imagegraph-instance://built#albedo" })
local flipped = chained:AddNode("image.flip", { horizontal = true })
chained:Link(source, "Image", flipped, "Image")
chained:SetOutput("image", flipped)
local reader = Instance.new("ImageGraph")
reader.InstanceKey = "reader"
reader.Parent = workspace
chained:CommitTo(reader)
local flippedPixels = reader:ReadImage("image")
assert(flippedPixels and buffer.len(flippedPixels) == 256, "chained instance reads the first graph")
assert(buffer.readu8(flippedPixels, 0) == buffer.readu8(pixels, 7 * 4), "and flips it")
-- The graph also reads the chain from a script run.
assert(buffer.tostring((chained:ReadImage("image"))) == buffer.tostring(flippedPixels))
)");
	{
		// ClearCache bumps the counter hosts compare.
		engine::ecs::Entity built{};
		store.Each<const engine::scene::ImageGraph>([&](engine::ecs::Entity entity,
														const engine::scene::ImageGraph &graph) {
			if (graph.InstanceKey.Text() == "built") built = entity;
		});
		REQUIRE(built);
		CHECK(store.Get<engine::scene::ImageGraph>(built)->CacheGeneration == 1);
	}
}

TEST_CASE(
	"a script projects a decal onto a mesh and draws it into an editable image",
	"[scripthost][nodegraph][imagegraph]"
) {
	engine::scene::RegisterSceneClasses();
	Store store("nodegraph_projection");
	const auto runtime = Make(store, Language::Luau);
	MustRun(*runtime, R"(
-- A two unit panel facing +Z whose UVs cover the whole picture.
local mesh = Instance.new("EditableMesh")
mesh.Parent = workspace
local corners = { { -1, 1, 0, 0 }, { -1, -1, 0, 1 }, { 1, -1, 1, 1 }, { 1, 1, 1, 0 } }
local ids = {}
for index, corner in corners do
	ids[index] = mesh:AddVertex(Vector3.new(corner[1], corner[2], 0))
	mesh:SetVertexNormal(ids[index], Vector3.new(0, 0, 1))
	mesh:SetVertexUV(ids[index], Vector2.new(corner[3], corner[4]))
end
mesh:AddTriangle(ids[1], ids[2], ids[3])
mesh:AddTriangle(ids[1], ids[3], ids[4])

-- The decal: white, one unit wide, laid on the middle of the panel.
local graph = NodeGraph.Graph.newImage()
graph:SetPrecision("wide")
local position = graph:AddNode("image.mesh_map", {
	mesh = mesh.ContentId, map = "position", width = 64, height = 64, minimum = -2, maximum = 2,
})
local normal = graph:AddNode("image.mesh_map", { mesh = mesh.ContentId, map = "normal", width = 64, height = 64 })
local base = graph:AddNode("image.solid", { width = 64, height = 64, colour = { X = 1, Y = 0, Z = 0, W = 1 } })
local decal = graph:AddNode("image.solid", { width = 16, height = 16 })
local laid = graph:AddNode("image.project", {
	shape = "planar", minimum = -2, maximum = 2, size_x = 1, size_y = 1, facing = 0.3,
})
graph:Link(decal, "Image", laid, "Image")
graph:Link(position, "Image", laid, "Position")
graph:Link(normal, "Image", laid, "Normal")
local painted = graph:AddNode("image.blend")
graph:Link(base, "Image", painted, "Background")
graph:Link(laid, "Image", painted, "Foreground")
graph:SetOutput("ColorMap", painted)

local pixels, width, height = graph:ReadImage("ColorMap")
local image = Instance.new("EditableImage")
image.Parent = workspace
assert(image:Resize(width, height) and image:FromBuffer(pixels), "the picture is accepted")
local material = Instance.new("Material")
material.ColorMap = image.ContentId
material.Parent = workspace
assert(string.find(material.ColorMap, "editable-image://", 1, true) == 1, material.ColorMap)

local back = image:ToBuffer()
local function green(x: number, y: number): number
	return buffer.readu8(back, (y * width + x) * 4 + 1)
end
assert(green(32, 32) == 255 and green(18, 32) == 255 and green(32, 45) == 255, "the decal covers the middle")
assert(green(12, 32) == 0 and green(32, 52) == 0 and green(1, 1) == 0, "and stops at its edge")

-- The same document runs on the GPU when an ImageGraph holds it.
local live = Instance.new("ImageGraph")
live.InstanceKey = "decal"
live.Parent = workspace
graph:CommitTo(live)
assert(buffer.tostring(live:ReadImage("ColorMap")) == buffer.tostring(pixels))
)");
}

TEST_CASE("JavaScript builds and steps an image graph like Luau", "[scripthost][nodegraph][imagegraph]") {
	engine::scene::RegisterSceneClasses();
	Store store("nodegraph_image_js");
	const auto runtime = Make(store, Language::JavaScript);
	MustRun(*runtime, R"(
const g = NodeGraph.Graph.newImage();
const noise = g.AddNode("image.noise", { width: 4, height: 4 });
const invert = g.AddNode("image.invert");
g.Link(noise, "Image", invert, "Image");
g.SetOutput("image", invert);
g.Bind(noise, "seed", "seed");
if (NodeGraph.ImageKinds().length !== 27) throw new Error("kinds");
const run = g.BeginImage("image");
let progress = run.Step(1);
if (progress.Done !== 1 || progress.Finished) throw new Error("one step");
progress = run.Finish();
if (!progress.Finished) throw new Error("finished");
const result = run.Result();
if (result.Width !== 4 || result.Height !== 4) throw new Error("result size");
const node = g.ReadNode(noise);
if (node.Width !== 4) throw new Error("node size");
const copy = NodeGraph.Graph.fromImageDocument(g.ToImageDocument());
if (copy.GetBindings().length !== 1 || copy.GetParameters()[0].Name !== "seed") throw new Error("import keeps bindings");
g.ClearCache();
let gone = false;
try { run.Progress(); } catch (error) { gone = true; }
if (!gone) throw new Error("ClearCache drops runs");
)");
}

TEST_CASE("a graph of graphs is counted and not only measured deep", "[scripthost][nodegraph][imagegraph]") {
	engine::scene::RegisterSceneClasses();
	Store store("nodegraph_image_nested");
	const auto runtime = Make(store, Language::Luau);
	// Every level reads the next one four times over, so each multiplies the work.
	MustRun(*runtime, R"(
local NG = NodeGraph
local function level(key, below)
	local g = NG.Graph.newImage()
	local out
	if below then
		out = g:AddNode("image.source", { path = `imagegraph-instance://{below}#out` })
		for _ = 2, 4 do
			local again = g:AddNode("image.source", { path = `imagegraph-instance://{below}#out` })
			local blend = g:AddNode("image.blend")
			local ports = {}
			for _, kind in NG.ImageKinds() do
				if kind.Id == "image.blend" then ports = kind.Inputs end
			end
			g:Link(out, "Image", blend, ports[1].Name)
			g:Link(again, "Image", blend, ports[2].Name)
			out = blend
		end
	else
		out = g:AddNode("image.solid", { width = 2, height = 2 })
	end
	g:SetOutput("out", out)
	local image = Instance.new("ImageGraph")
	image.InstanceKey = key
	image:SetGraphDocument(g:ToImageDocument())
	image.Parent = workspace
	return image
end
level("a")
level("b", "a")
level("c", "b")
local three = level("d", "c")
local four = level("e", "d")
assert(buffer.len(three:ReadImage("out")) == 16, "84 graphs")
assert(four:ReadImage("out") == nil, "340 graphs")
)");
}
