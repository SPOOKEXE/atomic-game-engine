--!strict
-- What stands in space round Aurelia: Khepri, its moon, and a belt of asteroids with small rocks between them.
--
-- The bodies stand still, and the sun is a direction. Each is ground like Aurelia's: seen whole, flown to, walked on
-- and dug through. None of them has a map: `Craters` makes them from their seed.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local WorldStreamingService = game:GetService("WorldStreamingService")

local PlanetTravel = require(script.Parent.PlanetTravel)

local PlanetSystem = {}

export type Body = {
	Name: string,
	-- Metres from the world's zero to its middle, and to its zero height.
	Middle: Vector3,
	Radius: number,
	Relief: number,
	Seed: number,
	Gravity: number,
	Craters: number,
	Temperature: number,
}

-- Seen from the low part of Aurelia's flight it stands a hand over the horizon ahead, three quarters full, and as
-- large as our own moon.
local KHEPRI = Vector3.new(-30750494, 43699042, -25620356)
-- 3,000 km over Khepri's ground, on the side where the sun is.
local BELT = KHEPRI + Vector3.new(2154000, -1218000, 2140000)

-- An asteroid's own pull would hold nobody. These have enough of it to walk, and to jump far.
local function rock(name: string, off: Vector3, radius: number, seed: number): Body
	return {
		Name = name,
		Middle = BELT + off,
		Radius = radius,
		Relief = radius * 0.2,
		Seed = seed,
		Gravity = 0.9,
		Craters = 1,
		Temperature = -110,
	}
end

PlanetSystem.Bodies = {
	{ Name = "Khepri", Middle = KHEPRI, Radius = 270000, Relief = 7000, Seed = 5, Gravity = 3.27, Craters = 1, Temperature = -110 },
	rock("Heka", Vector3.zero, 800, 9),
	rock("Bes", Vector3.new(9200, 1400, -5200), 250, 14),
	rock("Ihy", Vector3.new(-13800, -2100, 4300), 410, 22),
	rock("Mut", Vector3.new(27400, -3300, 6100), 620, 31),
	rock("Anhur", Vector3.new(-34500, 3900, -7700), 500, 47),
	rock("Neper", Vector3.new(51800, 2600, -3900), 330, 58),
} :: { Body }

-- Places worth a visit, by the name of their body. A biome of Aurelia is a place too: `PlanetBiomes` has those.
PlanetSystem.Places = {
	Aurelia = {
		{ Name = "Low orbit", Latitude = 6, Longitude = -52, Over = 260000, Heading = 20, Pitch = -22 },
		{ Name = "North pole", Latitude = 89.9, Longitude = 0, Over = 3, Heading = 180, Pitch = 0 },
	},
	Khepri = {
		{ Name = "Low orbit", Latitude = 30, Longitude = 6, Over = 60000, Heading = 20, Pitch = -28 },
		{ Name = "Ray crater", Latitude = 44.1, Longitude = 12.9, Over = 90, Heading = 0, Pitch = -7 },
		{ Name = "Terraces", Latitude = -7.7, Longitude = -13.6, Over = 120, Heading = 0, Pitch = -7 },
		{ Name = "Old basin", Latitude = 37.6, Longitude = 40.4, Over = 2, Heading = 0, Pitch = 0 },
		{ Name = "Lava plain", Latitude = 13.9, Longitude = 151.9, Over = 2, Heading = 300, Pitch = 0 },
		{ Name = "South pole", Latitude = -89.9, Longitude = 0, Over = 3, Heading = 0, Pitch = 0 },
	},
} :: { [string]: { PlanetTravel.Place } }
for index = 2, #PlanetSystem.Bodies do
	local body = PlanetSystem.Bodies[index]
	PlanetSystem.Places[body.Name] = {
		{ Name = "Over it", Latitude = 25, Longitude = -20, Over = body.Radius * 1.2, Heading = 180, Pitch = -58 },
		{ Name = "On its ground", Latitude = 4, Longitude = 12, Over = 1.8, Heading = 60, Pitch = -4 },
		{ Name = "Its far side", Latitude = -8, Longitude = 192, Over = 1.8, Heading = 200, Pitch = -4 },
	}
end

