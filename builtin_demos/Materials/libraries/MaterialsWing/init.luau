--!strict
-- The two rooms behind the doorways of Materials.luau, the polished floor of its hall and the
-- traced light in them all.
--
-- * The glass room: six balls that bend light from hardly to as much as a diamond, a block and a
--   lens of coloured glass, and a chart of metal and paint from smooth to rough.
-- * The room of levels: one stone ball with ever fewer triangles, textured and as wire, and one
--   that the engine itself draws coarser the farther it goes.
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local v = Vector3.new
local GLASS_ROOM, LEVEL_ROOM = v(-500, -200, 0), v(500, -200, 0)
local DOOR, DOOR_HEIGHT = 6, 7.5
local QUARTER = math.pi / 2

-- Lines along the edges of a mesh's triangles, whose texture coordinates count its squares.
local WIRE = [[
#version 450
layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec4 inColour;
layout(location = 4) in vec2 inTexCoord;
layout(location = 0) out vec4 outColour;

float line(float at) {
	float away = abs(fract(at - 0.5) - 0.5) / max(fwidth(at), 0.00001);
	return 1.0 - smoothstep(0.6, 1.6, away);
}

void main() {
	float wire = max(max(line(inTexCoord.x), line(inTexCoord.y)), line(inTexCoord.x + inTexCoord.y));
	float lit = 0.35 + 0.65 * max(dot(normalize(inNormal), normalize(vec3(-0.4, 0.7, 0.6))), 0.0);
	outColour = vec4(mix(inColour.rgb * 0.05, inColour.rgb * 1.6, wire) * lit, 1.0);
}
]]

