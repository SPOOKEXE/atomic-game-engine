// The `NodeGraph` objects scripts use, built over `NodeGraphService` handles.
//
// One source per language, run once per VM with the service as its argument.
// They hold no state the service does not: a script object is a handle plus
// the signal tables for its hooks, so both languages answer every question
// through the same neutral rows.
//
// Each source is several adjacent literals, because MSVC refuses one over
// 16,380 bytes (C2026). They join into the same bytes.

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

-- The insert palette a canvas asks for: a search box over the node types
-- that fit, at the pointer. `matches(filter)` lists `{ Id, Label, Detail }`
-- rows and `choose(id)` takes one. Built from ordinary gui instances on the
-- canvas's screen; `holder[key]` keeps the one open palette.
local PALETTE_WIDTH = 240
local PALETTE_ROW = 26
local PALETTE_ROWS = 12
local PALETTE_BACK = Color3.fromRGB(14, 15, 18)
local PALETTE_LINE = Color3.fromRGB(40, 42, 48)
local PALETTE_HOT = Color3.fromRGB(34, 38, 44)
local PALETTE_INK = Color3.fromRGB(232, 236, 242)
local PALETTE_DIM = Color3.fromRGB(120, 126, 136)

local function closePalette(holder, key)
	local open = rawget(holder, key)
	if open ~= nil then
		rawset(holder, key, nil)
		open:Destroy()
	end
end

local function rounded(instance, radius)
	local corner = Instance.new("UICorner")
	corner.CornerRadius = UDim.new(0, radius)
	corner.Parent = instance