-- Grey dust in the climate that only they have. It lies over all the rows of Aurelia, whose ground is never as cold. The engine
-- makes it dark on old lava and pale round young craters.
local DUST = { Color = Color3.new(0.66, 0.67, 0.74), Rules = { MaximumTemperature = -80, TemperatureBlend = 4 } }
PlanetSystem.Layer = 13

-- Lays the bodies and their ground. On the server.
function PlanetSystem.Make(ground: Terrain)
	for _, body in PlanetSystem.Bodies do
		local planet = Instance.new("TerrainPlanet")
		planet.Name = body.Name
		planet.Position = body.Middle
		planet.Radius = body.Radius
		planet.Relief = body.Relief
		planet.Seed = body.Seed
		planet.Gravity = body.Gravity
		planet.Temperature = body.Temperature
		planet.Craters = body.Craters
		planet.HasSea = false
		planet.HasAir = false
		planet.Parent = ground
	end
	-- Without a free row of the ground the moons go without their dust, for the plants of Aurelia need theirs more.
	for _, other in ground:GetChildren() do
		if other:IsA("TerrainLayer") and (other :: TerrainLayer).Index == PlanetSystem.Layer then
			return
		end
	end
	local layer = Instance.new("TerrainLayer")
	layer.Name = "Moon dust"
	layer.Index = PlanetSystem.Layer
	layer.Color = DUST.Color
	layer.Roughness = 1
	layer.MaterialId = "demoassets/shared/image/ground/regolith.amat"
	layer.TileSize = 4.2
	for property, value in DUST.Rules :: { [string]: number } do
		(layer :: any)[property] = value
	end
	layer.Parent = ground
end

-- Lets players step out onto the ground of any body, at a latitude and a longitude of it, and back into flight, which nil
-- for a name asks for. Nobody has a body of their own before that. On the server.
function PlanetSystem.LetWalk(ground: Terrain, first: Vector3)
	Players.CharacterAutoLoads = false
	local spawn = Instance.new("SpawnLocation")
	spawn.Name = "Landing"
	spawn.Size = Vector3.new(4, 0.2, 4)
	spawn.Transparency = 1
	spawn.CanCollide = false
	spawn.Anchored = true
	spawn.Position = first
	spawn.Parent = workspace

	local walk = Instance.new("RemoteEvent")
	walk.Name = "PlanetWalk"
	walk.Parent = ReplicatedStorage
	walk.OnServerEvent:Connect(function(player: Player, name: any, latitude: any, longitude: any, heading: any)
		if name == nil then
			local character = player.Character
			if character ~= nil then
				character:Destroy()
			end
			return
		end
		local body = if type(name) == "string" then ground:FindFirstChild(name) else nil
		if body == nil or not body:IsA("TerrainPlanet") or type(latitude) ~= "number" or type(longitude) ~= "number" or type(heading) ~= "number" then
			return
		elseif not (math.abs(latitude) <= 90 and math.abs(longitude) <= 180 and math.abs(heading) <= 360) then
			return
		end
		local pose = PlanetTravel.Pose(ground, body :: TerrainPlanet, { Name = "", Latitude = latitude, Longitude = longitude, Over = 0.5, Heading = heading, Pitch = 0 }, 0)
		if pose ~= nil then
			spawn.CFrame = pose
			player:LoadCharacter()
		end
	end)
end

-- --- small rocks -------------------------------------------------------------

