-- Runs the cockpit's modules outside the engine and writes the meshes they make and where the parts lie with the driver
-- at the wheel: lune run dump.luau <out folder> <builtin_demos/Rally/libraries/RallyCockpit>
local r = require("@lune/roblox")
local luau = require("@lune/luau")
local fs = require("@lune/fs")
local serde = require("@lune/serde")
local process = require("@lune/process")
local out, lib = process.args[1], process.args[2]

local made, methods = {}, {}
function methods:SetGeometryFromBuffer(layout, bytes, order)
	self.Layout, self.BytesOf, self.Order = layout, bytes, order
	return true
end
for _, name in { "SetVertexStreamFromBuffer", "SetMaterialParameter", "SetMaterialTexture", "SetBones", "IsA" } do
	methods[name] = function()
		return true
	end
end
function methods:FromBuffer(pixels)
	self.Pixels = pixels
	return true
end
function methods:Resize(width, height)
	self.Width, self.Height = width, height
end
-- No pack out here, so the cockpit shows the hands and arms of its own.
function methods:GetMeshSize()
	return r.Vector3.zero
end
for _, name in { "SetAttribute", "GetAttribute", "Destroy" } do
	methods[name] = function() end
end
function methods:FindFirstChild(name)
	for _, one in made do
		if rawget(one, "Parent") == self and one.Name == name then
			return one
		end
	end
	return nil
end
function methods:BulkMoveTo(parts, places)
	for index, part in parts do
		part.CFrame = places[index]
	end
end
local Mock = {
	new = function(class)
		local one = setmetatable({ ClassName = class, ContentId = `id{#made}`, CFrame = r.CFrame.new() }, { __index = methods })
		table.insert(made, one)
		return one
	end,
}
local world = Mock.new("Workspace")

-- In the engine a `Vector3` is the VM's own vector. Here it is an object of its own, so the functions take both.
local vectors = table.clone(vector)
for name, own in {
	cross = function(a, b)
		return a:Cross(b)
	end,
	dot = function(a, b)
		return a:Dot(b)
	end,
	lerp = function(a, b, share)
		return a:Lerp(b, share)
	end,
	normalize = function(a)
		return a.Unit
	end,
	magnitude = function(a)
		return a.Magnitude
	end,
} do
	local native = vector[name]
	vectors[name] = function(a, ...)
		return (if type(a) == "vector" then native else own)(a, ...)
	end
end

local env = {
	Vector3 = r.Vector3, Vector2 = r.Vector2, CFrame = r.CFrame, Color3 = r.Color3, vector = vectors,
	Instance = Mock, workspace = world, math = math, table = table, buffer = buffer, string = string, bit32 = bit32, os = os,
	print = print, assert = assert, setmetatable = setmetatable, getmetatable = getmetatable, typeof = typeof, type = type,
	tostring = tostring, tonumber = tonumber, error = error, select = select, pcall = pcall,
	Enum = setmetatable({}, { __index = function() return setmetatable({}, { __index = function(_, name) return name end }) end }),
	task = { spawn = function(run, ...) run(...) end, wait = function() end },
	game = { GetService = function() return setmetatable({}, { __index = methods }) end },
}
-- What the mirror shows is no shape, so it gets a wood without a road.
local cache = {
	Woods = {
		Look = function()
			return { Back = { Min = r.Vector2.one, Max = r.Vector2.zero }, Fore = r.Vector2.one, Place = r.Vector3.zero }
		end,
	},
}
local function Import(name)
	if cache[name] == nil then
		local folder = string.match(name, "^(.*/)") or ""
		local libraries = {
			FindFirstChild = function() return nil end,
			RallyShared = { Types = { Path = "" }, Pace = { Path = "../RallyShared/Pace" }, Ask = { Path = "../RallyShared/Ask" } },
			RallyBody = { Shape = { Path = "../RallyBody/Shape" }, Woods = { Path = "Woods" } },
			RallyDrive = { Vehicle = { Path = "../RallyDrive/Vehicle" } },
		}
		local own = setmetatable({}, { __index = env })
		own.script = { Parent = setmetatable({ Parent = libraries }, { __index = function(_, key) return { Path = folder .. key } end }) }
		own.require = function(node) return if node.Path == "" then {} else Import(node.Path) end
		local code = luau.compile(fs.readFile(`{lib}/{name}.luau`), { optimizationLevel = 2 })
		cache[name] = luau.load(code, { debugName = name, environment = own, injectGlobals = false, codegenEnabled = true })()
	end
	return cache[name]
end

local cockpit = Import("Cockpit").new(world)
local state = {
	Frame = r.CFrame.new(), Velocity = r.Vector3.new(0, 0, -25), Speed = 25, Rpm = 5200, MaxRpm = 7600, Gear = 3, SinceShift = 3,
	Throttle = 1, Brake = 0, Handbrake = false, Steer = 0, Drift = 0, Along = 100, Aside = 0, Wheels = {}, View = "Cockpit",
	Seconds = 0.9, Resets = 0,
}
-- The mirror's glass takes no baked light and shades nothing.
local function Nothing() end
cockpit.Mirror = { Show = Nothing, Step = Nothing, Draw = Nothing }
for _ = 1, 90 do
	cockpit:Step(state, 1 / 60)
	cockpit:Draw(state, 1 / 60)
end
local meshes, parts = {}, {}
for _, one in made do
	meshes[one.ContentId] = one
	if one.Pixels then
		fs.writeFile(`{out}/letters.img`, one.Pixels)
		fs.writeFile(`{out}/letters.json`, serde.encode("json", { W = one.Width, H = one.Height }))
	end
end
for _, one in made do
	local mesh = one.MeshId and meshes[one.MeshId]
	if mesh and one.Name ~= "Mirror" then
		-- What moves is drawn by a bone that has the slot's frame; the part itself stays at the car's origin.
		local slot = string.match(one.Name, "^Piece(%d+)$")
		local place = if slot then cockpit.Frames[tonumber(slot)] else one.CFrame
		fs.writeFile(`{out}/{one.Name}.vtx`, mesh.BytesOf)
		fs.writeFile(`{out}/{one.Name}.idx`, mesh.Order)
		table.insert(parts, { Name = one.Name, At = { place:GetComponents() } })
	end
end
fs.writeFile(`{out}/parts.json`, serde.encode("json", parts))
