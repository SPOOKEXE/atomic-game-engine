--!strict
-- The night field of the source, `NightLighting.tscn` and its shaders: a deep blue sky with
-- faint stars, a small moon, two lines of ridges in the haze and grass in the moonlight.
-- Its colours are written there as a screen shows them, and here as light.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Field = {}

local function Lit(red: number, green: number, blue: number): Color3
	return Color3.new(red ^ 2.2, green ^ 2.2, blue ^ 2.2)
end
local ZENITH, HORIZON = Lit(0.040, 0.059, 0.101), Lit(0.152, 0.198, 0.270)
-- The sky here clears more slowly from the horizon up than the source's, so it starts darker.
local HAZE = HORIZON:Lerp(ZENITH, 0.7)
-- Up and to the left of the bursts from where one starts to watch.
Field.Moon = Vector3.new(-0.60, 0.50, -0.80).Unit

function Field.Sky()
	-- The one light in the sky is the moon, so the clock and the latitude put it there.
	local hour = math.asin(Field.Moon.X)
	Lighting.ClockTime = 12 + math.deg(hour) / 15
	Lighting.GeographicLatitude = math.deg(math.atan2(Field.Moon.Z, Field.Moon.Y))
	Lighting.Brightness = 0.35
	Lighting.Ambient = Lit(0.34, 0.43, 0.6):Lerp(Color3.new(), 0.77)
	Lighting.OutdoorAmbient = Lighting.Ambient

	local sky = Instance.new("SkyboxCompute")
	sky.Name = "NightSky"
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = ZENITH
	sky.HorizonColor = HAZE
	sky.GroundColor = Lit(0.05, 0.06, 0.08)
	sky.SunSize = 0
	sky.Parent = Lighting

	local stars = Instance.new("StarsEffect")
	stars.Name = "NightStars"
	stars.Density = 0.035
	stars.Size = 0.8
	stars.Brightness = 0.3
	stars.ColorVariation = 0.4
	stars.HorizonFade = 0.3
	stars.Twinkle = 0.3
	stars.Seed = 23
	stars.Parent = Lighting

	-- Only stars spill over. Their sparks are brighter than white too, but there are so many
	-- close to a star that it would glow in their colour and not in its own.
	local bloom = Instance.new("BloomEffect")
	bloom.Name = "Glare"
	bloom.Threshold = 5
	bloom.Intensity = 0.5
	bloom.Radius = 12
	bloom.Parent = Lighting
end

local function Plain(name: string, size: Vector3, at: CFrame, colour: Color3, mesh: string): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = mesh
	part.Anchored = true
	part.CanCollide = false
	part.CastShadow = false
	part.Size = size
	part.CFrame = at
	part.Color = colour
	return part
end

local function Mesh(name: string, corners: { any }, order: { number }): MeshPart
	local low: Vector3 = Vector3.one * math.huge
	local high: Vector3 = -low
	for _, corner in corners do
		low = low:Min(corner.Position)
		high = high:Max(corner.Position)
	end
	local middle = (low + high) / 2
	for _, corner in corners do
		corner.Position -= middle
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	assert(mesh:SetGeometry(corners, order), `{name}: the geometry was refused`)
	return Plain(name, high - low, CFrame.new(middle), Color3.new(), mesh.ContentId)
end

-- One line of hills all round, whose tops stand at these heights above the horizon.
local function Ridge(name: string, away: number, shade: Color3, top: (number) -> number)
	local STEPS = 720
	local corners, order = {}, {}
	for step = 0, STEPS do
		local heading = step / STEPS * 2 * math.pi
		local out = Vector3.new(math.sin(heading), 0, math.cos(heading))
		table.insert(corners, { Position = out * away - Vector3.new(0, 12, 0), Normal = -out })
		table.insert(corners, { Position = out * away + Vector3.new(0, top(heading) * away, 0), Normal = -out })
		if step > 0 then
			local at = step * 2
			for _, corner in { at - 2, at - 1, at, at, at - 1, at + 1 } do
				table.insert(order, corner)
			end
		end
	end
	local part = Mesh(name, corners, order)
	part.EmissiveTint = shade
	part.EmissiveStrength = 1
	part.Parent = workspace