-- @param stone  The material of the hall's orbs.
-- @param height The relief of that stone at a place of a ball, 0 to 1.
return function(demo: LuaSourceContainer, stone: Material, height: (number, number) -> number)
	local DemoSet = require((demo :: any).DemoSet)
	local set = DemoSet.New(workspace)

	Lighting.RaytraceProfile = Enum.RaytraceProfile.Quality
	Lighting.Brightness = 0.2
	Lighting.Ambient = Color3.fromRGB(12, 12, 18)
	Lighting.OutdoorAmbient = Color3.fromRGB(20, 20, 32)
	local sky = Lighting:FindFirstChildOfClass("SkyboxCompute")
	if sky ~= nil then
		local dusk = sky :: SkyboxCompute
		dusk.Shader = Enum.SkyboxComputeShader.Gradient
		dusk.ZenithColor = Color3.fromRGB(8, 10, 28)
		dusk.HorizonColor = Color3.fromRGB(92, 54, 58)
		dusk.GroundColor = Color3.fromRGB(12, 10, 14)
		dusk.SunSize = 0
	end
	local air = Lighting:FindFirstChildOfClass("AtmosphereProcedural")
	if air ~= nil then
		air:Destroy()
	end

	local POLISHED = set:Finish("Polished", 26, 0)
	local PLASTER = set:Finish("Plaster", 200, 0)
	local BRONZE = set:Finish("Bronze", 70, 255)

	local function sign(at: Vector3, text: string)
		local holder = set:Block("Sign", Vector3.one * 0.1, CFrame.new(at), Color3.new())
		holder.Visible = false
		holder.CanCollide = false
		local board = Instance.new("BillboardGui")
		board.Size = UDim2.fromOffset(150, 20)
		board.MaxDistance = 40
		board.Parent = holder
		local label = Instance.new("TextLabel")
		label.Size = UDim2.fromScale(1, 1)
		label.BackgroundTransparency = 1
		label.TextColor3 = Color3.fromRGB(230, 226, 216)
		label.TextSize = 13
		label.Text = text
		label.Parent = board
	end

	-- --- the hall -------------------------------------------------------------------

	set:Block("PolishedFloor", v(44, 0.06, 34), CFrame.new(0, 0.03, 6), Color3.fromRGB(44, 40, 42), POLISHED)
	for _, side in { -1, 1 } do
		for index = 0, 2 do
			set:Neon("FloorLine", v(0.12, 0.05, 9), CFrame.new(side * 15.4, 0.08, -2 + index * 10), if side < 0 then Color3.fromRGB(80, 170, 255) else Color3.fromRGB(255, 140, 60), 1.6)
		end
	end

	-- A room that is open to nothing but its doorway: `foot` stands in the doorway and looks in.
	local function room(at: Vector3, wide: number, deep: number, tall: number, wall: Color3)
		local middle = at + v(0, 0, -deep / 2)
		set:Block("RoomFloor", v(wide + 2, 1, deep + 2), CFrame.new(middle + v(0, -0.5, 0)), Color3.fromRGB(52, 50, 56), POLISHED)
		set:Block("RoomCeiling", v(wide + 2, 1, deep + 2), CFrame.new(middle + v(0, tall + 0.5, 0)), wall, PLASTER)
		for _, side in { -1, 1 } do
			set:Block("RoomSide", v(1, tall, deep + 2), CFrame.new(middle + v(side * (wide / 2 + 0.5), tall / 2, 0)), wall, PLASTER)
		end
		set:Block("RoomBack", v(wide, tall, 1), CFrame.new(at + v(0, tall / 2, -deep - 0.5)), wall, PLASTER)
		-- The wall the doorway is in stands behind it, so a body halfway through has room.
		set:Wall("RoomFront", Vector2.new(wide, tall), 0.4, CFrame.new(at + v(0, 0, 0.2)), wall, { { At = 0, Width = DOOR, Height = DOOR_HEIGHT } }, PLASTER)
		set:Block("RoomEnd", v(wide, tall, 0.4), CFrame.new(at + v(0, tall / 2, 3)), wall, PLASTER).CanCollide = false
	end

	local function doorway(name: string, foot: CFrame, at: Vector3, glow: Color3)
		for _, side in { -1, 1 } do
			set:Block("DoorPost", v(0.8, DOOR_HEIGHT + 0.8, 0.8), foot * CFrame.new(side * (DOOR / 2 + 0.4), DOOR_HEIGHT / 2 + 0.4, 0), Color3.fromRGB(150, 108, 66), BRONZE)
			set:Neon("DoorLine", v(0.12, DOOR_HEIGHT, 0.12), foot * CFrame.new(side * (DOOR / 2 + 0.06), DOOR_HEIGHT / 2, -0.45), glow, 1.6)
		end
		set:Block("DoorTop", v(DOOR, 0.8, 0.8), foot * CFrame.new(0, DOOR_HEIGHT + 0.4, 0), Color3.fromRGB(150, 108, 66), BRONZE)
		set:Doorway(name, foot, CFrame.new(at), DOOR, DOOR_HEIGHT)
	end
	-- Each looks at the visitor from the end of the orbs' row.
	doorway("GlassRoom", CFrame.lookAt(v(-15.5, 0, -1), v(-4, 0, 16)), GLASS_ROOM, Color3.fromRGB(90, 190, 255))
	doorway("LevelRoom", CFrame.lookAt(v(15.5, 0, -1), v(4, 0, 16)), LEVEL_ROOM, Color3.fromRGB(255, 160, 80))

	-- --- the glass room ---------------------------------------------------------------

	local function glass(x: number, y: number, z: number): Vector3
		return GLASS_ROOM + v(x, y, z)
	end
	room(GLASS_ROOM, 26, 24, 10, Color3.fromRGB(196, 192, 200))
	-- What the glass has to bend: a wall of coloured blocks with light between them.
	for column = 0, 12 do
		for row = 0, 4 do
			local hue = (column / 13 + row * 0.07) % 1
			set:Block("Tile", v(1.86, 1.86, 0.5 + (column * 7 + row * 5) % 4 * 0.25), CFrame.new(glass(-12 + column * 2, 1 + row * 2, -23.8)), Color3.fromHSV(hue, 0.75, 0.75), PLASTER)
		end
	end
	for index = 0, 3 do
		set:Neon("GlassLamp", v(24, 0.14, 0.2), CFrame.new(glass(0, 2 + index * 2, -23.5)), Color3.fromRGB(255, 236, 210), 3)
	end
	set:Neon("GlassSky", v(16, 0.2, 8), CFrame.new(glass(0, 9.8, -11)), Color3.fromRGB(255, 244, 230), 3)
	for index, bend in { 1.05, 1.2, 1.33, 1.5, 1.8, 2.4 } do
		local clear = set:Glass(`Glass{index}`, 2)
		clear.IndexOfRefraction = bend
		local x = -10 + (index - 1) * 4
		set:Block("GlassPlinth", v(2.2, 1.2, 2.2), CFrame.new(glass(x, 0.6, -13)), Color3.fromRGB(70, 66, 74), POLISHED)
		set:Ball("GlassBall", 3, glass(x, 2.7, -13), Color3.fromRGB(244, 250, 252), clear).CastShadow = false
		sign(glass(x, 4.8, -13), string.format("bends %.2f", bend))
	end
	local tinted = set:Glass("Tinted", 1.4)
	local turning: { Part } = {}
	for index, colour in { Color3.fromRGB(255, 96, 80), Color3.fromRGB(96, 230, 130), Color3.fromRGB(90, 140, 255) } do
		local block = set:Block("TintedGlass", v(1.2, 1.8, 1.2), CFrame.new(glass(-11 + index * 2.6, 1.1, -8.6)), colour, tinted)
		block.CastShadow = false
		turning[index] = block
	end
	-- Smooth to rough from left to right: gold, copper, steel and paint, each once as metal.
	for row, look in { { Color3.fromRGB(255, 196, 90), 255 }, { Color3.fromRGB(236, 130, 96), 255 }, { Color3.fromRGB(210, 40, 52), 0 } } do
		for column = 0, 5 do
			local finish = set:Finish(`Chart{row}{column}`, 8 + column * 46, look[2] :: number)
			set:Ball("ChartBall", 1.15, glass(3 + column * 1.5, 0.65 + (row - 1) * 1.25, -7 - (row - 1) * 1.1), look[1] :: Color3, finish)
		end
		if row > 1 then
			set:Block("ChartStep", v(9.4, 1.25 * (row - 1), 1.2), CFrame.new(glass(6.75, 1.25 * (row - 1) / 2, -7 - (row - 1) * 1.1)), Color3.fromRGB(70, 66, 74), POLISHED)
		end
	end

	-- --- the room of levels --------------------------------------------------------------

	local function level(x: number, y: number, z: number): Vector3
		return LEVEL_ROOM + v(x, y, z)
	end
	room(LEVEL_ROOM, 26, 40, 10, Color3.fromRGB(92, 84, 92))
	set:Neon("LevelSky", v(18, 0.2, 5), CFrame.new(level(0, 9.8, -8)), Color3.fromRGB(255, 226, 190), 5)
	set:Neon("LevelSky", v(18, 0.2, 3), CFrame.new(level(0, 9.8, -28)), Color3.fromRGB(150, 190, 255), 4)
	local key = Instance.new("SpotLight")
	key.Color = Color3.fromRGB(255, 214, 160)
	key.Brightness = 260
	key.Range = 30
	key.Angle = 100
	key.Face = Enum.NormalId.Front
	local keyAt = set:Block("LevelKey", v(0.2, 0.2, 0.2), CFrame.lookAt(level(-11, 8.6, -2), level(2, 2, -14)), Color3.new())
	keyAt.Visible = false
	key.Parent = keyAt

	local wire = Instance.new("ShaderScript")
	wire.Name = "LevelWire"
	wire.Source = WIRE
	wire.Parent = workspace
	local wired = Instance.new("Material")
	wired.Name = "LevelWire"
	wired.Shader = wire.Name
	wired.Parent = ReplicatedStorage

	-- A ball of the hall's stone with `rings` by `around` squares. With `counted` its texture
	-- coordinates count the squares, which is what the wire is drawn from.
	local function mesh(name: string, rings: number, around: number, counted: boolean): EditableMesh
		local made = Instance.new("EditableMesh")
		made.Name = name
		made.Parent = ReplicatedStorage
		local vertices, indices = {}, {}
		for ring = 0, rings do
			local down = ring / rings
			local theta = down * math.pi
			for step = 0, around do
				local round = step / around
				local phi = round * math.pi * 2
				local way = v(math.sin(theta) * math.cos(phi), math.cos(theta), math.sin(theta) * math.sin(phi))
				table.insert(vertices, {
					Position = way * (2.75 + (height(round, down) - 0.5) * 0.24),
					Normal = way,
					UV = if counted then Vector2.new(step, ring) else Vector2.new(round, down),
				})
			end
		end
		for ring = 0, rings - 1 do
			for step = 0, around - 1 do
				local a = ring * (around + 1) + step
				local c = a + around + 1
				for _, corner in { a, a + 1, c, a + 1, c + 1, c } do
					table.insert(indices, corner)
				end
			end
		end
		assert(made:SetGeometry(vertices, indices), `{name} was refused`)
		return made
	end
	local balls: { MeshPart } = {}
	local function ball(shape: EditableMesh, at: Vector3, colour: Color3, material: Material): MeshPart
		local part = Instance.new("MeshPart")
		part.Name = shape.Name
		part.Anchored = true
		part.MeshId = shape.ContentId
		part.Size = Vector3.one * 3.6
		part.Position = at
		part.Color = colour
		part.MaterialInstance = material
		part.AutoLodEnabled = false
		part.Parent = workspace
		table.insert(balls, part)
		return part
	end
	local TINTS = { Color3.fromRGB(120, 230, 255), Color3.fromRGB(130, 255, 150), Color3.fromRGB(255, 220, 90), Color3.fromRGB(255, 120, 100) }
	for index = 0, 3 do
		local rings, around = 84 // 2 ^ index, 112 // 2 ^ index
		local x = -8.4 + index * 5.6
		set:Block("LevelPlinth", v(3, 0.8, 3), CFrame.new(level(x, 0.4, -9)), Color3.fromRGB(60, 56, 62), POLISHED)
		set:Block("LevelPlinth", v(3, 4.4, 3), CFrame.new(level(x, 2.2, -14.5)), Color3.fromRGB(60, 56, 62), POLISHED)
		ball(mesh(`LevelWire{index}`, rings, around, true), level(x, 2.6, -9), TINTS[index + 1], wired)
		local solid = ball(mesh(`LevelStone{index}`, rings, around, false), level(x, 6.2, -14.5), Color3.new(1, 1, 1), stone)
		solid.EmissiveTint = Color3.new(1, 1, 1)
		solid.EmissiveStrength = 2.2
		sign(level(x, 4.75, -9), `level {index}, {rings * around * 2} triangles`)
	end

	-- The one the engine thins by itself, on a rail to the far end of the room and back.
	local travelling = ball(mesh("LevelTraveller", 84, 112, false), level(0, 2.2, -20), Color3.new(1, 1, 1), stone)
	travelling.AutoLodEnabled = true
	set:Neon("Rail", v(0.3, 0.06, 20), CFrame.new(level(0, 0.05, -28)), Color3.fromRGB(255, 150, 70), 1.4)

	local seconds = 0
	RunService.Heartbeat:Connect(function(passed: number)
		seconds += math.clamp(passed, 0, 0.1)
		for index, part in balls do
			part.CFrame = CFrame.new(part.Position) * CFrame.Angles(0, seconds * 0.25, 0)
		end
		travelling.CFrame = CFrame.new(level(0, 2.2, -27.5 + 8.5 * math.cos(seconds * 0.5))) * CFrame.Angles(seconds * 0.4, 0, 0)
		for index, block in turning do
			block.CFrame = CFrame.new(block.Position) * CFrame.Angles(0, seconds * 0.4 + index, 0)
		end
	end)
end