-- A ball of triangles with dents and corners.
local function lump(name: string, seed: number, parent: Instance): MeshPart
	local SIDE = 7
	local mesh = Instance.new("EditableMesh")
	mesh.Name = `{name} mesh`
	mesh.Parent = parent
	local ids: { [string]: number } = {}
	local ways: { [number]: Vector3 } = {}
	-- A cube blown up to a ball. Corners that two faces share are one vertex.
	local function corner(face: number, u: number, v: number): number
		local x, y = math.tan((u / SIDE - 0.5) * math.pi / 2), math.tan((v / SIDE - 0.5) * math.pi / 2)
		local side = if face % 2 == 0 then 1 else -1
		local axis = face // 2
		local way = (if axis == 0 then Vector3.new(side, x, y * side) elseif axis == 1 then Vector3.new(y * side, side, x) else Vector3.new(x, y * side, side)).Unit
		local key = string.format("%.3f %.3f %.3f", way.X + 0, way.Y + 0, way.Z + 0)
		local known = ids[key]
		if known ~= nil then
			return known
		end
		local at = way * 1.3 + Vector3.new(seed, seed * 3, seed * 7)
		local far = 0.5 * (0.74 + 0.5 * math.noise(at.X, at.Y, at.Z) + 0.2 * math.noise(at.X * 3, at.Y * 3, at.Z * 3))
		local id = mesh:AddVertex(way * far) :: number
		ids[key], ways[id] = id, way * far
		return id
	end
	local sums: { [number]: Vector3 } = {}
	for face = 0, 5 do
		for u = 0, SIDE - 1 do
			for v = 0, SIDE - 1 do
				local a, b, c, d = corner(face, u, v), corner(face, u + 1, v), corner(face, u + 1, v + 1), corner(face, u, v + 1)
				for _, three in { { a, b, c }, { a, c, d } } do
					local out = (ways[three[2]] - ways[three[1]]):Cross(ways[three[3]] - ways[three[1]])
					if out:Dot(ways[three[1]]) < 0 then
						three[2], three[3], out = three[3], three[2], -out
					end
					mesh:AddTriangle(three[1], three[2], three[3])
					for _, id in three do
						sums[id] = (sums[id] or Vector3.zero) + out
					end
				end
			end
		end
	end
	for id, sum in sums do
		mesh:SetVertexNormal(id, sum.Unit)
	end
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = mesh.ContentId
	part.Size = Vector3.one
	part.Color = Color3.fromRGB(96, 95, 93)
	part.Material = Enum.Material.Slate
	part.Anchored = true
	part.CanCollide = false
	part.CastShadow = false
	part.Parent = parent
	return part
end

-- Rocks of 1 to 50 m along the belt, only to look at, and the same for everybody. On a client: whoever makes a group is
-- the only one who may fill it, and nothing about it has to be sent.
function PlanetSystem.Strew(count: number): InstanceGroup
	local kinds = Instance.new("Folder")
	kinds.Name = "Belt rocks"
	kinds.Parent = game:GetService("ReplicatedStorage")
	local group = Instance.new("InstanceGroup")
	group.Name = "Belt rocks"
	group.CullDistance = 60000
	for index = 1, 3 do
		local mesh = Instance.new("InstanceMesh")
		mesh.Index = index
		mesh.Template = lump(`Rock {index}`, index * 11.7, kinds)
		mesh.ColorVariation = 0.25
		mesh.Parent = group
	end

	local random = Random.new(77)
	local points = buffer.create(count * 48)
	for index = 0, count - 1 do
		local at: Vector3
		-- Two of three keep near an asteroid, or nobody would meet any.
		if index % 3 == 0 then
			at = Vector3.new(random:NextNumber(-46000, 62000), 0, 0) + random:NextUnitVector3() * Vector3.new(9000, 4000, 9000) * random:NextNumber()
		else
			local body = PlanetSystem.Bodies[2 + index % (#PlanetSystem.Bodies - 1)]
			at = body.Middle - BELT + random:NextUnitVector3() * body.Radius * (1.5 + 9 * random:NextNumber() ^ 2)
		end
		-- Few are large.
		local size = 50 / (1 + 49 * random:NextNumber() ^ 0.45)
		local axis, half = random:NextUnitVector3(), random:NextNumber(0, math.pi / 2)
		local place = index * 48
		buffer.writef32(points, place, at.X)
		buffer.writef32(points, place + 4, at.Y)
		buffer.writef32(points, place + 8, at.Z)
		buffer.writef32(points, place + 12, axis.X * math.sin(half))
		buffer.writef32(points, place + 16, axis.Y * math.sin(half))
		buffer.writef32(points, place + 20, axis.Z * math.sin(half))
		for part = 0, 2 do
			buffer.writef32(points, place + 24 + part * 4, size * random:NextNumber(0.7, 1.2))
		end
		buffer.writeu32(points, place + 40, 1 + index % 3)
	end
	assert(group:SetPoints(points), "the rocks were refused")
	group.CFrame = CFrame.new(WorldStreamingService:FromAbsolute({ X = BELT.X, Y = BELT.Y, Z = BELT.Z }))
	group.Parent = workspace
	return group
end

return PlanetSystem