end

function Field.Land()
	local HALF = 1000
	local corners = {}
	for _, corner in { { -1, -1 }, { -1, 1 }, { 1, -1 }, { 1, 1 } } do
		table.insert(corners, {
			Position = Vector3.new(corner[1] * HALF, 0, corner[2] * HALF),
			Normal = Vector3.yAxis,
			UV = Vector2.new(corner[1], corner[2]) * HALF / 5,
		})
	end
	table.insert(corners, { Position = Vector3.new(-HALF, -1, 0), Normal = -Vector3.xAxis, UV = Vector2.zero })
	local ground = Mesh("Ground", corners, { 0, 1, 2, 2, 1, 3, 1, 0, 4 })
	ground.CanCollide = true
	ground.Color = Color3.new(0.8, 0.85, 0.7)
	local grass = Instance.new("Material")
	grass.Name = "Grass"
	grass.MaterialId = "demoassets/shared/image/ground/meadow.amat"
	grass.Parent = ground
	ground.Parent = workspace

	local air = HAZE
	Ridge("FarRidge", 940, air:Lerp(Color3.new(), 0.3), function(heading)
		return 0.036 + math.sin(heading * 7 + 1.8) * 0.012 + math.sin(heading * 17 - 1.2) * 0.005 + math.sin(heading * 29) * 0.002
	end)
	Ridge("NearRidge", 860, air:Lerp(Color3.new(), 0.62), function(heading)
		return 0.017 + math.sin(heading * 11 + 0.5) * 0.008 + math.sin(heading * 27) * 0.003 + math.sin(heading * 83 + 0.4) * 0.0017
	end)
end

-- The moon with its halo is one picture, on a particle that outlives the show.
function Field.MoonRise()
	local AWAY, WIDE, SIDE = 350, 64, 256
	local image = Instance.new("EditableImage")
	image.Name = "Moon"
	image.Parent = ReplicatedStorage
	assert(image:Resize(SIDE, SIDE), "the moon's size was refused")
	local pixels = buffer.create(SIDE * SIDE * 4)
	for y = 0, SIDE - 1 do
		for x = 0, SIDE - 1 do
			local u, v = (x + 0.5) / SIDE * 2 - 1, (y + 0.5) / SIDE * 2 - 1
			local radius = math.sqrt(u * u + v * v)
			local apart = radius * WIDE / 2 / AWAY
			local disc = 1 - math.clamp((apart - 0.0041) / 0.0012, 0, 1)
			-- Its dark plains, too small to tell apart but not to miss.
			disc *= 0.86 + 0.3 * math.noise(u * 60 + 4, v * 60, 2)
			local halo = (math.exp(-apart * 26) * 0.074 + math.exp(-apart * 80) * 0.13) * math.clamp((1 - radius) * 2, 0, 1)
			local shade = math.round(math.sqrt(math.clamp(disc * 0.8 + halo, 0, 1)) * 255)
			buffer.fill(pixels, (y * SIDE + x) * 4, shade, 4)
		end
	end
	assert(image:FromBuffer(pixels), "the moon's pixels were refused")

	local stand = Plain("Moon", Vector3.one * 0.01, CFrame.new(Field.Moon * AWAY), Color3.new(), "engine.Cube")
	stand.Transparency = 1
	stand.Parent = workspace
	local moon = Instance.new("ParticleEmitter")
	moon.Name = "MoonDisc"
	moon.Texture = image.ContentId
	moon.Additive = true
	moon.LightEmission = 1
	moon.LightInfluence = 0
	moon.Color = ColorSequence.new(Color3.new(0.72, 0.8, 1))
	moon.Size = NumberSequence.new(WIDE)
	moon.Speed = NumberRange.new(0)
	moon.Lifetime = NumberRange.new(1e5)
	moon.Rate = 1e-5
	moon.Parent = stand
end

