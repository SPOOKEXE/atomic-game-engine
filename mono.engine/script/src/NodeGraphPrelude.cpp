// The `NodeGraph` objects scripts use, built over `NodeGraphService` handles.
//
// One source per language, run once per VM with the service as its argument.
// They hold no state the service does not: a script object is a handle plus
// the signal tables for its hooks, so both languages answer every question
// through the same neutral rows.

#include <engine/script/NodeGraphService.hpp>

namespace engine::script {

	std::string_view NodeGraphLuauPrelude() {
		return R"luau(
local Service = ...

local function makeSignal(runner, name)
	local handlers = {}
	local armed = false
	local function dispatch(info)
		for _, handler in table.clone(handlers) do
			handler(info)
		end
	end
	local signal = {}
	function signal:Connect(handler)
		if type(handler) ~= "function" then
			error("Connect expects a function", 2)
		end
		if not armed then
			Service:SetHook(runner._handle, name, dispatch)
			armed = true
		end
		table.insert(handlers, handler)
		local connection = { Connected = true }
		function connection:Disconnect()
			if not connection.Connected then
				return
			end
			connection.Connected = false
			local at = table.find(handlers, handler)
			if at then
				table.remove(handlers, at)
			end
			if #handlers == 0 and armed then
				Service:SetHook(runner._handle, name, nil)
				armed = false
			end
		end
		return connection
	end
	return table.freeze(signal)
end

local Registry = {}
Registry.__index = Registry

function Registry.new()
	return setmetatable({ _handle = Service:CreateRegistry() }, Registry)
end

function Registry:DefineType(id, spec)
	Service:DefineType(self._handle, id, spec)
end

function Registry:DefineNode(spec)
	local copy = table.clone(spec)
	local evaluate = copy.Evaluate
	copy.Evaluate = nil
	Service:DefineNode(self._handle, copy, evaluate)
end

function Registry:Destroy()
	Service:Destroy(self._handle)
end

-- The built-in geometry nodes, over GeometryService: `geometry.tube`, `lathe`,
-- `cap`, `stitch`, `merge`, `subdivide`, `mirror` and `weld`. Points and
-- meshes travel as tables (a point list is { Vector3 }, a mesh is what
-- GeometryService returns), so a graph builds a mesh a node at a time and
-- `GeometryService:ApplyTo` draws the result.
function Registry:AddGeometryNodes()
	local function mesh(name)
		return { Name = name, Type = "table" }
	end
	local nodes = {
		{ "tube", { mesh("path"), { Name = "radius", Type = "number", Default = 0.5 }, { Name = "sides", Type = "number", Default = 16 }, { Name = "closed", Type = "bool", Default = false } },
			function(i) return GeometryService:Tube(i.path, i.radius, i.sides, i.closed) end },
		{ "lathe", { mesh("profile"), { Name = "sides", Type = "number", Default = 16 } },
			function(i) return GeometryService:Lathe(i.profile, i.sides) end },
		{ "cap", { mesh("loop"), { Name = "dome", Type = "number", Default = 0 } },
			function(i) return GeometryService:Cap(i.loop, i.dome) end },
		{ "stitch", { mesh("a"), mesh("b") }, function(i) return GeometryService:Stitch(i.a, i.b) end },
		{ "merge", { mesh("a"), mesh("b") }, function(i) return GeometryService:Merge(i.a, i.b) end },
		{ "subdivide", { mesh("mesh") }, function(i) return GeometryService:Subdivide(i.mesh) end },
		{ "mirror", { mesh("mesh"), { Name = "axis", Type = "string", Default = "X" } },
			function(i) return GeometryService:Mirror(i.mesh, i.axis) end },
		{ "weld", { mesh("mesh"), { Name = "tolerance", Type = "number", Default = 1e-4 } },
			function(i) return GeometryService:Weld(i.mesh, i.tolerance) end },
	}
	for _, node in nodes do
		local build = node[3]
		self:DefineNode({
			Id = "geometry." .. node[1],
			Inputs = node[2],
			Outputs = { mesh("mesh") },
			Evaluate = function(_, inputs) return { mesh = build(inputs) } end,
		})
	end
end

local Graph = {}
Graph.__index = Graph

local ATTRIBUTE = "NodeGraphDocument"

-- Writes the document to the instance it is published on, when it changed.
local function publish(graph)
	local target = graph._published
	if target ~= nil then
		local text = Service:Save(graph._handle)
		if text ~= graph._text then
			graph._text = text
			target:SetAttribute(ATTRIBUTE, text)
		end
	end
end

local function changed(graph)
	for view in graph._views do
		view:Refresh()
	end
	publish(graph)
end

local function wrap(handle, registry)
	return setmetatable({ _handle = handle, Registry = registry, _views = {} }, Graph)
end

local function opened(handles)
	return wrap(handles.Graph, setmetatable({ _handle = handles.Registry }, Registry))
end

function Graph.new(registry)
	return wrap(Service:CreateGraph(registry._handle), registry)
end

function Graph.load(registry, text)
	local graph = Graph.new(registry)
	graph:Load(text)
	return graph
end

-- The engine's own graphs. An image graph can be edited and committed; the
-- others are read-only.
function Graph.fromImageGraph(instance)
	local graph = opened(Service:OpenImageGraph(instance:GetGraphDocument()))
	graph._image = instance
	return graph
end

-- An empty image graph over the composer's node types. Give it outputs with
-- SetOutput, then CommitTo an ImageGraph or export it with ToImageDocument.
function Graph.newImage()
	return opened(Service:NewImageGraph())
end

-- Imports image graph JSON, such as a saved composer project or another
-- graph's ToImageDocument, with no instance behind it.
function Graph.fromImageDocument(document)
	return opened(Service:OpenImageGraph(document))
end

function Graph.fromProcedural()
	return opened(Service:OpenProcedural())
end

function Graph.hostNames()
	return Service:HostGraphNames()
end

function Graph.fromHost(name)
	return opened(Service:OpenHostGraph(name))
end

-- A graph that follows the document published on an instance, such as one a
-- server published and this client received.
function Graph.subscribe(registry, instance)
	local graph = Graph.new(registry)
	local function reload()
		local text = instance:GetAttribute(ATTRIBUTE)
		if text ~= nil then
			local ok, message = pcall(graph.Load, graph, text)
			if not ok then
				warn("NodeGraph: published graph refused: " .. tostring(message))
			end
		end
	end
	reload()
	graph._connection = instance:GetAttributeChangedSignal(ATTRIBUTE):Connect(reload)
	return graph
end

function Graph:PublishTo(instance)
	self._published = instance
	self._text = nil
	publish(self)
end

function Graph:Save()
	return Service:Save(self._handle)
end

function Graph:Load(text)
	Service:Load(self._handle, text)
	-- Views drop what they last drew, so a canvas does not write it back.
	for view in self._views do
		Service:ResetView(view._handle)
	end
	changed(self)
end

function Graph:Commit()
	if self._image == nil then
		error("Commit needs a graph opened from an ImageGraph; use CommitTo", 2)
	end
	self:CommitTo(self._image)
end

-- Exports the graph as image graph JSON: the composer's project format.
function Graph:ToImageDocument()
	for view in self._views do
		Service:SyncView(view._handle)
	end
	return Service:WriteImageGraph(self._handle)
end

-- Writes the graph into an ImageGraph, which then draws it live.
function Graph:CommitTo(instance)
	instance:SetGraphDocument(self:ToImageDocument())
end

-- Image outputs, named inputs, bindings and precision. Each refusal raises and
-- leaves the graph as it was.
function Graph:GetOutputs()
	return Service:ImageOutputs(self._handle)
end
function Graph:SetOutput(name, node, options)
	Service:SetImageOutput(self._handle, name, node, options)
end
function Graph:RemoveOutput(name)
	return Service:RemoveImageOutput(self._handle, name)
end
function Graph:GetParameters()
	return Service:ImageParameters(self._handle)
end
function Graph:SetParameter(name, default)
	Service:SetImageParameter(self._handle, name, default)
end
function Graph:RemoveParameter(name)
	return Service:RemoveImageParameter(self._handle, name)
end
function Graph:GetBindings()
	return Service:ImageBindings(self._handle)
end
function Graph:Bind(node, property, input)
	Service:BindImage(self._handle, node, property, input)
end
function Graph:Unbind(node, property)
	return Service:UnbindImage(self._handle, node, property)
end
function Graph:SetPrecision(precision)
	Service:SetImagePrecision(self._handle, precision)
end
function Graph:GetPrecision()
	return Service:ImagePrecision(self._handle)
end

local ImageRun = {}
ImageRun.__index = ImageRun

local function newRun(graph, target, node)
	local run = setmetatable({
		_handle = Service:BeginImageRun(graph._handle, target, node),
		Graph = graph,
	}, ImageRun)
	graph._runs = graph._runs or {}
	graph._runs[run] = true
	return run
end

local function sized(run, id, pixels)
	for _, node in Service:ImageRunProgress(run._handle).Nodes do
		if node.Id == id then
			return pixels, node.Width, node.Height
		end
	end
	return pixels, 0, 0
end

-- Starts a CPU evaluation of an output (nil picks the only one) that runs one
-- node per Step, so a script can spread it over frames and show progress.
function Graph:BeginImage(output)
	return newRun(self, output, false)
end

-- The same for one node's image.
function Graph:BeginImageNode(node)
	return newRun(self, node, true)
end

-- Runs up to count nodes (all when nil) and returns the progress:
-- { Done, Total, Finished, Next, Nodes = { { Id, Kind, Done, Milliseconds, Width, Height } } }.
function ImageRun:Step(count)
	return Service:StepImageRun(self._handle, count)
end

function ImageRun:Finish()
	return Service:StepImageRun(self._handle, nil)
end

function ImageRun:Progress()
	return Service:ImageRunProgress(self._handle)
end

-- A finished node's pixels as RGBA8, with its width and height.
function ImageRun:ReadNode(node)
	return sized(self, node, Service:ReadImageRun(self._handle, node))
end

-- The finished target's pixels in its output format, with width and height.
function ImageRun:Result()
	local progress = Service:ImageRunProgress(self._handle)
	local last = progress.Nodes[#progress.Nodes]
	return Service:ReadImageRun(self._handle, nil), last and last.Width or 0, last and last.Height or 0
end

function ImageRun:Destroy()
	if self._handle ~= nil then
		Service:Destroy(self._handle)
		self._handle = nil
	end
	if self.Graph._runs then
		self.Graph._runs[self] = nil
	end
end

-- Evaluates an output now; returns pixels, width and height.
function Graph:ReadImage(output)
	local run = self:BeginImage(output)
	run:Finish()
	local pixels, width, height = run:Result()
	run:Destroy()
	return pixels, width, height
end

-- Evaluates one node now; returns its RGBA8 pixels, width and height.
function Graph:ReadNode(node)
	local run = self:BeginImageNode(node)
	run:Finish()
	local pixels, width, height = run:ReadNode(node)
	run:Destroy()
	return pixels, width, height
end

-- Drops every image run of this graph and the images they hold.
function Graph:ClearCache()
	for run in self._runs or {} do
		run:Destroy()
	end
	self._runs = {}
end

function Graph:AddNode(def, params, position, id)
	local x, y = nil, nil
	if position ~= nil then
		x, y = position.X, position.Y
	end
	local made = Service:AddNode(self._handle, def, params, x, y, id)
	changed(self)
	return made
end

function Graph:RemoveNode(node)
	local removed = Service:RemoveNode(self._handle, node)
	changed(self)
	return removed
end

function Graph:Link(from, fromPort, to, toPort)
	Service:Link(self._handle, from, fromPort, to, toPort)
	changed(self)
end

function Graph:Unlink(from, fromPort, to, toPort)
	local removed = Service:Unlink(self._handle, from, fromPort, to, toPort)
	changed(self)
	return removed
end

function Graph:SetParam(node, name, value)
	Service:SetParam(self._handle, node, name, value)
	changed(self)
end

function Graph:MoveNode(node, position)
	Service:MoveNode(self._handle, node, position.X, position.Y)
	changed(self)
end

function Graph:SetBypass(node, bypassed)
	Service:SetBypass(self._handle, node, bypassed)
	changed(self)
end

function Graph:SetCollapsed(node, collapsed)
	Service:SetCollapsed(self._handle, node, collapsed)
	changed(self)
end

function Graph:SetDisabled(node, disabled)
	Service:SetDisabled(self._handle, node, disabled)
	changed(self)
end

function Graph:GetNodes()
	return Service:GetNodes(self._handle)
end

function Graph:GetLinks()
	return Service:GetLinks(self._handle)
end

function Graph:Validate(domain)
	return Service:Validate(self._handle, domain)
end

function Graph:Destroy()
	self:ClearCache()
	if self._connection ~= nil then
		self._connection:Disconnect()
		self._connection = nil
	end
	self._published = nil
	Service:Destroy(self._handle)
end

local HOOKS = { "PreRun", "PostRun", "PreNode", "PostNode", "PreCompute", "PostCompute" }

local Runner = {}
Runner.__index = Runner

function Runner.new(graph, domain)
	local runner = setmetatable({
		_handle = Service:CreateRunner(graph._handle, domain),
		Graph = graph,
		Domain = domain or "Tool",
	}, Runner)
	for _, name in HOOKS do
		runner[name] = makeSignal(runner, name)
	end
	return runner
end

function Runner:Run(inputs)
	local graph = self.Graph
	for view in graph._views do
		Service:SyncView(view._handle)
	end
	local report = Service:Run(self._handle, inputs)
	for view in graph._views do
		Service:SetViewRun(view._handle, self._handle)
		view:Refresh()
	end
	publish(graph)
	return report
end

-- Runs until no node waits on async work, yielding a tick between passes.
-- Impure nodes run again on each pass.
function Runner:RunAsync(inputs)
	if self.Domain == "Tick" then
		error("RunAsync is for Frame and Tool graphs", 2)
	end
	local report = self:Run(inputs)
	while not report.Complete do
		task.wait()
		report = self:Run(inputs)
	end
	return report
end

function Runner:Output(node, port)
	return Service:Output(self._handle, node, port)
end

function Runner:Destroy()
	Service:Destroy(self._handle)
end

local View = {}

-- The insert menu a canvas asks for: a search box over the node types that
-- fit, at the pointer. Choosing one adds it where the canvas asked and wires a
-- dropped wire to it. Built from ordinary gui instances on the canvas's screen.
local MENU_WIDTH = 220
local MENU_ROW = 22
local MENU_ROWS = 12

local function closeMenu(view)
	local open = rawget(view, "_menu")
	if open ~= nil then
		rawset(view, "_menu", nil)
		open:Destroy()
	end
end

local function openMenu(view, canvas, x, y, screenX, screenY, port)
	closeMenu(view)
	local screen = canvas:FindFirstAncestorWhichIsA("LayerCollector")
	if screen == nil then
		return
	end
	local frame = Instance.new("Frame")
	frame.Name = "NodeGraphInsert"
	frame.Position = UDim2.fromOffset(screenX, screenY)
	frame.BackgroundColor3 = Color3.new(0.04, 0.04, 0.04)
	frame.BorderColor3 = Color3.new(0.3, 0.3, 0.3)
	frame.ZIndex = 1000
	local box = Instance.new("TextBox")
	box.Name = "Search"
	box.Size = UDim2.fromOffset(MENU_WIDTH, MENU_ROW + 2)
	box.BackgroundColor3 = Color3.new(0.1, 0.1, 0.1)
	box.BorderSizePixel = 0
	box.TextColor3 = Color3.new(1, 1, 1)
	box.PlaceholderText = "Add node"
	box.PlaceholderColor3 = Color3.new(0.5, 0.5, 0.5)
	box.Text = ""
	box.TextXAlignment = Enum.TextXAlignment.Left
	box.ClearTextOnFocus = false
	box.ZIndex = 1001
	box.Parent = frame
	local rows = {}
	local chosen = false
	local function choose(def)
		if chosen then
			return
		end
		chosen = true
		closeMenu(view)
		local graph = view.Graph
		local made = graph:AddNode(def, nil, Vector2.new(x, y))
		if port ~= nil and Service:LinkInserted(view._handle, made, port) then
			changed(graph)
		end
	end
	local function fill()
		for _, row in rows do
			row:Destroy()
		end
		table.clear(rows)
		for index, match in Service:InsertMatches(view._handle, box.Text, port) do
			if index > MENU_ROWS then
				break
			end
			local row = Instance.new("TextButton")
			row.Name = match.Id
			row.Position = UDim2.fromOffset(0, MENU_ROW + 2 + (index - 1) * MENU_ROW)
			row.Size = UDim2.fromOffset(MENU_WIDTH, MENU_ROW)
			row.BackgroundColor3 = if index == 1 then Color3.new(0.16, 0.16, 0.16) else Color3.new(0.04, 0.04, 0.04)
			row.BorderSizePixel = 0
			row.TextColor3 = Color3.new(1, 1, 1)
			row.TextXAlignment = Enum.TextXAlignment.Left
			row.Text = "  " .. match.Label
			row.ZIndex = 1001
			-- On the press: the release would come after the search box lost
			-- the keyboard and closed the menu.
			row.InputBegan:Connect(function()
				choose(match.Id)
			end)
			row.Parent = frame
			table.insert(rows, row)
		end
		frame.Size = UDim2.fromOffset(MENU_WIDTH, MENU_ROW + 2 + #rows * MENU_ROW)
	end
	box:GetPropertyChangedSignal("Text"):Connect(fill)
	box.FocusLost:Connect(function(enterPressed)
		if enterPressed then
			local first = Service:InsertMatches(view._handle, box.Text, port)[1]
			if first ~= nil then
				choose(first.Id)
				return
			end
		end
		task.defer(function()
			if not chosen and rawget(view, "_menu") == frame then
				closeMenu(view)
			end
		end)
	end)
	fill()
	frame.Parent = screen
	rawset(view, "_menu", frame)
	box:VirtualFocus()
end

-- Listens to the canvas the view last drew on for insert requests.
local function watch(view, canvas)
	if rawget(view, "_watched") == canvas then
		return
	end
	local held = rawget(view, "_watch")
	if held ~= nil then
		held:Disconnect()
	end
	rawset(view, "_watch", nil)
	rawset(view, "_watched", canvas)
	-- Only a client hears pointer input, so only a client listens.
	if canvas ~= nil and game:GetService("RunService"):IsClient() then
		rawset(view, "_watch", canvas.InsertRequested:Connect(function(x, y, screenX, screenY, port)
			openMenu(view, canvas, x, y, screenX, screenY, port)
		end))
	end
end

local function viewIndex(view, key)
	if key == "Parent" then
		return rawget(view, "_parent")
	elseif key == "Paint" then
		return rawget(view, "_paint")
	elseif key == "Canvas" then
		-- The canvas last drawn on: a client's own copy of the one it named.
		return rawget(view, "_watched")
	end
	return View[key]
end

local function viewNewIndex(view, key, value)
	if key == "Parent" then
		rawset(view, "_parent", value)
		view:Refresh()
	elseif key == "Paint" then
		rawset(view, "_paint", value)
		view:Refresh()
	elseif key == "Size" then
		rawset(view, "_size", value)
	else
		error("NodeGraph.View has no settable member " .. tostring(key), 2)
	end
end

function View.new(graph, options)
	local view = setmetatable({ _handle = Service:CreateView(graph._handle, options), Graph = graph }, {
		__index = viewIndex,
		__newindex = viewNewIndex,
	})
	graph._views[view] = true
	return view
end

function View:SetTheme(options)
	Service:SetViewTheme(self._handle, options)
	self:Refresh()
end

function View:GetDrawCommands(size)
	local area = size or rawget(self, "_size") or Vector2.new(800, 600)
	return Service:GetDrawCommands(self._handle, area.X, area.Y)
end

function View:Refresh()
	local paint = rawget(self, "_paint")
	if paint ~= nil then
		paint(self:GetDrawCommands(), self.Graph)
		return
	end
	local parent = rawget(self, "_parent")
	if parent ~= nil then
		local drawn = Service:RenderView(self._handle, parent)
		if drawn ~= nil then
			watch(self, drawn)
		end
	end
end

function View:Destroy()
	closeMenu(self)
	watch(self, nil)
	self.Graph._views[self] = nil
	Service:Destroy(self._handle)
end

return table.freeze({
	Registry = table.freeze(Registry),
	Graph = table.freeze(Graph),
	Runner = table.freeze(Runner),
	View = table.freeze(View),
	Themes = Service:ThemeNames(),
	Domains = Service:Domains(),
	-- Every image node kind with its inputs and properties.
	ImageKinds = function()
		return Service:ImageKinds()
	end,
})
)luau";
	}

	std::string_view NodeGraphJavaScriptPrelude() {
		return R"js(
(function (Service) {
	"use strict";

	function makeSignal(runner, name) {
		const handlers = [];
		let armed = false;
		const dispatch = (info) => {
			for (const handler of handlers.slice()) handler(info);
		};
		return Object.freeze({
			Connect(handler) {
				if (typeof handler !== "function") throw new TypeError("Connect expects a function");
				if (!armed) {
					Service.SetHook(runner._handle, name, dispatch);
					armed = true;
				}
				handlers.push(handler);
				const connection = {
					Connected: true,
					Disconnect() {
						if (!connection.Connected) return;
						connection.Connected = false;
						const at = handlers.indexOf(handler);
						if (at >= 0) handlers.splice(at, 1);
						if (handlers.length === 0 && armed) {
							Service.SetHook(runner._handle, name, undefined);
							armed = false;
						}
					},
				};
				return connection;
			},
		});
	}

	const ATTRIBUTE = "NodeGraphDocument";

	class Registry {
		constructor(handle) {
			this._handle = handle === undefined ? Service.CreateRegistry() : handle;
		}
		DefineType(id, spec) {
			Service.DefineType(this._handle, id, spec);
		}
		DefineNode(spec) {
			const copy = Object.assign({}, spec);
			const evaluate = copy.Evaluate;
			delete copy.Evaluate;
			Service.DefineNode(this._handle, copy, evaluate);
		}
		Destroy() {
			Service.Destroy(this._handle);
		}
		// The built-in geometry nodes, as the Luau prelude describes.
		AddGeometryNodes() {
			const mesh = (name) => ({ Name: name, Type: "table" });
			const nodes = [
				["tube", [mesh("path"), { Name: "radius", Type: "number", Default: 0.5 }, { Name: "sides", Type: "number", Default: 16 }, { Name: "closed", Type: "bool", Default: false }],
					(i) => GeometryService.Tube(i.path, i.radius, i.sides, i.closed)],
				["lathe", [mesh("profile"), { Name: "sides", Type: "number", Default: 16 }], (i) => GeometryService.Lathe(i.profile, i.sides)],
				["cap", [mesh("loop"), { Name: "dome", Type: "number", Default: 0 }], (i) => GeometryService.Cap(i.loop, i.dome)],
				["stitch", [mesh("a"), mesh("b")], (i) => GeometryService.Stitch(i.a, i.b)],
				["merge", [mesh("a"), mesh("b")], (i) => GeometryService.Merge(i.a, i.b)],
				["subdivide", [mesh("mesh")], (i) => GeometryService.Subdivide(i.mesh)],
				["mirror", [mesh("mesh"), { Name: "axis", Type: "string", Default: "X" }], (i) => GeometryService.Mirror(i.mesh, i.axis)],
				["weld", [mesh("mesh"), { Name: "tolerance", Type: "number", Default: 1e-4 }], (i) => GeometryService.Weld(i.mesh, i.tolerance)],
			];
			for (const [name, inputs, build] of nodes) {
				this.DefineNode({ Id: "geometry." + name, Inputs: inputs, Outputs: [mesh("mesh")], Evaluate: (ctx, i) => ({ mesh: build(i) }) });
			}
		}
	}

	class Graph {
		constructor(registry, handle) {
			this._handle = handle === undefined ? Service.CreateGraph(registry._handle) : handle;
			this.Registry = registry;
			this._views = new Set();
		}
		static _opened(handles) {
			return new Graph(new Registry(handles.Registry), handles.Graph);
		}
		static load(registry, text) {
			const graph = new Graph(registry);
			graph.Load(text);
			return graph;
		}
		// The engine's own graphs. An image graph can be edited and committed;
		// the others are read-only.
		static fromImageGraph(instance) {
			const graph = Graph._opened(Service.OpenImageGraph(instance.GetGraphDocument()));
			graph._image = instance;
			return graph;
		}
		// An empty image graph over the composer's node types.
		static newImage() {
			return Graph._opened(Service.NewImageGraph());
		}
		// Imports image graph JSON with no instance behind it.
		static fromImageDocument(document) {
			return Graph._opened(Service.OpenImageGraph(document));
		}
		static fromProcedural() {
			return Graph._opened(Service.OpenProcedural());
		}
		static hostNames() {
			return Service.HostGraphNames();
		}
		static fromHost(name) {
			return Graph._opened(Service.OpenHostGraph(name));
		}
		// A graph that follows the document published on an instance, such as
		// one a server published and this client received.
		static subscribe(registry, instance) {
			const graph = new Graph(registry);
			const reload = () => {
				const text = instance.GetAttribute(ATTRIBUTE);
				if (text === undefined || text === null) return;
				try {
					graph.Load(text);
				} catch (error) {
					console.warn("NodeGraph: published graph refused: " + error);
				}
			};
			reload();
			graph._connection = instance.GetAttributeChangedSignal(ATTRIBUTE).Connect(reload);
			return graph;
		}
		// Writes the document to the instance it is published on, when it changed.
		_publish() {
			if (!this._published) return;
			const text = Service.Save(this._handle);
			if (text !== this._text) {
				this._text = text;
				this._published.SetAttribute(ATTRIBUTE, text);
			}
		}
		_changed() {
			for (const view of this._views) view.Refresh();
			this._publish();
		}
		PublishTo(instance) {
			this._published = instance;
			this._text = undefined;
			this._publish();
		}
		Save() {
			return Service.Save(this._handle);
		}
		Load(text) {
			Service.Load(this._handle, text);
			// Views drop what they last drew, so a canvas does not write it back.
			for (const view of this._views) Service.ResetView(view._handle);
			this._changed();
		}
		Commit() {
			if (!this._image) throw new Error("Commit needs a graph opened from an ImageGraph; use CommitTo");
			this.CommitTo(this._image);
		}
		// Exports the graph as image graph JSON: the composer's project format.
		ToImageDocument() {
			for (const view of this._views) Service.SyncView(view._handle);
			return Service.WriteImageGraph(this._handle);
		}
		CommitTo(instance) {
			instance.SetGraphDocument(this.ToImageDocument());
		}
		GetOutputs() {
			return Service.ImageOutputs(this._handle);
		}
		SetOutput(name, node, options) {
			Service.SetImageOutput(this._handle, name, node, options);
		}
		RemoveOutput(name) {
			return Service.RemoveImageOutput(this._handle, name);
		}
		GetParameters() {
			return Service.ImageParameters(this._handle);
		}
		SetParameter(name, value) {
			Service.SetImageParameter(this._handle, name, value);
		}
		RemoveParameter(name) {
			return Service.RemoveImageParameter(this._handle, name);
		}
		GetBindings() {
			return Service.ImageBindings(this._handle);
		}
		Bind(node, property, input) {
			Service.BindImage(this._handle, node, property, input);
		}
		Unbind(node, property) {
			return Service.UnbindImage(this._handle, node, property);
		}
		SetPrecision(precision) {
			Service.SetImagePrecision(this._handle, precision);
		}
		GetPrecision() {
			return Service.ImagePrecision(this._handle);
		}
		BeginImage(output) {
			return new ImageRun(this, output, false);
		}
		BeginImageNode(node) {
			return new ImageRun(this, node, true);
		}
		ReadImage(output) {
			const run = this.BeginImage(output);
			run.Finish();
			const result = run.Result();
			run.Destroy();
			return result;
		}
		ReadNode(node) {
			const run = this.BeginImageNode(node);
			run.Finish();
			const result = run.ReadNode(node);
			run.Destroy();
			return result;
		}
		// Drops every image run of this graph and the images they hold.
		ClearCache() {
			for (const run of Array.from(this._runs || [])) run.Destroy();
			this._runs = new Set();
		}
		SetCollapsed(node, collapsed) {
			Service.SetCollapsed(this._handle, node, collapsed);
			this._changed();
		}
		SetDisabled(node, disabled) {
			Service.SetDisabled(this._handle, node, disabled);
			this._changed();
		}
		AddNode(def, params, position, id) {
			const made = Service.AddNode(this._handle, def, params, position ? position.X : undefined, position ? position.Y : undefined, id);
			this._changed();
			return made;
		}
		RemoveNode(node) {
			const removed = Service.RemoveNode(this._handle, node);
			this._changed();
			return removed;
		}
		Link(from, fromPort, to, toPort) {
			Service.Link(this._handle, from, fromPort, to, toPort);
			this._changed();
		}
		Unlink(from, fromPort, to, toPort) {
			const removed = Service.Unlink(this._handle, from, fromPort, to, toPort);
			this._changed();
			return removed;
		}
		SetParam(node, name, value) {
			Service.SetParam(this._handle, node, name, value);
			this._changed();
		}
		MoveNode(node, position) {
			Service.MoveNode(this._handle, node, position.X, position.Y);
			this._changed();
		}
		SetBypass(node, bypassed) {
			Service.SetBypass(this._handle, node, bypassed);
			this._changed();
		}
		GetNodes() {
			return Service.GetNodes(this._handle);
		}
		GetLinks() {
			return Service.GetLinks(this._handle);
		}
		Validate(domain) {
			return Service.Validate(this._handle, domain);
		}
		Destroy() {
			this.ClearCache();
			if (this._connection) this._connection.Disconnect();
			this._connection = undefined;
			this._published = undefined;
			Service.Destroy(this._handle);
		}
	}

	// A CPU evaluation that runs one node per Step. ReadNode and Result return
	// { Pixels, Width, Height }.
	class ImageRun {
		constructor(graph, target, node) {
			this._handle = Service.BeginImageRun(graph._handle, target, node);
			this.Graph = graph;
			if (!graph._runs) graph._runs = new Set();
			graph._runs.add(this);
		}
		Step(count) {
			return Service.StepImageRun(this._handle, count);
		}
		Finish() {
			return Service.StepImageRun(this._handle, undefined);
		}
		Progress() {
			return Service.ImageRunProgress(this._handle);
		}
		_sized(id, pixels) {
			const nodes = Service.ImageRunProgress(this._handle).Nodes;
			const node = id === undefined ? nodes[nodes.length - 1] : nodes.find((item) => item.Id === id);
			return { Pixels: pixels, Width: node ? node.Width : 0, Height: node ? node.Height : 0 };
		}
		ReadNode(node) {
			return this._sized(node, Service.ReadImageRun(this._handle, node));
		}
		Result() {
			return this._sized(undefined, Service.ReadImageRun(this._handle, undefined));
		}
		Destroy() {
			if (this._handle !== undefined) Service.Destroy(this._handle);
			this._handle = undefined;
			if (this.Graph._runs) this.Graph._runs.delete(this);
		}
	}

	const HOOKS = ["PreRun", "PostRun", "PreNode", "PostNode", "PreCompute", "PostCompute"];

	class Runner {
		constructor(graph, domain) {
			this._handle = Service.CreateRunner(graph._handle, domain);
			this.Graph = graph;
			this.Domain = domain === undefined ? "Tool" : domain;
			for (const name of HOOKS) this[name] = makeSignal(this, name);
		}
		Run(inputs) {
			for (const view of this.Graph._views) Service.SyncView(view._handle);
			const report = Service.Run(this._handle, inputs);
			for (const view of this.Graph._views) {
				Service.SetViewRun(view._handle, this._handle);
				view.Refresh();
			}
			this.Graph._publish();
			return report;
		}
		// Runs until no node waits on async work, a tick between passes. Impure
		// nodes run again on each pass.
		async RunAsync(inputs) {
			if (this.Domain === "Tick") throw new Error("RunAsync is for Frame and Tool graphs");
			let report = this.Run(inputs);
			while (!report.Complete) {
				await task.wait(0);
				report = this.Run(inputs);
			}
			return report;
		}
		Output(node, port) {
			return Service.Output(this._handle, node, port);
		}
		Destroy() {
			Service.Destroy(this._handle);
		}
	}

	// The insert menu a canvas asks for; the Luau half says how it behaves.
	const MENU_WIDTH = 220;
	const MENU_ROW = 22;
	const MENU_ROWS = 12;

	class View {
		constructor(graph, options) {
			this._handle = Service.CreateView(graph._handle, options);
			this.Graph = graph;
			this._parent = undefined;
			this._paint = undefined;
			this.Size = undefined;
			graph._views.add(this);
		}
		get Parent() {
			return this._parent;
		}
		set Parent(value) {
			this._parent = value;
			this.Refresh();
		}
		get Paint() {
			return this._paint;
		}
		// The canvas last drawn on: a client's own copy of the one it named.
		get Canvas() {
			return this._watched;
		}
		set Paint(value) {
			this._paint = value;
			this.Refresh();
		}
		SetTheme(options) {
			Service.SetViewTheme(this._handle, options);
			this.Refresh();
		}
		GetDrawCommands(size) {
			const area = size || this.Size || { X: 800, Y: 600 };
			return Service.GetDrawCommands(this._handle, area.X, area.Y);
		}
		Refresh() {
			if (this._paint) {
				this._paint(this.GetDrawCommands(), this.Graph);
				return;
			}
			if (this._parent) {
				const drawn = Service.RenderView(this._handle, this._parent);
				if (drawn) this._watch(drawn);
			}
		}
		_watch(canvas) {
			if (this._watched === canvas) return;
			if (this._watching) this._watching.Disconnect();
			this._watching = undefined;
			this._watched = canvas;
			// Only a client hears pointer input, so only a client listens.
			if (canvas && game.GetService("RunService").IsClient()) {
				this._watching = canvas.InsertRequested.Connect((x, y, screenX, screenY, port) =>
					this._openMenu(canvas, x, y, screenX, screenY, port)
				);
			}
		}
		_closeMenu() {
			const open = this._menu;
			this._menu = undefined;
			if (open) open.Destroy();
		}
		_openMenu(canvas, x, y, screenX, screenY, port) {
			this._closeMenu();
			const screen = canvas.FindFirstAncestorWhichIsA("LayerCollector");
			if (!screen) return;
			const frame = Instance.new("Frame");
			frame.Name = "NodeGraphInsert";
			frame.Position = UDim2.fromOffset(screenX, screenY);
			frame.BackgroundColor3 = Color3.new(0.04, 0.04, 0.04);
			frame.BorderColor3 = Color3.new(0.3, 0.3, 0.3);
			frame.ZIndex = 1000;
			const box = Instance.new("TextBox");
			box.Name = "Search";
			box.Size = UDim2.fromOffset(MENU_WIDTH, MENU_ROW + 2);
			box.BackgroundColor3 = Color3.new(0.1, 0.1, 0.1);
			box.BorderSizePixel = 0;
			box.TextColor3 = Color3.new(1, 1, 1);
			box.PlaceholderText = "Add node";
			box.PlaceholderColor3 = Color3.new(0.5, 0.5, 0.5);
			box.Text = "";
			box.TextXAlignment = Enum.TextXAlignment.Left;
			box.ClearTextOnFocus = false;
			box.ZIndex = 1001;
			box.Parent = frame;
			const rows = [];
			let chosen = false;
			const choose = (def) => {
				if (chosen) return;
				chosen = true;
				this._closeMenu();
				const graph = this.Graph;
				const made = graph.AddNode(def, undefined, Vector2.new(x, y));
				if (port && Service.LinkInserted(this._handle, made, port)) graph._changed();
			};
			const fill = () => {
				for (const row of rows) row.Destroy();
				rows.length = 0;
				const matches = Service.InsertMatches(this._handle, box.Text, port);
				matches.slice(0, MENU_ROWS).forEach((match, index) => {
					const row = Instance.new("TextButton");
					row.Name = match.Id;
					row.Position = UDim2.fromOffset(0, MENU_ROW + 2 + index * MENU_ROW);
					row.Size = UDim2.fromOffset(MENU_WIDTH, MENU_ROW);
					row.BackgroundColor3 = index === 0 ? Color3.new(0.16, 0.16, 0.16) : Color3.new(0.04, 0.04, 0.04);
					row.BorderSizePixel = 0;
					row.TextColor3 = Color3.new(1, 1, 1);
					row.TextXAlignment = Enum.TextXAlignment.Left;
					row.Text = "  " + match.Label;
					row.ZIndex = 1001;
					row.InputBegan.Connect(() => choose(match.Id));
					row.Parent = frame;
					rows.push(row);
				});
				frame.Size = UDim2.fromOffset(MENU_WIDTH, MENU_ROW + 2 + rows.length * MENU_ROW);
			};
			box.GetPropertyChangedSignal("Text").Connect(fill);
			box.FocusLost.Connect((enterPressed) => {
				if (enterPressed) {
					const first = Service.InsertMatches(this._handle, box.Text, port)[0];
					if (first) {
						choose(first.Id);
						return;
					}
				}
				task.defer(() => {
					if (!chosen && this._menu === frame) this._closeMenu();
				});
			});
			fill();
			frame.Parent = screen;
			this._menu = frame;
			box.VirtualFocus();
		}
		Destroy() {
			this._closeMenu();
			this._watch(undefined);
			this.Graph._views.delete(this);
			Service.Destroy(this._handle);
		}
	}

	return Object.freeze({
		Registry,
		Graph,
		Runner,
		View,
		Themes: Service.ThemeNames(),
		Domains: Service.Domains(),
		ImageKinds: () => Service.ImageKinds(),
	});
})
)js";
	}
}
