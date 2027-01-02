-- Builds the car outside the engine and writes its meshes as text for shade.py:
-- lune run dump.luau <out.txt> <builtin_demos/Rally/libraries>
local fs, luau, process = require("@lune/fs"), require("@lune/luau"), require("@lune/process")
local out, libraries = process.args[1], process.args[2]
local Color3 = {
	new = function(r, g, b)
		return { R = r, G = g, B = b }
	end,
}
local Vector3 = { new = vector.create, zero = vector.zero }

-- The sizes of the wheels are read from the driving's module as they stand there.
local vehicle = fs.readFile(libraries .. "/RallyDrive/Vehicle.luau")
local function figure(name)
	return tonumber(string.match(vehicle, "Vehicle%." .. name .. " = ([%d%.]+)"))
end
local loaded = {
	Vehicle = { WheelBase = figure("WheelBase"), Track = figure("Track"), WheelRadius = figure("WheelRadius") },
}
local script = {}
script.Parent = setmetatable({ Parent = { RallyDrive = { Vehicle = "Vehicle" } } }, {
	__index = function(_, name)
		return name
	end,
})
local function load(name)
	if loaded[name] == nil then
		loaded[name] = luau.load(luau.compile(fs.readFile(`{libraries}/RallyBody/{name}.luau`)), {
			debugName = name,
			environment = { Color3 = Color3, Vector3 = Vector3, script = script, require = load },
			injectGlobals = true,
		})()
	end
	return loaded[name]
end

local parts = load("Build").Meshes()
for name, mesh in load("Wheel").Meshes() do
	parts["Wheel" .. name] = mesh
end
local lines = {}
for name, mesh in parts do
	table.insert(lines, `mesh {name} {#mesh.Positions} {#mesh.Triangles // 3}`)
	for index, at in mesh.Positions do
		local normal = mesh.Normals[index]
		table.insert(lines, string.format("%.5f %.5f %.5f %.4f %.4f %.4f", at.x, at.y, at.z, normal.x, normal.y, normal.z))
	end
	for index = 1, #mesh.Triangles, 3 do
		table.insert(lines, `{mesh.Triangles[index]} {mesh.Triangles[index + 1]} {mesh.Triangles[index + 2]}`)
	end
end
fs.writeFile(out, table.concat(lines, "\n"))