-- Three mortars in the grass. `place` is where the middle one stands.
Field.Mouths = { Vector3.new(-9, 1.5, 0), Vector3.new(0, 1.5, 0), Vector3.new(9, 1.5, 0) }
function Field.Rack(place: Vector3): Part
	local rack = Instance.new("Part")
	rack.Name = "Rack"
	rack.Anchored = true
	rack.CanCollide = false
	rack.CanQuery = false
	rack.CastShadow = false
	rack.Transparency = 1
	rack.Size = Vector3.one
	rack.Position = place
	for index, mouth in Field.Mouths do
		local tube = Plain(`Mortar{index}`, Vector3.new(0.55, 1.5, 0.55), CFrame.new(place + mouth - Vector3.new(0, 0.75, 0)), Color3.new(0.05, 0.05, 0.055), "engine.Cylinder")
		tube.Parent = rack
		local box = Plain(`Crate{index}`, Vector3.new(1.5, 0.7, 1.1), CFrame.new(place + mouth - Vector3.new(0, 1.15, 0)), Color3.new(0.13, 0.095, 0.06), "engine.Cube")
		box.Parent = rack
	end
	rack.Parent = workspace
	return rack
end

-- The size chart beside the mortars: how high each shell goes and how wide it opens, all to
-- one scale. A row is a name, how high and how wide in metres.
function Field.Board(rack: BasePart, rows: { { Name: string, High: number, Wide: number } })
	local WIDE, ROW, HEAD = 5.2, 0.2, 0.3
	local tall = HEAD + ROW * #rows + 0.1
	local board = Plain("SizeChart", Vector3.new(WIDE, tall, 0.08), CFrame.new(rack.Position + Vector3.new(-16, 0.7 + tall / 2, 2)) * CFrame.Angles(0, math.rad(14), 0), Color3.new(0.02, 0.02, 0.022), "engine.Cube")
	board.Parent = rack
	for side = -1, 1, 2 do
		local post = Plain("Post", Vector3.new(0.12, 0.8 + tall, 0.12), board.CFrame * CFrame.new(side * WIDE * 0.42, -0.4, -0.1), Color3.new(0.13, 0.095, 0.06), "engine.Cube")
		post.Parent = rack
	end
	local PIXELS = 160
	local face = Instance.new("SurfaceGui")
	face.Name = "Chart"
	face.Adornee = board
	face.Face = Enum.NormalId.Back
	face.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
	face.PixelsPerStud = PIXELS
	face.LightInfluence = 0
	face.Parent = board
	local function Text(text: string, x: number, y: number, wide: number, shade: number)
		local label = Instance.new("TextLabel")
		label.BackgroundTransparency = 1
		label.Position = UDim2.fromOffset(x * PIXELS, y * PIXELS)
		label.Size = UDim2.fromOffset(wide * PIXELS, ROW * PIXELS)
		label.TextColor3 = Color3.new(shade, shade, shade)
		label.TextSize = 20
		label.TextXAlignment = Enum.TextXAlignment.Left
		label.Text = text
		label.Parent = face
	end
	local function Bar(x: number, y: number, wide: number, tint: Color3)
		local bar = Instance.new("Frame")
		bar.BorderSizePixel = 0
		bar.BackgroundColor3 = tint
		bar.Position = UDim2.fromOffset(x * PIXELS, y * PIXELS)
		bar.Size = UDim2.fromOffset(math.max(wide * PIXELS, 1), 4)
		bar.Parent = face
	end
	local most = 1
	for _, row in rows do
		most = math.max(most, row.High, row.Wide)
	end
	local HIGH_AT, WIDE_AT, SPAN = 2, 3.65, 0.95
	Text("shell", 0.12, 0.06, 1.8, 0.3)
	Text("height, m", HIGH_AT, 0.06, 1.5, 0.3)
	Text("width, m", WIDE_AT, 0.06, 1.5, 0.3)
	for index, row in rows do
		local y = HEAD + ROW * (index - 1)
		Text(`{index}  {row.Name}`, 0.12, y, 1.9, 0.55)
		for _, column in { { HIGH_AT, row.High }, { WIDE_AT, row.Wide } } do
			Bar(column[1], y + ROW * 0.5, SPAN * column[2] / most, Color3.new(0.5, 0.31, 0.12))
			Text(string.format("%3.0f", column[2]), column[1] + SPAN + 0.08, y, 0.4, 0.55)
		end
	end
end

return Field