end

)luau"
			   R"luau(local function openPalette(holder, key, canvas, screenX, screenY, matches, choose)
	closePalette(holder, key)
	local screen = canvas:FindFirstAncestorWhichIsA("LayerCollector")
	if screen == nil then
		return
	end
	local frame = Instance.new("Frame")
	frame.Name = "NodeGraphInsert"
	frame.Position = UDim2.fromOffset(screenX, screenY)
	frame.BackgroundColor3 = PALETTE_BACK
	frame.BorderColor3 = PALETTE_LINE
	frame.BorderSizePixel = 1
	frame.ZIndex = 1000
	rounded(frame, 10)
	local box = Instance.new("TextBox")
	box.Name = "Search"
	box.Position = UDim2.fromOffset(6, 6)
	box.Size = UDim2.fromOffset(PALETTE_WIDTH - 12, PALETTE_ROW)
	box.BackgroundColor3 = Color3.fromRGB(24, 26, 30)
	box.BorderSizePixel = 0
	box.TextColor3 = PALETTE_INK
	box.TextSize = 13
	box.PlaceholderText = "  Search nodes"
	box.PlaceholderColor3 = PALETTE_DIM
	box.Text = ""
	box.TextXAlignment = Enum.TextXAlignment.Left
	box.ClearTextOnFocus = false
	box.ZIndex = 1001
	rounded(box, 6)
	box.Parent = frame
	local rows = {}
	local chosen = false
	local function take(id)
		if chosen then
			return
		end
		chosen = true
		closePalette(holder, key)
		choose(id)
	end
	local function fill()
		for _, row in rows do
			row:Destroy()
		end
		table.clear(rows)
		for index, match in matches(box.Text) do
			if index > PALETTE_ROWS then
				break
			end
			local row = Instance.new("TextButton")
			row.Name = match.Id
			row.Position = UDim2.fromOffset(6, 10 + PALETTE_ROW + (index - 1) * PALETTE_ROW)
			row.Size = UDim2.fromOffset(PALETTE_WIDTH - 12, PALETTE_ROW - 2)
			row.BackgroundColor3 = if index == 1 then PALETTE_HOT else PALETTE_BACK
			row.BorderSizePixel = 0
			row.AutoButtonColor = true
			row.TextColor3 = PALETTE_INK
			row.TextSize = 13
			row.TextXAlignment = Enum.TextXAlignment.Left
			row.Text = "  " .. match.Label
			row.ZIndex = 1001
			rounded(row, 5)
			if match.Detail ~= nil and match.Detail ~= "" then
				local detail = Instance.new("TextLabel")
				detail.Name = "Detail"
				detail.BackgroundTransparency = 1
				detail.Size = UDim2.new(1, -10, 1, 0)
				detail.TextColor3 = PALETTE_DIM
				detail.TextSize = 11
				detail.TextXAlignment = Enum.TextXAlignment.Right
				detail.Text = match.Detail
				detail.ZIndex = 1002
				detail.Parent = row
			end
			-- On the press: the release would come after the search box lost
			-- the keyboard and closed the palette.
			row.InputBegan:Connect(function()
				take(match.Id)
			end)
			row.Parent = frame
			table.insert(rows, row)
		end
		frame.Size = UDim2.fromOffset(PALETTE_WIDTH, 16 + PALETTE_ROW + #rows * PALETTE_ROW)
	end
	box:GetPropertyChangedSignal("Text"):Connect(fill)
	box.FocusLost:Connect(function(enterPressed)
		if enterPressed then
			local first = matches(box.Text)[1]
			if first ~= nil then
				take(first.Id)
				return
			end
		end
		task.defer(function()
			if not chosen and rawget(holder, key) == frame then
				closePalette(holder, key)
			end
		end)
	end)
	fill()
	frame.Parent = screen
	rawset(holder, key, frame)
	box:VirtualFocus()
end

local function closeMenu(view)
	closePalette(view, "_menu")
end

-- The view's palette: the graph's node types that fit. A dropped wire is
-- wired to the new node, and a wire's `+` splices the node into that wire.
local function openMenu(view, canvas, x, y, screenX, screenY, port, link)
	local graph = view.Graph
	local function matches(filter)
		return Service:InsertMatches(view._handle, filter, port)
	end
	openPalette(view, "_menu", canvas, screenX, screenY, matches, function(def)
		local made = graph:AddNode(def, nil, Vector2.new(x, y))
		if port ~= nil and Service:LinkInserted(view._handle, made, port) then
			changed(graph)
		end
		if link ~= nil and link.Parent ~= nil then
			Service:SpliceInserted(view._handle, made, link)
			changed(graph)
		end
	end)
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
		rawset(view, "_watch", canvas.InsertRequested:Connect(function(x, y, screenX, screenY, port, link)
			openMenu(view, canvas, x, y, screenX, screenY, port, link)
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

-- A node manager: node templates and a live graph of built-in NodeCanvas
-- instances on one canvas, with no ang graph behind it. It builds nodes,
-- ports and widgets from templates, wires and styles them, reads and writes
-- widget values, keeps status and wire values, saves and loads the canvas, and
-- tells scripts what a person did on it through its events.
local Manager = {}
Manager.__index = Manager

-- Defined with the custom nodes below; AddNode builds through them.
local buildCustom
local buildNode

local function newEvent()
	local handlers = {}
	local event = {}
	function event:Connect(handler)
		if type(handler) ~= "function" then
			error("Connect expects a function", 2)
		end
		table.insert(handlers, handler)
		local connection = { Connected = true }
		function connection:Disconnect()
			if connection.Connected then
				connection.Connected = false
				local at = table.find(handlers, handler)
				if at then
					table.remove(handlers, at)
				end
			end
		end
		return connection
	end
	function event:Once(handler)
		local connection
		connection = event:Connect(function(...)
			connection:Disconnect()
			handler(...)
		end)
		return connection
	end
	local function fire(...)
		for _, handler in table.clone(handlers) do
			handler(...)
		end
	end
	return table.freeze(event), fire
end

local EVENTS = { "NodeAdded", "NodeRemoved", "Linked", "Unlinked", "ValueChanged", "InsertRequested" }
local WIDGET_FIELDS = { "Value", "Checked", "Text", "Color" }

local function enumOf(set, value, fallback)
	if value == nil then
		return fallback
	end
	if type(value) == "string" then
		return (Enum :: any)[set][value]
	end
	return value
end

local function connects(output, input)
	return output == input or output == "any" or input == "any"
end

-- The node instance a node id or instance names on this manager's canvas.
local function nodeOf(manager, node)
	if type(node) == "string" then
		local found = manager._nodes[node]
		if found == nil then
			error("NodeGraph.Manager: no node " .. node, 3)
		end
		return found
	end
	return node
end

local function portOf(node, name, direction)
	for _, child in node:GetChildren() do
		if child:IsA("NodeCanvasPort") and child.PortId == name and child.Direction == direction then
			return child
		end
	end
	return nil
end

local function widgetOf(node, key)
	for _, child in node:GetChildren() do
		if child:IsA("NodeCanvasWidget") and child.Key == key then
			return child
		end
	end
	return nil
end

local function widgetValue(widget)
	local kind = widget.Kind.Name
	if kind == "Toggle" then
		return widget.Checked
	elseif kind == "Text" or kind == "Dropdown" then
		return widget.Text
	elseif kind == "Color" then
		return widget.Color
	end
	return widget.Value
end

local function setWidgetValue(widget, value)
	local kind = widget.Kind.Name
	if kind == "Toggle" then
		widget.Checked = value == true
	elseif kind == "Text" or kind == "Dropdown" then
		widget.Text = tostring(value)
	elseif kind == "Color" then
		widget.Color = value
	else
		widget.Value = value
	end
end

local function linkKey(link)
	return link.FromNode .. "\0" .. link.FromPort .. "\0" .. link.ToNode .. "\0" .. link.ToPort
end

-- Hears a node's widgets, so a person's edit fires ValueChanged.
local function hearWidgets(manager, node)
	local held = {}
	for _, child in node:GetChildren() do
		if child:IsA("NodeCanvasWidget") and child.Kind ~= Enum.NodeWidgetKind.Step and child.Kind ~= Enum.NodeWidgetKind.Image then
			for _, field in WIDGET_FIELDS do
				table.insert(held, child:GetPropertyChangedSignal(field):Connect(function()
					-- A widget this script may no longer read says nothing.
					local readable, key, value = pcall(function()
						return child.Key, widgetValue(child)
					end)
					if readable then
						manager._fire.ValueChanged(node, key, value)
					end
				end))
			end
		end
	end
	manager._heard[node] = held
end

local function forget(manager, node)
	local held = manager._heard[node]
	if held ~= nil then
		for _, connection in held do
			connection:Disconnect()
		end
		manager._heard[node] = nil
	end
end

-- Drops a node or wire from the manager's books and says so, before it is
-- destroyed: the canvas's removal signals may arrive later.
local function dropNode(manager, node)
	if manager._nodes[node.NodeId] == node then
		manager._nodes[node.NodeId] = nil
		forget(manager, node)
		manager._fire.NodeRemoved(node.NodeId)
	end
end

local function dropLink(manager, link)
	if manager._links[link] ~= nil then
		manager._links[link] = nil
		manager._fire.Unlinked(link.FromNode, link.FromPort, link.ToNode, link.ToPort)
	end
end

local function adopt(manager, node)
	local readable, id = pcall(function()
		return node.NodeId
	end)
	if not readable or id == "" or manager._nodes[id] == node then
		return
	end
	manager._nodes[node.NodeId] = node
	hearWidgets(manager, node)
	manager._fire.NodeAdded(node)
end

local function adoptLink(manager, link)
	if manager._links[link] ~= nil or link.Parent == nil then
		return
	end
	manager._links[link] = linkKey(link)
	manager._fire.Linked(link)
end

-- `Manager.new(canvas, options)`. Options: `Palette` (default true) shows the
-- insert palette when the canvas asks for one; false leaves InsertRequested
-- to scripts.
function Manager.new(canvas, options)
	if typeof(canvas) ~= "Instance" or not canvas:IsA("NodeCanvas") then
		error("NodeGraph.Manager.new takes a NodeCanvas", 2)
	end
	local manager = setmetatable({
		Canvas = canvas,
		_types = {},
		_templates = {},
		_order = {},
		_nodes = {},
		_links = {},
		_heard = {},
		_fire = {},
		_connections = {},
		_palette = not (options ~= nil and options.Palette == false),
		_counter = 0,
	}, Manager)
	for _, name in EVENTS do
		manager[name], manager._fire[name] = newEvent()
	end
	for _, child in canvas:GetDescendants() do
		if child:IsA("NodeCanvasNode") then
			adopt(manager, child)
		elseif child:IsA("NodeCanvasLink") then
			manager._links[child] = linkKey(child)
		end
	end
	-- A descendant this script may not read, such as another side's
	-- client-local copy, is not the manager's to track.
	table.insert(manager._connections, canvas.DescendantAdded:Connect(function(child)
		local readable, isNode = pcall(child.IsA, child, "NodeCanvasNode")
		if not readable then
			return
		end
		if isNode then
			-- A pasted or undone node arrives before its children; adopt it
			-- once they are in.
			task.defer(adopt, manager, child)
		elseif child:IsA("NodeCanvasLink") then
			task.defer(adoptLink, manager, child)
		end
	end))
	-- Checked a step later: moving a node into a group leaves and re-enters
	-- the canvas's descendants, and that is not a removal.
	table.insert(manager._connections, canvas.DescendantRemoving:Connect(function(child)
		local readable, isNode = pcall(child.IsA, child, "NodeCanvasNode")
		if not readable then
			return
		end
		local id, fromNode, fromPort, toNode, toPort
		if isNode then
			id = child.NodeId
		elseif child:IsA("NodeCanvasLink") then
			fromNode, fromPort, toNode, toPort = child.FromNode, child.FromPort, child.ToNode, child.ToPort
		end
		task.defer(function()
			-- A destroyed instance reads as gone.
			local readable, still = pcall(function()
				return child.Parent ~= nil and child:IsDescendantOf(canvas)
			end)
			if readable and still then
				return
			end
			if isNode and manager._nodes[id] == child then
				manager._nodes[id] = nil
				forget(manager, child)
				manager._fire.NodeRemoved(id)
			elseif fromNode ~= nil and manager._links[child] ~= nil then
				manager._links[child] = nil
				manager._fire.Unlinked(fromNode, fromPort, toNode, toPort)
			end
		end)
	end))
	if game:GetService("RunService"):IsClient() then
		table.insert(manager._connections, canvas.InsertRequested:Connect(function(x, y, screenX, screenY, port, link)
			local at = Vector2.new(x, y)
			manager._fire.InsertRequested(at, port, link)
			if manager._palette then
				manager:OpenPalette(at, Vector2.new(screenX, screenY), port, link)
			end
		end))
	end
	return manager
end

-- `DefineType(id, { Color = Color3, Shape = "Circle" | "Square" | "Diamond", Label })`:
-- how ports of a value type draw.
function Manager:DefineType(id, spec)
	self._types[id] = table.clone(spec or {})
end

)luau"
			   R"luau(-- `DefineNode(spec)`: a node template. `Id`, `Title`, `Category`, `Icon`,
-- `Color` (accent), `Width`, `Subtitle`, `Footer`, `Collapsed`, then `Inputs` and
-- `Outputs` as `{ Name, Type, Label, Shape, Edge, MaxConnections }` and
-- `Widgets` as `{ Kind, Key, Caption, Value, Min, Max, Step, Precision,
-- Options, Checked, Text, Color }`.
function Manager:DefineNode(spec)
	if type(spec) ~= "table" or type(spec.Id) ~= "string" then
		error("NodeGraph.Manager:DefineNode takes a table with an Id", 2)
	end
	if self._templates[spec.Id] == nil then
		table.insert(self._order, spec.Id)
	end
	self._templates[spec.Id] = table.clone(spec)
end

function Manager:GetTemplates()
	local list = {}
	for _, id in self._order do
		table.insert(list, self._templates[id])
	end
	return list
end

local function freshId(manager, stem)
	local id = stem
	while manager._nodes[id] ~= nil or manager.Canvas:FindFirstChild(id) ~= nil do
		manager._counter += 1
		id = stem .. "_" .. manager._counter
	end
	return id
end

local function makePort(manager, node, spec, direction)
	local port = Instance.new("NodeCanvasPort")
	local kind = spec.Type or "any"
	local look = manager._types[kind] or {}
	port.Name = (if direction == Enum.NodePortDirection.Input then "in:" else "out:") .. spec.Name
	port.PortId = spec.Name
	port.ValueType = kind
	port.Direction = direction
	port.Label = spec.Label or spec.Name
	port.Shape = enumOf("NodePortShape", spec.Shape or look.Shape, Enum.NodePortShape.Circle)
	port.BackgroundColor3 = spec.Color or look.Color or Color3.fromRGB(140, 148, 158)
	if spec.Edge ~= nil then
		port.Edge = enumOf("NodePortEdge", spec.Edge, Enum.NodePortEdge.Top)
	end
	if spec.MaxConnections ~= nil then
		port.MaxConnections = spec.MaxConnections
	end
	port.Parent = node
	return port
end

local function makeWidget(node, spec)
	local widget = Instance.new("NodeCanvasWidget")
	widget.Name = "widget:" .. spec.Key
	widget.Kind = enumOf("NodeWidgetKind", spec.Kind, Enum.NodeWidgetKind.Slider)
	widget.Key = spec.Key
	widget.Caption = spec.Caption or spec.Key
	widget.Minimum = spec.Min or 0
	widget.Maximum = spec.Max or (if spec.Min ~= nil then spec.Min else 1)
	if spec.Min == nil and spec.Max == nil then
		widget.Maximum = 1
	end
	widget.Step = spec.Step or 0
	widget.Precision = spec.Precision or 2
	if spec.Options ~= nil then
		widget.Options = table.concat(spec.Options, "\n")
	end
	if spec.Value ~= nil then
		setWidgetValue(widget, spec.Value)
	end
	if spec.Checked ~= nil then
		widget.Checked = spec.Checked
	end
	if spec.Text ~= nil then
		widget.Text = spec.Text
	end
	if spec.Color ~= nil then
		widget.Color = spec.Color
	end
	widget.Parent = node
	return widget
end

-- `AddNode(template, position, id)`: a node built from a template, placed in
-- the canvas's node coordinates. Returns the NodeCanvasNode.
function Manager:AddNode(template, position, id)
	local spec = self._templates[template]
	if spec == nil then
		error("NodeGraph.Manager: no node template " .. tostring(template), 2)
	end
	-- A template saved from a compressed node builds a fresh copy of it.
	if spec.Subgraph ~= nil then
		return buildCustom(self, spec, id, position, template)
	end
	if id ~= nil and self._nodes[id] ~= nil then
		error("NodeGraph.Manager: a node " .. id .. " already exists", 2)
	end
	return buildNode(self, spec, template, id, position)
end

function Manager:GetNode(id)
	return self._nodes[id]
end

function Manager:GetNodes()
	local list = {}
	for _, node in self._nodes do
		table.insert(list, node)
	end
	table.sort(list, function(a, b)
		return a.NodeId < b.NodeId
	end)
	return list
end

-- Removes a node and every wire that reaches it.
function Manager:RemoveNode(node)
	node = nodeOf(self, node)
	local id = node.NodeId
	for _, link in self:GetLinks() do
		if link.FromNode == id or link.ToNode == id then
			dropLink(self, link)
			link:Destroy()
		end
	end
	dropNode(self, node)
	node:Destroy()
end

-- `Connect(from, fromPort, to, toPort)`: a wire from an output to an input,
-- by node id or instance. Raises with the canvas's reason when refused.
function Manager:Connect(from, fromPort, to, toPort)
	local output = portOf(nodeOf(self, from), fromPort, Enum.NodePortDirection.Output)
	local input = portOf(nodeOf(self, to), toPort, Enum.NodePortDirection.Input)
	if output == nil or input == nil then
		error("NodeGraph.Manager: no such ports to connect", 2)
	end
	local link = self.Canvas:Connect(output, input)
	-- A wire takes its output's colour.
	link.LineColor3 = output.BackgroundColor3
	if self._links[link] == nil then
		self._links[link] = linkKey(link)
		self._fire.Linked(link)
	end
	return link
end

function Manager:Disconnect(link)
	dropLink(self, link)
	link:Destroy()
end

function Manager:GetLinks()
	local list = {}
	for _, child in self.Canvas:GetChildren() do
		if child:IsA("NodeCanvasLink") then
			table.insert(list, child)
		end
	end
	return list
end

-- The wires leaving or reaching a node.
function Manager:GetLinksOf(node)
	local id = nodeOf(self, node).NodeId
	local list = {}
	for _, link in self:GetLinks() do
		if link.FromNode == id or link.ToNode == id then
			table.insert(list, link)
		end
	end
	return list
end

function Manager:GetPort(node, name, direction)
	return portOf(nodeOf(self, node), name, enumOf("NodePortDirection", direction, Enum.NodePortDirection.Input))
end

function Manager:GetValue(node, key)
	local widget = widgetOf(nodeOf(self, node), key)
	return if widget ~= nil then widgetValue(widget) else nil
end

function Manager:SetValue(node, key, value)
	local widget = widgetOf(nodeOf(self, node), key)
	if widget == nil then
		error("NodeGraph.Manager: no widget " .. tostring(key), 2)
	end
	setWidgetValue(widget, value)
end

-- Every widget value of a node by key.
function Manager:GetValues(node)
	local values = {}
	for _, child in nodeOf(self, node):GetChildren() do
		if child:IsA("NodeCanvasWidget") and child.Kind ~= Enum.NodeWidgetKind.Step and child.Kind ~= Enum.NodeWidgetKind.Image then
			values[child.Key] = widgetValue(child)
		end
	end
	return values
end

-- `SetStatus(node, { State, Progress, Text, Subtitle, Footer, Badge, Title })`:
-- what a node's work is doing. Fields left out keep their value.
function Manager:SetStatus(node, status)
	node = nodeOf(self, node)
	if status.State ~= nil then
		node.State = enumOf("NodeState", status.State, Enum.NodeState.Idle)
	end
	for _, field in { "Progress", "Subtitle", "Footer", "Badge", "Title" } do
		if status[field] ~= nil then
			node[field] = status[field]
		end
	end
	if status.Text ~= nil then
		node.StatusText = status.Text
	end
end

-- `StyleNode(node, { Color, Icon, TitleColor, CornerRadius, ShowHeader, Collapsed, Width })`.
function Manager:StyleNode(node, style)
	node = nodeOf(self, node)
	if style.Color ~= nil then
		node.AccentColor3 = style.Color
	end
	if style.TitleColor ~= nil then
		node.TitleColor3 = style.TitleColor
	end
	if style.Width ~= nil then
		node.Size = UDim2.fromOffset(style.Width, node.Size.Y.Offset)
	end
	for _, field in { "Icon", "CornerRadius", "ShowHeader", "Collapsed" } do
		if style[field] ~= nil then
			node[field] = style[field]
		end
	end
end

-- `StyleLink(link, { Color, Thickness, Transparency, Route, Dashed, ShowInsertButton, BlendPortColors, ShowValue })`.
function Manager:StyleLink(link, style)
	if style.Color ~= nil then
		link.LineColor3 = style.Color
	end
	if style.Thickness ~= nil then
		link.LineThickness = style.Thickness
	end
	if style.Transparency ~= nil then
		link.LineTransparency = style.Transparency
	end
	if style.Route ~= nil then
		link.Route = enumOf("NodeLinkRoute", style.Route, Enum.NodeLinkRoute.Bezier)
	end
	for _, field in { "Dashed", "ShowInsertButton", "BlendPortColors", "ShowValue" } do
		if style[field] ~= nil then
			link[field] = style[field]
		end
	end
end

-- The value a wire carries, shown as its tag. Any value becomes text.
function Manager:SetLinkValue(link, value)
	link.ValueText = if value == nil then "" else tostring(value)
end

-- Puts every wire leaving `node`'s `port` on `value`.
function Manager:SetOutputValue(node, port, value)
	local id = nodeOf(self, node).NodeId
	for _, link in self:GetLinks() do
		if link.FromNode == id and link.FromPort == port then
			self:SetLinkValue(link, value)
		end
	end
end

-- A waypoint the wire passes through, in the canvas's node coordinates, last
-- in route order. `showValue` puts the wire's value tag on it.
function Manager:AddWaypoint(link, position, showValue)
	local waypoint = Instance.new("NodeCanvasWaypoint")
	waypoint.Name = "Waypoint"
	waypoint.Position = position
	waypoint.ShowValue = showValue == true
	waypoint.Parent = link
	return waypoint
end

function Manager:GetWaypoints(link)
	local list = {}
	for _, child in link:GetChildren() do
		if child:IsA("NodeCanvasWaypoint") then
			table.insert(list, child)
		end
	end
	return list
end

-- Shows the insert palette: templates whose ports fit a dropped wire or the
-- wire whose `+` was pressed. The chosen node is placed at `at` and wired.
function Manager:OpenPalette(at, screen, port, link)
	local manager = self
	local function fits(spec)
		if port ~= nil then
			local wanted = if port.Direction == Enum.NodePortDirection.Output then spec.Inputs else spec.Outputs
			for _, candidate in wanted or {} do
				if
					(port.Direction == Enum.NodePortDirection.Output and connects(port.ValueType, candidate.Type or "any"))
					or (port.Direction == Enum.NodePortDirection.Input and connects(candidate.Type or "any", port.ValueType))
				then
					return true
				end
			end
			return false
		end
		return true
	end
	local function matches(filter)
		local rows = {}
		local needle = string.lower(filter or "")
		for _, id in manager._order do
			local spec = manager._templates[id]
			local label = spec.Title or id
			if fits(spec) and (needle == "" or string.find(string.lower(label), needle, 1, true) ~= nil) then
				table.insert(rows, { Id = id, Label = label, Detail = spec.Category or "" })
			end
		end
		return rows
	end
	openPalette(self, "_paletteFrame", self.Canvas, screen.X, screen.Y, matches, function(template)
		local node = manager:AddNode(template, at)
		if port ~= nil then
			manager:_wireFirst(node, port)
		end
		if link ~= nil and link.Parent ~= nil then
			manager:Splice(node, link)
		end
	end)
end

function Manager:ClosePalette()
	closePalette(self, "_paletteFrame")
end

-- Wires a new node to a port a wire was pulled from: its first port that fits.
function Manager:_wireFirst(node, port)
	local fromOutput = port.Direction == Enum.NodePortDirection.Output
	for _, child in node:GetChildren() do
		if child:IsA("NodeCanvasPort") and child.Direction ~= port.Direction then
			local fits = if fromOutput
				then connects(port.ValueType, child.ValueType)
				else connects(child.ValueType, port.ValueType)
			if fits then
				local ok = pcall(function()
					if fromOutput then
						self.Canvas:Connect(port, child)
					else
						self.Canvas:Connect(child, port)
					end
				end)
				if ok then
					return true
				end
			end
		end
	end
	return false
end

-- Puts `node` into the middle of `link`: the wire's source into the node's
-- first input that fits, its first output that fits into the wire's
-- destination. The old wire goes once a half is made.
function Manager:Splice(node, link)
	node = nodeOf(self, node)
	local from = self._nodes[link.FromNode]
	local to = self._nodes[link.ToNode]
	if from == nil or to == nil then
		return false
	end
	local output = portOf(from, link.FromPort, Enum.NodePortDirection.Output)
	local input = portOf(to, link.ToPort, Enum.NodePortDirection.Input)
	dropLink(self, link)
	link:Destroy()
	local made = false
	if output ~= nil then
		made = self:_wireFirst(node, output) or made
	end
	if input ~= nil then
		made = self:_wireFirst(node, input) or made
	end
	if not made and output ~= nil and input ~= nil then
		self.Canvas:Connect(output, input)
	end
	return made
end

-- --- step rows ---------------------------------------------------------------

local STEP_STATES = { Pending = 0, Running = 1, Done = 2, Failed = 3 }

-- `SetSteps(node, { { Label, State = "Pending" | "Running" | "Done" | "Failed", Note } })`:
-- a row per step of a node's work, each with its state dot and a note.
-- Rows past the list's end go.
function Manager:SetSteps(node, steps)
	node = nodeOf(self, node)
	for index, step in steps do
		local row = node:FindFirstChild("step:" .. index)
		if row == nil then
			row = Instance.new("NodeCanvasWidget")
			row.Name = "step:" .. index
			row.Kind = Enum.NodeWidgetKind.Step
			row.Key = "step:" .. index
			row.Parent = node
		end
		row.Caption = step.Label or ""
		row.Text = step.Note or ""
		row.Value = STEP_STATES[step.State or "Pending"] or 0
	end
	for _, child in node:GetChildren() do
		local index = tonumber(string.match(child.Name, "^step:(%d+)$"))
		if index ~= nil and index > #steps and child:IsA("NodeCanvasWidget") then
			child:Destroy()
		end
	end
end

-- --- groups ------------------------------------------------------------------

-- Where a node sits in the canvas's node coordinates, inside a group or not.
local function placeOf(node)
	local at = Vector2.new(node.Position.X.Offset, node.Position.Y.Offset)
	local parent = node.Parent
	if parent ~= nil and parent:IsA("NodeCanvasGroup") then
		at += Vector2.new(parent.Position.X.Offset, parent.Position.Y.Offset)
	end
	return at
end

local function place(node, at)
	local parent = node.Parent
	if parent ~= nil and parent:IsA("NodeCanvasGroup") then
		at -= Vector2.new(parent.Position.X.Offset, parent.Position.Y.Offset)
	end
	node.Position = UDim2.fromOffset(at.X, at.Y)
end

)luau"
			   R"luau(-- `Group(nodes, title, color)`: a frame around the nodes that moves with them.
-- It fits them with a margin each time the canvas refreshes its groups.
function Manager:Group(nodes, title, color)
	local group = Instance.new("NodeCanvasGroup")
	self._counter += 1
	local id = "group_" .. self._counter
	while self.Canvas:FindFirstChild(id) ~= nil do
		self._counter += 1
		id = "group_" .. self._counter
	end
	group.Name = id
	group.GroupId = id
	group.Title = title or "Group"
	group.Layout = Enum.NodeGroupLayout.AroundEdge
	group.Padding = Vector2.new(20, 36)
	group.BackgroundColor3 = color or Color3.fromRGB(120, 140, 170)
	group.BackgroundTransparency = 0.92
	group.BorderSizePixel = 0
	rounded(group, 14)
	group.Parent = self.Canvas
	for _, node in nodes do
		node = nodeOf(self, node)
		local at = placeOf(node)
		node.Parent = group
		node.Position = UDim2.fromOffset(at.X, at.Y)
	end
	self.Canvas:RefreshGroups()
	return group
end

-- Takes the nodes out of a group, where they are, and removes the frame.
function Manager:Ungroup(group)
	for _, child in group:GetChildren() do
		if child:IsA("NodeCanvasNode") then
			local at = placeOf(child)
			child.Parent = self.Canvas
			child.Position = UDim2.fromOffset(at.X, at.Y)
		end
	end
	group:Destroy()
end

function Manager:GetGroups()
	local list = {}
	for _, child in self.Canvas:GetChildren() do
		if child:IsA("NodeCanvasGroup") then
			table.insert(list, child)
		end
	end
	return list
end

-- --- custom nodes: compress and expand ----------------------------------------

local SUBGRAPH = "NodeGraphCustom"
local HttpService = game:GetService("HttpService")

-- Widget and link values as JSON can hold them: colours become tables.
local function encodeValue(value)
	if typeof(value) == "Color3" then
		return { Color = { value.R, value.G, value.B } }
	end
	return value
end

local function decodeValue(value)
	if type(value) == "table" and value.Color ~= nil then
		return Color3.new(value.Color[1], value.Color[2], value.Color[3])
	end
	return value
end

local function linkData(manager, link)
	local waypoints = {}
	for _, waypoint in manager:GetWaypoints(link) do
		table.insert(waypoints, { X = waypoint.Position.X, Y = waypoint.Position.Y, ShowValue = waypoint.ShowValue })
	end
	local colour = link.LineColor3
	return {
		From = link.FromNode,
		FromPort = link.FromPort,
		To = link.ToNode,
		ToPort = link.ToPort,
		Waypoints = waypoints,
		Color = { colour.R, colour.G, colour.B },
		Dashed = link.Dashed,
		Route = link.Route.Name,
	}
end

local function relink(manager, entry, from, fromPort, to, toPort)
	local link = manager:Connect(from, fromPort, to, toPort)
	if entry.Color ~= nil then
		link.LineColor3 = Color3.new(entry.Color[1], entry.Color[2], entry.Color[3])
	end
	if entry.Dashed ~= nil then
		link.Dashed = entry.Dashed
	end
	if entry.Route ~= nil then
		link.Route = enumOf("NodeLinkRoute", entry.Route, Enum.NodeLinkRoute.Bezier)
	end
	for _, waypoint in entry.Waypoints or {} do
		manager:AddWaypoint(link, Vector2.new(waypoint.X, waypoint.Y), waypoint.ShowValue)
	end
	return link
end

local function widgetSpec(widget, key, caption)
	local options = {}
	for option in string.gmatch(widget.Options, "[^\n]+") do
		table.insert(options, option)
	end
	return {
		Kind = widget.Kind.Name,
		Key = key,
		Caption = caption,
		Value = encodeValue(widgetValue(widget)),
		Text = widget.Text,
		Checked = widget.Checked,
		Color = encodeValue(widget.Color),
		Min = widget.Minimum,
		Max = widget.Maximum,
		Step = widget.Step,
		Precision = widget.Precision,
		Options = if #options > 0 then options else nil,
	}
end

-- Builds a custom node from `spec`: its proxy ports and promoted widgets, with
-- the subgraph it stands for kept on it as JSON. Shared by Compress, a saved
-- template and Load.
-- Builds a node from a spec, a template's or one read back from a custom
-- node's subgraph, whose colours may be stored as tables.
buildNode = function(manager, spec, template, id, position)
	local nodeId = id or freshId(manager, (string.gsub(template or "node", "%W", "_")))
	local at = position or Vector2.new(0, 0)
	local node = Instance.new("NodeCanvasNode")
	node.Name = nodeId
	node.NodeId = nodeId
	node.NodeType = template or ""
	node.Title = spec.Title or template or nodeId
	node.Position = UDim2.fromOffset(at.X, at.Y)
	node.Size = UDim2.fromOffset(spec.Width or 240, 96)
	if spec.Color ~= nil then
		node.AccentColor3 = decodeValue(spec.Color)
	end
	node.Icon = spec.Icon or ""
	node.Subtitle = spec.Subtitle or ""
	node.Footer = spec.Footer or ""
	node.Collapsed = spec.Collapsed == true
	for _, input in spec.Inputs or {} do
		local copy = table.clone(input)
		copy.Color = decodeValue(copy.Color)
		makePort(manager, node, copy, Enum.NodePortDirection.Input)
	end
	for _, output in spec.Outputs or {} do
		local copy = table.clone(output)
		copy.Color = decodeValue(copy.Color)
		makePort(manager, node, copy, Enum.NodePortDirection.Output)
	end
	for _, widget in spec.Widgets or {} do
		local copy = table.clone(widget)
		copy.Value = decodeValue(copy.Value)
		copy.Color = decodeValue(copy.Color)
		makeWidget(node, copy)
	end
	node.Parent = manager.Canvas
	adopt(manager, node)
	return node
end

-- A node's whole look, ports and widgets as a spec JSON can hold, so a custom
-- node rebuilds its inner nodes with no template to hand.
local function nodeSpec(node)
	local spec = {
		Title = node.Title,
		Icon = node.Icon,
		Width = node.Size.X.Offset,
		Color = encodeValue(node.AccentColor3),
		Inputs = {},
		Outputs = {},
		Widgets = {},
	}
	for _, child in node:GetChildren() do
		if child:IsA("NodeCanvasPort") then
			table.insert(if child.Direction == Enum.NodePortDirection.Input then spec.Inputs else spec.Outputs, {
				Name = child.PortId,
				Type = child.ValueType,
				Label = child.Label,
				Shape = child.Shape.Name,
				Edge = child.Edge.Name,
				MaxConnections = child.MaxConnections,
				Color = encodeValue(child.BackgroundColor3),
			})
		elseif child:IsA("NodeCanvasWidget") and child.Kind ~= Enum.NodeWidgetKind.Step then
			table.insert(spec.Widgets, widgetSpec(child, child.Key, child.Caption))
		end
	end
	return spec
end

buildCustom = function(manager, spec, id, position, template)
	local nodeId = id or freshId(manager, if template ~= nil then (string.gsub(template, "%W", "_")) else "custom")
	local at = position or Vector2.new(0, 0)
	local node = Instance.new("NodeCanvasNode")
	node.Name = nodeId
	node.NodeId = nodeId
	node.NodeType = template or "manager.custom"
	node.Title = spec.Title or "Custom"
	node.Icon = spec.Icon or "layers"
	node.Subtitle = `{#spec.Subgraph.Nodes} nodes`
	node.Position = UDim2.fromOffset(at.X, at.Y)
	node.Size = UDim2.fromOffset(spec.Width or 260, 96)
	if spec.Color ~= nil then
		node.AccentColor3 = if typeof(spec.Color) == "Color3" then spec.Color else decodeValue(spec.Color)
	end
	for _, input in spec.Inputs or {} do
		local copy = table.clone(input)
		copy.Color = decodeValue(copy.Color)
		makePort(manager, node, copy, Enum.NodePortDirection.Input)
	end
	for _, output in spec.Outputs or {} do
		local copy = table.clone(output)
		copy.Color = decodeValue(copy.Color)
		makePort(manager, node, copy, Enum.NodePortDirection.Output)
	end
	for _, widget in spec.Widgets or {} do
		local copy = table.clone(widget)
		copy.Value = decodeValue(copy.Value)
		copy.Color = decodeValue(copy.Color)
		makeWidget(node, copy)
	end
	local stored = table.clone(spec)
	stored.Color = encodeValue(spec.Color)
	stored.Inputs = nil
	stored.Outputs = nil
	stored.Widgets = nil
	node:SetAttribute(SUBGRAPH, HttpService:JSONEncode({
		Spec = stored,
		Inputs = spec.Inputs,
		Outputs = spec.Outputs,
		Widgets = spec.Widgets,
	}))
	node.Parent = manager.Canvas
	adopt(manager, node)
	return node
end

local function specFromText(text)
	local held = HttpService:JSONDecode(text)
	local spec = held.Spec
	spec.Inputs = held.Inputs
	spec.Outputs = held.Outputs
	spec.Widgets = held.Widgets
	spec.Color = decodeValue(spec.Color)
	return spec
end

-- The spec a custom node was built from, or nil for any other node.
function Manager:GetCustomSpec(node)
	node = nodeOf(self, node)
	local text = node:GetAttribute(SUBGRAPH)
	return if type(text) == "string" then specFromText(text) else nil
end

-- `Compress(nodes, title)`: the nodes become one custom node. Each input a
-- wire reaches from outside becomes an input `node/port` and each output a wire
-- leaves becomes an output, typed as the inner port; every widget is promoted
-- as `node/key`. The inner nodes and wires are kept on the custom node, and
-- outside wires are moved onto its ports. Each inner node keeps its own spec,
--- so any node compresses and expands without its template defined.
function Manager:Compress(nodes, title, id)
	local inside = {}
	local list = {}
	for _, node in nodes do
		node = nodeOf(self, node)
		inside[node.NodeId] = node
		table.insert(list, node)
	end
	if #list == 0 then
		error("NodeGraph.Manager: Compress takes at least one node", 2)
	end
	local internal, inbound, outbound = {}, {}, {}
	for _, link in self:GetLinks() do
		local from, to = inside[link.FromNode] ~= nil, inside[link.ToNode] ~= nil
		if from and to then
			table.insert(internal, link)
		elseif to then
			table.insert(inbound, link)
		elseif from then
			table.insert(outbound, link)
		end
	end
	local function proxy(list_, links, direction, nodeOfLink, portOfLink)
		local seen = {}
		for _, link in links do
			local inner = inside[nodeOfLink(link)]
			local key = inner.NodeId .. "/" .. portOfLink(link)
			if not seen[key] then
				seen[key] = true
				local port = portOf(inner, portOfLink(link), direction)
				local colour = port.BackgroundColor3
				table.insert(list_, {
					Name = key,
					Type = port.ValueType,
					Label = `{inner.Title} · {if port.Label ~= "" then port.Label else portOfLink(link)}`,
					Shape = port.Shape.Name,
					Color = colour,
				})
			end
		end
	end
	local inputs, outputs = {}, {}
	proxy(inputs, inbound, Enum.NodePortDirection.Input, function(link) return link.ToNode end, function(link) return link.ToPort end)
	proxy(outputs, outbound, Enum.NodePortDirection.Output, function(link) return link.FromNode end, function(link) return link.FromPort end)
	local widgets = {}
	local data = { Nodes = {}, Links = {} }
	local centre = Vector2.new(0, 0)
	for _, node in list do
		local at = placeOf(node)
		centre += at
		local values = {}
		for key, value in self:GetValues(node) do
			values[key] = encodeValue(value)
		end
		table.insert(data.Nodes, {
			Id = node.NodeId,
			Template = node.NodeType,
			CustomText = node:GetAttribute(SUBGRAPH),
			Spec = if node:GetAttribute(SUBGRAPH) == nil then nodeSpec(node) else nil,
			Title = node.Title,
			X = at.X,
			Y = at.Y,
			Collapsed = node.Collapsed,
			Values = values,
		})
		for _, child in node:GetChildren() do
			if child:IsA("NodeCanvasWidget") and child.Kind ~= Enum.NodeWidgetKind.Step and child.Kind ~= Enum.NodeWidgetKind.Image then
				table.insert(widgets, widgetSpec(child, node.NodeId .. "/" .. child.Key, `{node.Title} · {child.Caption}`))
			end
		end
	end
	centre *= 1 / #list
	for _, link in internal do
		table.insert(data.Links, linkData(self, link))
	end
	local outside = {}
	for _, link in inbound do
		table.insert(outside, { Data = linkData(self, link), Inbound = true })
	end
	for _, link in outbound do
		table.insert(outside, { Data = linkData(self, link), Inbound = false })
	end
	for _, link in self:GetLinks() do
		if inside[link.FromNode] ~= nil or inside[link.ToNode] ~= nil then
			dropLink(self, link)
			link:Destroy()
		end
	end
	for _, node in list do
		dropNode(self, node)
		node:Destroy()
	end
	for _, port in inputs do
		port.Color = encodeValue(port.Color)
	end
	for _, port in outputs do
		port.Color = encodeValue(port.Color)
	end
	local custom = buildCustom(self, {
		Title = title or "Custom",
		Inputs = inputs,
		Outputs = outputs,
		Widgets = widgets,
		Subgraph = data,
	}, id, centre)
	for _, entry in outside do
		local link = entry.Data
		if entry.Inbound then
			relink(self, link, link.From, link.FromPort, custom, link.To .. "/" .. link.ToPort)
		else
			relink(self, link, custom, link.From .. "/" .. link.FromPort, link.To, link.ToPort)
		end
	end
	return custom
end

)luau"
			   R"luau(-- Puts a custom node's inner nodes and wires back, with the values its
-- promoted widgets hold now, and moves its outside wires back onto them.
-- Inner ids already taken on the canvas get fresh ones.
function Manager:Expand(node)
	node = nodeOf(self, node)
	local spec = self:GetCustomSpec(node)
	if spec == nil then
		error("NodeGraph.Manager: " .. node.NodeId .. " is not a custom node", 2)
	end
	local promoted = self:GetValues(node)
	local outside = {}
	for _, link in self:GetLinksOf(node) do
		table.insert(outside, linkData(self, link))
	end
	local origin = placeOf(node)
	local customId = node.NodeId
	for _, link in self:GetLinksOf(node) do
		dropLink(self, link)
		link:Destroy()
	end
	dropNode(self, node)
	node:Destroy()
	local centre = Vector2.new(0, 0)
	for _, entry in spec.Subgraph.Nodes do
		centre += Vector2.new(entry.X, entry.Y)
	end
	centre *= 1 / math.max(#spec.Subgraph.Nodes, 1)
	local renamed = {}
	local made = {}
	for _, entry in spec.Subgraph.Nodes do
		local id = if self._nodes[entry.Id] == nil and self.Canvas:FindFirstChild(entry.Id) == nil
			then entry.Id
			else freshId(self, entry.Id)
		renamed[entry.Id] = id
		local at = origin + Vector2.new(entry.X, entry.Y) - centre
		local inner = if entry.CustomText ~= nil
			then buildCustom(self, specFromText(entry.CustomText), id, at, if self._templates[entry.Template] ~= nil then entry.Template else nil)
			elseif entry.Spec ~= nil then buildNode(self, entry.Spec, entry.Template, id, at)
			else self:AddNode(entry.Template, at, id)
		inner.Title = entry.Title or inner.Title
		inner.Collapsed = entry.Collapsed == true
		for key, value in entry.Values or {} do
			local widget = widgetOf(inner, key)
			if widget ~= nil then
				local current = promoted[entry.Id .. "/" .. key]
				setWidgetValue(widget, if current ~= nil then current else decodeValue(value))
			end
		end
		table.insert(made, inner)
	end
	for _, entry in spec.Subgraph.Links do
		relink(self, entry, renamed[entry.From], entry.FromPort, renamed[entry.To], entry.ToPort)
	end
	local function split(key)
		local inner, port = string.match(key, "^(.-)/(.+)$")
		return renamed[inner] or inner, port
	end
	for _, entry in outside do
		if entry.To == customId then
			local inner, port = split(entry.ToPort)
			relink(self, entry, entry.From, entry.FromPort, inner, port)
		else
			local inner, port = split(entry.FromPort)
			relink(self, entry, inner, port, entry.To, entry.ToPort)
		end
	end
	return made
end

-- Registers a custom node as a template, so AddNode builds fresh copies of it.
function Manager:SaveAsTemplate(node, id, category)
	local spec = self:GetCustomSpec(node)
	if spec == nil then
		error("NodeGraph.Manager: only a custom node saves as a template", 2)
	end
	spec.Id = id
	spec.Category = category or "Custom"
	self:DefineNode(spec)
	return spec
end

-- --- saving -------------------------------------------------------------------

-- The canvas as plain data: every node with its template or custom spec,
-- place, values and status, every wire with its look and waypoints, and every
-- group with its members. `Load` takes it back.
function Manager:Serialize()
	local nodes = {}
	for _, node in self:GetNodes() do
		local at = placeOf(node)
		table.insert(nodes, {
			Id = node.NodeId,
			Template = node.NodeType,
			Custom = self:GetCustomSpec(node),
			X = at.X,
			Y = at.Y,
			Collapsed = node.Collapsed,
			Values = self:GetValues(node),
		})
	end
	local links = {}
	for _, link in self:GetLinks() do
		table.insert(links, linkData(self, link))
	end
	local groups = {}
	for _, group in self:GetGroups() do
		local members = {}
		for _, child in group:GetChildren() do
			if child:IsA("NodeCanvasNode") then
				table.insert(members, child.NodeId)
			end
		end
		table.insert(groups, { Title = group.Title, Color = group.BackgroundColor3, Nodes = members })
	end
	return { Nodes = nodes, Links = links, Groups = groups }
end

function Manager:Clear()
	for _, link in self:GetLinks() do
		dropLink(self, link)
		link:Destroy()
	end
	for _, node in self:GetNodes() do
		dropNode(self, node)
		node:Destroy()
	end
	for _, group in self:GetGroups() do
		group:Destroy()
	end
end

function Manager:Load(data)
	self:Clear()
	for _, entry in data.Nodes or {} do
		local at = Vector2.new(entry.X or 0, entry.Y or 0)
		local node = if entry.Custom ~= nil
			then buildCustom(self, entry.Custom, entry.Id, at, if self._templates[entry.Template] ~= nil then entry.Template else nil)
			else self:AddNode(entry.Template, at, entry.Id)
		node.Collapsed = entry.Collapsed == true
		for key, value in entry.Values or {} do
			local widget = widgetOf(node, key)
			if widget ~= nil then
				setWidgetValue(widget, value)
			end
		end
	end
	for _, entry in data.Links or {} do
		relink(self, entry, entry.From, entry.FromPort, entry.To, entry.ToPort)
	end
	for _, entry in data.Groups or {} do
		self:Group(entry.Nodes, entry.Title, entry.Color)
	end
end

function Manager:Destroy()
	self:ClosePalette()
	for _, connection in self._connections do
		connection:Disconnect()
	end
	table.clear(self._connections)
	for node in self._heard do
		forget(self, node)
	end
end

return table.freeze({
	Registry = table.freeze(Registry),
	Manager = table.freeze(Manager),
	-- The built-in icons a node's Icon may name.
	Icons = Service:IconNames(),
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

	// The insert palette a canvas asks for; the Luau half says how it behaves.
	const PALETTE_WIDTH = 240;
	const PALETTE_ROW = 26;
	const PALETTE_ROWS = 12;
	const PALETTE_BACK = Color3.fromRGB(14, 15, 18);
	const PALETTE_LINE = Color3.fromRGB(40, 42, 48);
	const PALETTE_HOT = Color3.fromRGB(34, 38, 44);
	const PALETTE_INK = Color3.fromRGB(232, 236, 242);
	const PALETTE_DIM = Color3.fromRGB(120, 126, 136);

	function closePalette(holder, key) {
		const open = holder[key];
		holder[key] = undefined;
		if (open) open.Destroy();
	}

	function rounded(instance, radius) {
		const corner = Instance.new("UICorner");
		corner.CornerRadius = UDim.new(0, radius);
		corner.Parent = instance;
	}

)js"
			   R"js(	function openPalette(holder, key, canvas, screenX, screenY, matches, choose) {
		closePalette(holder, key);
		const screen = canvas.FindFirstAncestorWhichIsA("LayerCollector");
		if (!screen) return;
		const frame = Instance.new("Frame");
		frame.Name = "NodeGraphInsert";
		frame.Position = UDim2.fromOffset(screenX, screenY);
		frame.BackgroundColor3 = PALETTE_BACK;
		frame.BorderColor3 = PALETTE_LINE;
		frame.BorderSizePixel = 1;
		frame.ZIndex = 1000;
		rounded(frame, 10);
		const box = Instance.new("TextBox");
		box.Name = "Search";
		box.Position = UDim2.fromOffset(6, 6);
		box.Size = UDim2.fromOffset(PALETTE_WIDTH - 12, PALETTE_ROW);
		box.BackgroundColor3 = Color3.fromRGB(24, 26, 30);
		box.BorderSizePixel = 0;
		box.TextColor3 = PALETTE_INK;
		box.TextSize = 13;
		box.PlaceholderText = "  Search nodes";
		box.PlaceholderColor3 = PALETTE_DIM;
		box.Text = "";
		box.TextXAlignment = Enum.TextXAlignment.Left;
		box.ClearTextOnFocus = false;
		box.ZIndex = 1001;
		rounded(box, 6);
		box.Parent = frame;
		const rows = [];
		let chosen = false;
		const take = (id) => {
			if (chosen) return;
			chosen = true;
			closePalette(holder, key);
			choose(id);
		};
		const fill = () => {
			for (const row of rows) row.Destroy();
			rows.length = 0;
			matches(box.Text).slice(0, PALETTE_ROWS).forEach((match, index) => {
				const row = Instance.new("TextButton");
				row.Name = match.Id;
				row.Position = UDim2.fromOffset(6, 10 + PALETTE_ROW + index * PALETTE_ROW);
				row.Size = UDim2.fromOffset(PALETTE_WIDTH - 12, PALETTE_ROW - 2);
				row.BackgroundColor3 = index === 0 ? PALETTE_HOT : PALETTE_BACK;
				row.BorderSizePixel = 0;
				row.TextColor3 = PALETTE_INK;
				row.TextSize = 13;
				row.TextXAlignment = Enum.TextXAlignment.Left;
				row.Text = "  " + match.Label;
				row.ZIndex = 1001;
				rounded(row, 5);
				if (match.Detail) {
					const detail = Instance.new("TextLabel");
					detail.Name = "Detail";
					detail.BackgroundTransparency = 1;
					detail.Size = UDim2.new(1, -10, 1, 0);
					detail.TextColor3 = PALETTE_DIM;
					detail.TextSize = 11;
					detail.TextXAlignment = Enum.TextXAlignment.Right;
					detail.Text = match.Detail;
					detail.ZIndex = 1002;
					detail.Parent = row;
				}
				row.InputBegan.Connect(() => take(match.Id));
				row.Parent = frame;
				rows.push(row);
			});
			frame.Size = UDim2.fromOffset(PALETTE_WIDTH, 16 + PALETTE_ROW + rows.length * PALETTE_ROW);
		};
		box.GetPropertyChangedSignal("Text").Connect(fill);
		box.FocusLost.Connect((enterPressed) => {
			if (enterPressed) {
				const first = matches(box.Text)[0];
				if (first) {
					take(first.Id);
					return;
				}
			}
			task.defer(() => {
				if (!chosen && holder[key] === frame) closePalette(holder, key);
			});
		});
		fill();
		frame.Parent = screen;
		holder[key] = frame;
		box.VirtualFocus();
	}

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
				this._watching = canvas.InsertRequested.Connect((x, y, screenX, screenY, port, link) =>
					this._openMenu(canvas, x, y, screenX, screenY, port, link)
				);
			}
		}
		_closeMenu() {
			closePalette(this, "_menu");
		}
		// The view's palette: a dropped wire is wired to the new node, and a
		// wire's `+` splices the node into that wire.
		_openMenu(canvas, x, y, screenX, screenY, port, link) {
			const graph = this.Graph;
			openPalette(
				this,
				"_menu",
				canvas,
				screenX,
				screenY,
				(filter) => Service.InsertMatches(this._handle, filter, port),
				(def) => {
					const made = graph.AddNode(def, undefined, Vector2.new(x, y));
					if (port && Service.LinkInserted(this._handle, made, port)) graph._changed();
					if (link && link.Parent) {
						Service.SpliceInserted(this._handle, made, link);
						graph._changed();
					}
				}
			);
		}
		Destroy() {
			this._closeMenu();
			this._watch(undefined);
			this.Graph._views.delete(this);
			Service.Destroy(this._handle);
		}
	}

	// A node manager over built-in NodeCanvas instances; the Luau half says
	// what each member does.
	function newEvent() {
		const handlers = [];
		const event = Object.freeze({
			Connect(handler) {
				if (typeof handler !== "function") throw new TypeError("Connect expects a function");
				handlers.push(handler);
				const connection = {
					Connected: true,
					Disconnect() {
						if (!connection.Connected) return;
						connection.Connected = false;
						const at = handlers.indexOf(handler);
						if (at >= 0) handlers.splice(at, 1);
					},
				};
				return connection;
			},
			Once(handler) {
				const connection = event.Connect((...args) => {
					connection.Disconnect();
					handler(...args);
				});
				return connection;
			},
		});
		const fire = (...args) => {
			for (const handler of handlers.slice()) handler(...args);
		};
		return [event, fire];
	}

	const MANAGER_EVENTS = ["NodeAdded", "NodeRemoved", "Linked", "Unlinked", "ValueChanged", "InsertRequested"];
	const WIDGET_FIELDS = ["Value", "Checked", "Text", "Color"];

	function enumOf(set, value, fallback) {
		if (value === undefined || value === null) return fallback;
		return typeof value === "string" ? Enum[set][value] : value;
	}

	// Enum items are compared by name: each read makes a new object.
	function same(left, right) {
		return !!left && !!right && left.Name === right.Name;
	}

	function connects(output, input) {
		return output === input || output === "any" || input === "any";
	}

	function portOf(node, name, direction) {
		for (const child of node.GetChildren()) {
			if (child.IsA("NodeCanvasPort") && child.PortId === name && same(child.Direction, direction)) return child;
		}
		return undefined;
	}

	function widgetOf(node, key) {
		for (const child of node.GetChildren()) {
			if (child.IsA("NodeCanvasWidget") && child.Key === key) return child;
		}
		return undefined;
	}

	function widgetValue(widget) {
		const kind = widget.Kind.Name;
		if (kind === "Toggle") return widget.Checked;
		if (kind === "Text" || kind === "Dropdown") return widget.Text;
		if (kind === "Color") return widget.Color;
		return widget.Value;
	}

	function setWidgetValue(widget, value) {
		const kind = widget.Kind.Name;
		if (kind === "Toggle") widget.Checked = value === true;
		else if (kind === "Text" || kind === "Dropdown") widget.Text = String(value);
		else if (kind === "Color") widget.Color = value;
		else widget.Value = value;
	}

	const STEP_STATES = { Pending: 0, Running: 1, Done: 2, Failed: 3 };
	const SUBGRAPH = "NodeGraphCustom";

	// Where a node sits in the canvas's node coordinates, inside a group or not.
	function placeOf(node) {
		let x = node.Position.X.Offset;
		let y = node.Position.Y.Offset;
		const parent = node.Parent;
		if (parent && parent.IsA("NodeCanvasGroup")) {
			x += parent.Position.X.Offset;
			y += parent.Position.Y.Offset;
		}
		return { X: x, Y: y };
	}

	function isColour(value) {
		return typeof value === "object" && value !== null && typeof value.R === "number" &&
			typeof value.G === "number" && typeof value.B === "number" && value.X === undefined;
	}

	// Widget and link values as JSON can hold them: colours become objects.
	function encodeValue(value) {
		return isColour(value) ? { Color: [value.R, value.G, value.B] } : value;
	}

	function decodeValue(value) {
		return value && typeof value === "object" && Array.isArray(value.Color)
			? Color3.new(value.Color[0], value.Color[1], value.Color[2])
			: value;
	}

	function widgetSpec(widget, key, caption) {
		const options = widget.Options.split("\n").filter((option) => option !== "");
		return {
			Kind: widget.Kind.Name,
			Key: key,
			Caption: caption,
			Value: encodeValue(widgetValue(widget)),
			Text: widget.Text,
			Checked: widget.Checked,
			Color: encodeValue(widget.Color),
			Min: widget.Minimum,
			Max: widget.Maximum,
			Step: widget.Step,
			Precision: widget.Precision,
			Options: options.length > 0 ? options : undefined,
		};
	}

	// A node's whole look, ports and widgets as a spec JSON can hold, so a
	// custom node rebuilds its inner nodes with no template to hand.
	function nodeSpec(node) {
		const spec = {
			Title: node.Title,
			Icon: node.Icon,
			Width: node.Size.X.Offset,
			Color: encodeValue(node.AccentColor3),
			Inputs: [],
			Outputs: [],
			Widgets: [],
		};
		for (const child of node.GetChildren()) {
			if (child.IsA("NodeCanvasPort")) {
				(same(child.Direction, Enum.NodePortDirection.Input) ? spec.Inputs : spec.Outputs).push({
					Name: child.PortId,
					Type: child.ValueType,
					Label: child.Label,
					Shape: child.Shape.Name,
					Edge: child.Edge.Name,
					MaxConnections: child.MaxConnections,
					Color: encodeValue(child.BackgroundColor3),
				});
			} else if (child.IsA("NodeCanvasWidget") && !same(child.Kind, Enum.NodeWidgetKind.Step)) {
				spec.Widgets.push(widgetSpec(child, child.Key, child.Caption));
			}
		}
		return spec;
	}

	function specFromText(text) {
		const held = JSON.parse(text);
		const spec = held.Spec;
		spec.Inputs = held.Inputs;
		spec.Outputs = held.Outputs;
		spec.Widgets = held.Widgets;
		spec.Color = decodeValue(spec.Color);
		return spec;
	}

)js"
			   R"js(	class Manager {
		constructor(canvas, options) {
			if (!canvas || !canvas.IsA || !canvas.IsA("NodeCanvas")) {
				throw new TypeError("NodeGraph.Manager takes a NodeCanvas");
			}
			this.Canvas = canvas;
			this._types = new Map();
			this._templates = new Map();
			this._nodes = new Map();
			this._links = new Set();
			this._heard = new Map();
			this._fire = {};
			this._connections = [];
			this._palette = !(options && options.Palette === false);
			this._counter = 0;
			for (const name of MANAGER_EVENTS) {
				const [event, fire] = newEvent();
				this[name] = event;
				this._fire[name] = fire;
			}
			for (const child of canvas.GetDescendants()) {
				if (child.IsA("NodeCanvasNode")) this._adopt(child);
				else if (child.IsA("NodeCanvasLink")) this._links.add(child);
			}
			this._connections.push(
				canvas.DescendantAdded.Connect((child) => {
					let isNode;
					try {
						isNode = child.IsA("NodeCanvasNode");
					} catch (error) {
						return; // Not this script's to read.
					}
					if (isNode) task.defer(() => this._adopt(child));
					else if (child.IsA("NodeCanvasLink")) task.defer(() => this._adoptLink(child));
				})
			);
			this._connections.push(
				canvas.DescendantRemoving.Connect((child) => {
					let isNode;
					try {
						isNode = child.IsA("NodeCanvasNode");
					} catch (error) {
						return; // Not this script's to read.
					}
					// Checked a step later: moving a node into a group leaves and
					// re-enters the canvas's descendants, and that is not a removal.
					const id = isNode ? child.NodeId : undefined;
					const wire = !isNode && child.IsA("NodeCanvasLink")
						? [child.FromNode, child.FromPort, child.ToNode, child.ToPort]
						: undefined;
					task.defer(() => {
						// A destroyed instance reads as gone.
						let still = false;
						try {
							still = !!child.Parent && child.IsDescendantOf(canvas);
						} catch (error) {
							still = false;
						}
						if (still) return;
						if (isNode && this._nodes.get(id) === child) {
							this._nodes.delete(id);
							this._forget(child);
							this._fire.NodeRemoved(id);
						} else if (wire && this._links.has(child)) {
							this._links.delete(child);
							this._fire.Unlinked(...wire);
						}
					});
				})
			);
			if (game.GetService("RunService").IsClient()) {
				this._connections.push(
					canvas.InsertRequested.Connect((x, y, screenX, screenY, port, link) => {
						const at = Vector2.new(x, y);
						this._fire.InsertRequested(at, port, link);
						if (this._palette) this.OpenPalette(at, Vector2.new(screenX, screenY), port, link);
					})
				);
			}
		}
		_nodeOf(node) {
			if (typeof node === "string") {
				const found = this._nodes.get(node);
				if (!found) throw new Error("NodeGraph.Manager: no node " + node);
				return found;
			}
			return node;
		}
		_adopt(node) {
			let id;
			try {
				id = node.NodeId;
			} catch (error) {
				return;
			}
			if (id === "" || this._nodes.get(id) === node) return;
			this._nodes.set(node.NodeId, node);
			const held = [];
			for (const child of node.GetChildren()) {
				if (!child.IsA("NodeCanvasWidget") || same(child.Kind, Enum.NodeWidgetKind.Step) || same(child.Kind, Enum.NodeWidgetKind.Image)) continue;
				for (const field of WIDGET_FIELDS) {
					held.push(
						child.GetPropertyChangedSignal(field).Connect(() => {
							// A widget this script may no longer read says nothing.
							let key, value;
							try {
								key = child.Key;
								value = widgetValue(child);
							} catch (error) {
								return;
							}
							this._fire.ValueChanged(node, key, value);
						})
					);
				}
			}
			this._heard.set(node, held);
			this._fire.NodeAdded(node);
		}
		_adoptLink(link) {
			if (this._links.has(link) || !link.Parent) return;
			this._links.add(link);
			this._fire.Linked(link);
		}
		_dropNode(node) {
			if (this._nodes.get(node.NodeId) !== node) return;
			this._nodes.delete(node.NodeId);
			this._forget(node);
			this._fire.NodeRemoved(node.NodeId);
		}
		_dropLink(link) {
			if (!this._links.has(link)) return;
			this._links.delete(link);
			this._fire.Unlinked(link.FromNode, link.FromPort, link.ToNode, link.ToPort);
		}
		_forget(node) {
			for (const connection of this._heard.get(node) || []) connection.Disconnect();
			this._heard.delete(node);
		}
		DefineType(id, spec) {
			this._types.set(id, Object.assign({}, spec || {}));
		}
		DefineNode(spec) {
			if (!spec || typeof spec.Id !== "string") {
				throw new TypeError("NodeGraph.Manager.DefineNode takes an object with an Id");
			}
			this._templates.set(spec.Id, Object.assign({}, spec));
		}
		GetTemplates() {
			return [...this._templates.values()];
		}
		_freshId(stem) {
			let id = stem;
			while (this._nodes.has(id) || this.Canvas.FindFirstChild(id)) {
				this._counter += 1;
				id = stem + "_" + this._counter;
			}
			return id;
		}
		_makePort(node, spec, direction) {
			const port = Instance.new("NodeCanvasPort");
			const kind = spec.Type || "any";
			const look = this._types.get(kind) || {};
			port.Name = (same(direction, Enum.NodePortDirection.Input) ? "in:" : "out:") + spec.Name;
			port.PortId = spec.Name;
			port.ValueType = kind;
			port.Direction = direction;
			port.Label = spec.Label || spec.Name;
			port.Shape = enumOf("NodePortShape", spec.Shape || look.Shape, Enum.NodePortShape.Circle);
			port.BackgroundColor3 = spec.Color || look.Color || Color3.fromRGB(140, 148, 158);
			if (spec.Edge !== undefined) port.Edge = enumOf("NodePortEdge", spec.Edge, Enum.NodePortEdge.Top);
			if (spec.MaxConnections !== undefined) port.MaxConnections = spec.MaxConnections;
			port.Parent = node;
			return port;
		}
		_makeWidget(node, spec) {
			const widget = Instance.new("NodeCanvasWidget");
			widget.Name = "widget:" + spec.Key;
			widget.Kind = enumOf("NodeWidgetKind", spec.Kind, Enum.NodeWidgetKind.Slider);
			widget.Key = spec.Key;
			widget.Caption = spec.Caption || spec.Key;
			widget.Minimum = spec.Min !== undefined ? spec.Min : 0;
			widget.Maximum = spec.Max !== undefined ? spec.Max : spec.Min !== undefined ? spec.Min : 1;
			widget.Step = spec.Step || 0;
			widget.Precision = spec.Precision !== undefined ? spec.Precision : 2;
			if (spec.Options) widget.Options = spec.Options.join("\n");
			if (spec.Value !== undefined) setWidgetValue(widget, spec.Value);
			if (spec.Checked !== undefined) widget.Checked = spec.Checked;
			if (spec.Text !== undefined) widget.Text = spec.Text;
			if (spec.Color !== undefined) widget.Color = spec.Color;
			widget.Parent = node;
			return widget;
		}
		AddNode(template, position, id) {
			const spec = this._templates.get(template);
			if (!spec) throw new Error("NodeGraph.Manager: no node template " + template);
			// A template saved from a compressed node builds a fresh copy of it.
			if (spec.Subgraph) return this._buildCustom(spec, id, position, template);
			if (id && this._nodes.has(id)) throw new Error("NodeGraph.Manager: a node " + id + " already exists");
			return this._buildNode(spec, template, id, position);
		}
		// Builds a node from a spec, a template's or one read back from a
		// custom node's subgraph, whose colours may be stored as objects.
		_buildNode(spec, template, id, position) {
			const nodeId = id || this._freshId((template || "node").replace(/\W/g, "_"));
			const at = position || Vector2.new(0, 0);
			const node = Instance.new("NodeCanvasNode");
			node.Name = nodeId;
			node.NodeId = nodeId;
			node.NodeType = template || "";
			node.Title = spec.Title || template || nodeId;
			node.Position = UDim2.fromOffset(at.X, at.Y);
			node.Size = UDim2.fromOffset(spec.Width || 240, 96);
			if (spec.Color) node.AccentColor3 = decodeValue(spec.Color);
			node.Icon = spec.Icon || "";
			node.Subtitle = spec.Subtitle || "";
			node.Footer = spec.Footer || "";
			node.Collapsed = spec.Collapsed === true;
			for (const input of spec.Inputs || []) {
				this._makePort(node, Object.assign({}, input, { Color: decodeValue(input.Color) }), Enum.NodePortDirection.Input);
			}
			for (const output of spec.Outputs || []) {
				this._makePort(node, Object.assign({}, output, { Color: decodeValue(output.Color) }), Enum.NodePortDirection.Output);
			}
			for (const widget of spec.Widgets || []) {
				this._makeWidget(node, Object.assign({}, widget, { Value: decodeValue(widget.Value), Color: decodeValue(widget.Color) }));
			}
			node.Parent = this.Canvas;
			this._adopt(node);
			return node;
		}
		GetNode(id) {
			return this._nodes.get(id);
		}
		GetNodes() {
			return [...this._nodes.values()].sort((a, b) => (a.NodeId < b.NodeId ? -1 : 1));
		}
		RemoveNode(node) {
			node = this._nodeOf(node);
			const id = node.NodeId;
			for (const link of this.GetLinks()) {
				if (link.FromNode === id || link.ToNode === id) {
					this._dropLink(link);
					link.Destroy();
				}
			}
			this._dropNode(node);
			node.Destroy();
		}
		Connect(from, fromPort, to, toPort) {
			const output = portOf(this._nodeOf(from), fromPort, Enum.NodePortDirection.Output);
			const input = portOf(this._nodeOf(to), toPort, Enum.NodePortDirection.Input);
			if (!output || !input) throw new Error("NodeGraph.Manager: no such ports to connect");
			const link = this.Canvas.Connect(output, input);
			// A wire takes its output's colour.
			link.LineColor3 = output.BackgroundColor3;
			if (!this._links.has(link)) {
				this._links.add(link);
				this._fire.Linked(link);
			}
			return link;
		}
		Disconnect(link) {
			this._dropLink(link);
			link.Destroy();
		}
		GetLinks() {
			return this.Canvas.GetChildren().filter((child) => child.IsA("NodeCanvasLink"));
		}
		GetLinksOf(node) {
			const id = this._nodeOf(node).NodeId;
			return this.GetLinks().filter((link) => link.FromNode === id || link.ToNode === id);
		}
		GetPort(node, name, direction) {
			return portOf(this._nodeOf(node), name, enumOf("NodePortDirection", direction, Enum.NodePortDirection.Input));
		}
		GetValue(node, key) {
			const widget = widgetOf(this._nodeOf(node), key);
			return widget ? widgetValue(widget) : undefined;
		}
		SetValue(node, key, value) {
			const widget = widgetOf(this._nodeOf(node), key);
			if (!widget) throw new Error("NodeGraph.Manager: no widget " + key);
			setWidgetValue(widget, value);
		}
		GetValues(node) {
			const values = {};
			for (const child of this._nodeOf(node).GetChildren()) {
				if (child.IsA("NodeCanvasWidget") && !same(child.Kind, Enum.NodeWidgetKind.Step) && !same(child.Kind, Enum.NodeWidgetKind.Image)) {
					values[child.Key] = widgetValue(child);
				}
			}
			return values;
		}
		SetStatus(node, status) {
			node = this._nodeOf(node);
			if (status.State !== undefined) node.State = enumOf("NodeState", status.State, Enum.NodeState.Idle);
			for (const field of ["Progress", "Subtitle", "Footer", "Badge", "Title"]) {
				if (status[field] !== undefined) node[field] = status[field];
			}
			if (status.Text !== undefined) node.StatusText = status.Text;
		}
		StyleNode(node, style) {
			node = this._nodeOf(node);
			if (style.Color !== undefined) node.AccentColor3 = style.Color;
			if (style.TitleColor !== undefined) node.TitleColor3 = style.TitleColor;
			if (style.Width !== undefined) node.Size = UDim2.fromOffset(style.Width, node.Size.Y.Offset);
			for (const field of ["Icon", "CornerRadius", "ShowHeader", "Collapsed"]) {
				if (style[field] !== undefined) node[field] = style[field];
			}
		}
		StyleLink(link, style) {
			if (style.Color !== undefined) link.LineColor3 = style.Color;
			if (style.Thickness !== undefined) link.LineThickness = style.Thickness;
			if (style.Transparency !== undefined) link.LineTransparency = style.Transparency;
			if (style.Route !== undefined) link.Route = enumOf("NodeLinkRoute", style.Route, Enum.NodeLinkRoute.Bezier);
			for (const field of ["Dashed", "ShowInsertButton", "BlendPortColors", "ShowValue"]) {
				if (style[field] !== undefined) link[field] = style[field];
			}
		}
		SetLinkValue(link, value) {
			link.ValueText = value === undefined || value === null ? "" : String(value);
		}
		SetOutputValue(node, port, value) {
			const id = this._nodeOf(node).NodeId;
			for (const link of this.GetLinks()) {
				if (link.FromNode === id && link.FromPort === port) this.SetLinkValue(link, value);
			}
		}
		AddWaypoint(link, position, showValue) {
			const waypoint = Instance.new("NodeCanvasWaypoint");
			waypoint.Name = "Waypoint";
			waypoint.Position = position;
			waypoint.ShowValue = showValue === true;
			waypoint.Parent = link;
			return waypoint;
		}
		GetWaypoints(link) {
			return link.GetChildren().filter((child) => child.IsA("NodeCanvasWaypoint"));
		}
		OpenPalette(at, screen, port, link) {
			const fits = (spec) => {
				if (!port) return true;
				const fromOutput = same(port.Direction, Enum.NodePortDirection.Output);
				const wanted = (fromOutput ? spec.Inputs : spec.Outputs) || [];
				return wanted.some((candidate) =>
					fromOutput
						? connects(port.ValueType, candidate.Type || "any")
						: connects(candidate.Type || "any", port.ValueType)
				);
			};
			const matches = (filter) => {
				const needle = (filter || "").toLowerCase();
				const rows = [];
				for (const [id, spec] of this._templates) {
					const label = spec.Title || id;
					if (fits(spec) && (needle === "" || label.toLowerCase().includes(needle))) {
						rows.push({ Id: id, Label: label, Detail: spec.Category || "" });
					}
				}
				return rows;
			};
			openPalette(this, "_paletteFrame", this.Canvas, screen.X, screen.Y, matches, (template) => {
				const node = this.AddNode(template, at);
				if (port) this._wireFirst(node, port);
				if (link && link.Parent) this.Splice(node, link);
			});
		}
		ClosePalette() {
			closePalette(this, "_paletteFrame");
		}
		_wireFirst(node, port) {
			const fromOutput = same(port.Direction, Enum.NodePortDirection.Output);
			for (const child of node.GetChildren()) {
				if (!child.IsA("NodeCanvasPort") || same(child.Direction, port.Direction)) continue;
				const fits = fromOutput
					? connects(port.ValueType, child.ValueType)
					: connects(child.ValueType, port.ValueType);
				if (!fits) continue;
				try {
					if (fromOutput) this.Canvas.Connect(port, child);
					else this.Canvas.Connect(child, port);
					return true;
				} catch (error) {
					// The next port that fits may still take it.
				}
			}
			return false;
		}
		Splice(node, link) {
			node = this._nodeOf(node);
			const from = this._nodes.get(link.FromNode);
			const to = this._nodes.get(link.ToNode);
)js"
			   R"js(			if (!from || !to) return false;
			const output = portOf(from, link.FromPort, Enum.NodePortDirection.Output);
			const input = portOf(to, link.ToPort, Enum.NodePortDirection.Input);
			this._dropLink(link);
			link.Destroy();
			let made = false;
			if (output) made = this._wireFirst(node, output) || made;
			if (input) made = this._wireFirst(node, input) || made;
			if (!made && output && input) this.Canvas.Connect(output, input);
			return made;
		}
		// --- step rows -----------------------------------------------------
		SetSteps(node, steps) {
			node = this._nodeOf(node);
			steps.forEach((step, at) => {
				const name = "step:" + (at + 1);
				let row = node.FindFirstChild(name);
				if (!row) {
					row = Instance.new("NodeCanvasWidget");
					row.Name = name;
					row.Kind = Enum.NodeWidgetKind.Step;
					row.Key = name;
					row.Parent = node;
				}
				row.Caption = step.Label || "";
				row.Text = step.Note || "";
				row.Value = STEP_STATES[step.State || "Pending"] || 0;
			});
			for (const child of node.GetChildren()) {
				const match = /^step:(\d+)$/.exec(child.Name);
				if (match && Number(match[1]) > steps.length && child.IsA("NodeCanvasWidget")) child.Destroy();
			}
		}
		// --- groups --------------------------------------------------------
		Group(nodes, title, color) {
			const group = Instance.new("NodeCanvasGroup");
			let id;
			do {
				this._counter += 1;
				id = "group_" + this._counter;
			} while (this.Canvas.FindFirstChild(id));
			group.Name = id;
			group.GroupId = id;
			group.Title = title || "Group";
			group.Layout = Enum.NodeGroupLayout.AroundEdge;
			group.Padding = Vector2.new(20, 36);
			group.BackgroundColor3 = color || Color3.fromRGB(120, 140, 170);
			group.BackgroundTransparency = 0.92;
			group.BorderSizePixel = 0;
			rounded(group, 14);
			group.Parent = this.Canvas;
			for (let node of nodes) {
				node = this._nodeOf(node);
				const at = placeOf(node);
				node.Parent = group;
				node.Position = UDim2.fromOffset(at.X, at.Y);
			}
			this.Canvas.RefreshGroups();
			return group;
		}
		Ungroup(group) {
			for (const child of group.GetChildren()) {
				if (!child.IsA("NodeCanvasNode")) continue;
				const at = placeOf(child);
				child.Parent = this.Canvas;
				child.Position = UDim2.fromOffset(at.X, at.Y);
			}
			group.Destroy();
		}
		GetGroups() {
			return this.Canvas.GetChildren().filter((child) => child.IsA("NodeCanvasGroup"));
		}
		// --- custom nodes ----------------------------------------------------
		_linkData(link) {
			const colour = link.LineColor3;
			return {
				From: link.FromNode,
				FromPort: link.FromPort,
				To: link.ToNode,
				ToPort: link.ToPort,
				Waypoints: this.GetWaypoints(link).map((waypoint) => ({
					X: waypoint.Position.X,
					Y: waypoint.Position.Y,
					ShowValue: waypoint.ShowValue,
				})),
				Color: [colour.R, colour.G, colour.B],
				Dashed: link.Dashed,
				Route: link.Route.Name,
			};
		}
		_relink(entry, from, fromPort, to, toPort) {
			const link = this.Connect(from, fromPort, to, toPort);
			if (entry.Color) link.LineColor3 = Color3.new(entry.Color[0], entry.Color[1], entry.Color[2]);
			if (entry.Dashed !== undefined) link.Dashed = entry.Dashed;
			if (entry.Route) link.Route = enumOf("NodeLinkRoute", entry.Route, Enum.NodeLinkRoute.Bezier);
			for (const waypoint of entry.Waypoints || []) {
				this.AddWaypoint(link, Vector2.new(waypoint.X, waypoint.Y), waypoint.ShowValue);
			}
			return link;
		}
		_buildCustom(spec, id, position, template) {
			const nodeId = id || this._freshId(template ? template.replace(/\W/g, "_") : "custom");
			const at = position || Vector2.new(0, 0);
			const node = Instance.new("NodeCanvasNode");
			node.Name = nodeId;
			node.NodeId = nodeId;
			node.NodeType = template || "manager.custom";
			node.Title = spec.Title || "Custom";
			node.Icon = spec.Icon || "layers";
			node.Subtitle = spec.Subgraph.Nodes.length + " nodes";
			node.Position = UDim2.fromOffset(at.X, at.Y);
			node.Size = UDim2.fromOffset(spec.Width || 260, 96);
			if (spec.Color) node.AccentColor3 = decodeValue(spec.Color);
			for (const input of spec.Inputs || []) {
				this._makePort(node, Object.assign({}, input, { Color: decodeValue(input.Color) }), Enum.NodePortDirection.Input);
			}
			for (const output of spec.Outputs || []) {
				this._makePort(node, Object.assign({}, output, { Color: decodeValue(output.Color) }), Enum.NodePortDirection.Output);
			}
			for (const widget of spec.Widgets || []) {
				this._makeWidget(node, Object.assign({}, widget, { Value: decodeValue(widget.Value), Color: decodeValue(widget.Color) }));
			}
			const stored = Object.assign({}, spec, { Color: encodeValue(spec.Color) });
			delete stored.Inputs;
			delete stored.Outputs;
			delete stored.Widgets;
			node.SetAttribute(
				SUBGRAPH,
				JSON.stringify({ Spec: stored, Inputs: spec.Inputs, Outputs: spec.Outputs, Widgets: spec.Widgets })
			);
			node.Parent = this.Canvas;
			this._adopt(node);
			return node;
		}
		GetCustomSpec(node) {
			const text = this._nodeOf(node).GetAttribute(SUBGRAPH);
			return typeof text === "string" ? specFromText(text) : undefined;
		}
		Compress(nodes, title, id) {
			const inside = new Map();
			const list = [];
			for (let node of nodes) {
				node = this._nodeOf(node);
				inside.set(node.NodeId, node);
				list.push(node);
			}
			if (list.length === 0) throw new Error("NodeGraph.Manager: Compress takes at least one node");
			const internal = [];
			const inbound = [];
			const outbound = [];
			for (const link of this.GetLinks()) {
				const from = inside.has(link.FromNode);
				const to = inside.has(link.ToNode);
				if (from && to) internal.push(link);
				else if (to) inbound.push(link);
				else if (from) outbound.push(link);
			}
			const proxy = (links, direction, nodeOfLink, portOfLink) => {
				const seen = new Set();
				const ports = [];
				for (const link of links) {
					const inner = inside.get(nodeOfLink(link));
					const key = inner.NodeId + "/" + portOfLink(link);
					if (seen.has(key)) continue;
					seen.add(key);
					const port = portOf(inner, portOfLink(link), direction);
					ports.push({
						Name: key,
						Type: port.ValueType,
						Label: inner.Title + " · " + (port.Label !== "" ? port.Label : portOfLink(link)),
						Shape: port.Shape.Name,
						Color: encodeValue(port.BackgroundColor3),
					});
				}
				return ports;
			};
			const inputs = proxy(inbound, Enum.NodePortDirection.Input, (link) => link.ToNode, (link) => link.ToPort);
			const outputs = proxy(outbound, Enum.NodePortDirection.Output, (link) => link.FromNode, (link) => link.FromPort);
			const widgets = [];
			const data = { Nodes: [], Links: [] };
			let cx = 0;
			let cy = 0;
			for (const node of list) {
				const at = placeOf(node);
				cx += at.X;
				cy += at.Y;
				const values = {};
				const held = this.GetValues(node);
				for (const key of Object.keys(held)) values[key] = encodeValue(held[key]);
				data.Nodes.push({
					Id: node.NodeId,
					Template: node.NodeType,
					CustomText: node.GetAttribute(SUBGRAPH),
					Spec: node.GetAttribute(SUBGRAPH) === undefined ? nodeSpec(node) : undefined,
					Title: node.Title,
					X: at.X,
					Y: at.Y,
					Collapsed: node.Collapsed,
					Values: values,
				});
				for (const child of node.GetChildren()) {
					if (child.IsA("NodeCanvasWidget") && !same(child.Kind, Enum.NodeWidgetKind.Step) && !same(child.Kind, Enum.NodeWidgetKind.Image)) {
						widgets.push(widgetSpec(child, node.NodeId + "/" + child.Key, node.Title + " · " + child.Caption));
					}
				}
			}
			for (const link of internal) data.Links.push(this._linkData(link));
			const outside = inbound
				.map((link) => ({ Data: this._linkData(link), Inbound: true }))
				.concat(outbound.map((link) => ({ Data: this._linkData(link), Inbound: false })));
			for (const link of this.GetLinks()) {
				if (inside.has(link.FromNode) || inside.has(link.ToNode)) {
					this._dropLink(link);
					link.Destroy();
				}
			}
			for (const node of list) {
				this._dropNode(node);
				node.Destroy();
			}
			const custom = this._buildCustom(
				{ Title: title || "Custom", Inputs: inputs, Outputs: outputs, Widgets: widgets, Subgraph: data },
				id,
				Vector2.new(cx / list.length, cy / list.length)
			);
			for (const entry of outside) {
				const link = entry.Data;
				if (entry.Inbound) this._relink(link, link.From, link.FromPort, custom, link.To + "/" + link.ToPort);
				else this._relink(link, custom, link.From + "/" + link.FromPort, link.To, link.ToPort);
			}
			return custom;
		}
		Expand(node) {
			node = this._nodeOf(node);
			const spec = this.GetCustomSpec(node);
			if (!spec) throw new Error("NodeGraph.Manager: " + node.NodeId + " is not a custom node");
			const promoted = this.GetValues(node);
			const outside = this.GetLinksOf(node).map((link) => this._linkData(link));
			const origin = placeOf(node);
			const customId = node.NodeId;
			for (const link of this.GetLinksOf(node)) {
				this._dropLink(link);
				link.Destroy();
			}
			this._dropNode(node);
			node.Destroy();
			const inner = spec.Subgraph.Nodes;
			const cx = inner.reduce((sum, entry) => sum + entry.X, 0) / Math.max(inner.length, 1);
			const cy = inner.reduce((sum, entry) => sum + entry.Y, 0) / Math.max(inner.length, 1);
			const renamed = {};
			const made = [];
			for (const entry of inner) {
				const id = !this._nodes.has(entry.Id) && !this.Canvas.FindFirstChild(entry.Id) ? entry.Id : this._freshId(entry.Id);
				renamed[entry.Id] = id;
				const at = Vector2.new(origin.X + entry.X - cx, origin.Y + entry.Y - cy);
				const built = entry.CustomText !== undefined && entry.CustomText !== null
					? this._buildCustom(specFromText(entry.CustomText), id, at, this._templates.has(entry.Template) ? entry.Template : undefined)
					: entry.Spec
						? this._buildNode(entry.Spec, entry.Template, id, at)
						: this.AddNode(entry.Template, at, id);
				built.Title = entry.Title || built.Title;
				built.Collapsed = entry.Collapsed === true;
				for (const key of Object.keys(entry.Values || {})) {
					const widget = widgetOf(built, key);
					if (!widget) continue;
					const current = promoted[entry.Id + "/" + key];
					setWidgetValue(widget, current !== undefined ? current : decodeValue(entry.Values[key]));
				}
				made.push(built);
			}
			for (const entry of spec.Subgraph.Links) {
				this._relink(entry, renamed[entry.From], entry.FromPort, renamed[entry.To], entry.ToPort);
			}
			const split = (key) => {
				const at = key.indexOf("/");
				const inner = key.slice(0, at);
				return [renamed[inner] || inner, key.slice(at + 1)];
			};
			for (const entry of outside) {
				if (entry.To === customId) {
					const [innerId, port] = split(entry.ToPort);
					this._relink(entry, entry.From, entry.FromPort, innerId, port);
				} else {
					const [innerId, port] = split(entry.FromPort);
					this._relink(entry, innerId, port, entry.To, entry.ToPort);
				}
			}
			return made;
		}
		SaveAsTemplate(node, id, category) {
			const spec = this.GetCustomSpec(node);
			if (!spec) throw new Error("NodeGraph.Manager: only a custom node saves as a template");
			spec.Id = id;
			spec.Category = category || "Custom";
			this.DefineNode(spec);
			return spec;
		}
		// --- saving ------------------------------------------------------------
		Serialize() {
			const nodes = this.GetNodes().map((node) => {
				const at = placeOf(node);
				return {
					Id: node.NodeId,
					Template: node.NodeType,
					Custom: this.GetCustomSpec(node),
					X: at.X,
					Y: at.Y,
					Collapsed: node.Collapsed,
					Values: this.GetValues(node),
				};
			});
			const links = this.GetLinks().map((link) => this._linkData(link));
			const groups = this.GetGroups().map((group) => ({
				Title: group.Title,
				Color: group.BackgroundColor3,
				Nodes: group.GetChildren().filter((child) => child.IsA("NodeCanvasNode")).map((child) => child.NodeId),
			}));
			return { Nodes: nodes, Links: links, Groups: groups };
		}
		Clear() {
			for (const link of this.GetLinks()) {
				this._dropLink(link);
				link.Destroy();
			}
			for (const node of this.GetNodes()) {
				this._dropNode(node);
				node.Destroy();
			}
			for (const group of this.GetGroups()) group.Destroy();
		}
		Load(data) {
			this.Clear();
			for (const entry of data.Nodes || []) {
				const at = Vector2.new(entry.X || 0, entry.Y || 0);
				const node = entry.Custom
					? this._buildCustom(entry.Custom, entry.Id, at, this._templates.has(entry.Template) ? entry.Template : undefined)
					: this.AddNode(entry.Template, at, entry.Id);
				node.Collapsed = entry.Collapsed === true;
				for (const key of Object.keys(entry.Values || {})) {
					const widget = widgetOf(node, key);
					if (widget) setWidgetValue(widget, entry.Values[key]);
				}
			}
			for (const entry of data.Links || []) this._relink(entry, entry.From, entry.FromPort, entry.To, entry.ToPort);
			for (const entry of data.Groups || []) this.Group(entry.Nodes, entry.Title, entry.Color);
		}
		Destroy() {
			this.ClosePalette();
			for (const connection of this._connections) connection.Disconnect();
			this._connections.length = 0;
			for (const node of [...this._heard.keys()]) this._forget(node);
		}
	}

	return Object.freeze({
		Registry,
		Graph,
		Runner,
		View,
		Manager,
		Icons: Service.IconNames(),
		Themes: Service.ThemeNames(),
		Domains: Service.Domains(),
		ImageKinds: () => Service.ImageKinds(),
	});
})
)js";
	}
}
