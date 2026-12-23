--!strict
-- Interface Effects: a reward screen over a dusk hall, all its motion made by
-- `ParticleEmitter2D`s in the interface tree.
--
-- Features:
-- - The prize card: twinkles from a flipbook born along the card's rounded border,
--   light rays that point the way they fly, and confetti that falls and tumbles.
-- - A fuse: sparks and smoke at the end of a bar that burns down.
-- - Two ability slots: a ring that draws specks in while it charges, and one that
--   throws them out when it is ready.
-- - A window of snow, clipped by its frame, behind its title and in front of
--   its hills by `ZIndex`.
-- - A quill that writes in ink: `BlendMode` Multiply, one drop for every few pixels.
-- - A coin that flies to the counter and leaves a trail, and a burst where it lands.
-- - A `SurfaceGui` banner in the hall with embers on it, and a `BillboardGui` flame.
--
-- Run it with `client --script InterfaceEffects.luau`.
--
-- The emitters are made here, as they would be in Studio, and the bursts and the
-- moving parts are timed in `client/DemoCameras/InterfaceEffects.client.luau`.

local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local NIGHT = Color3.fromRGB(14, 16, 26)
local PANEL = Color3.fromRGB(24, 27, 40)
local LINE = Color3.fromRGB(66, 72, 98)
local GOLD = Color3.fromRGB(255, 196, 92)
local AZURE = Color3.fromRGB(96, 190, 255)
local ROSE = Color3.fromRGB(255, 104, 128)
local PAPER = Color3.fromRGB(236, 224, 196)
local WHITE = Color3.new(1, 1, 1)
local MUTED = Color3.fromRGB(158, 164, 188)

-- --- the hall ----------------------------------------------------------------

Lighting.ClockTime = 18.1
Lighting.Brightness = 0.7
Lighting.Ambient = Color3.fromRGB(20, 20, 32)
Lighting.OutdoorAmbient = Color3.fromRGB(46, 48, 74)

local sky = Instance.new("SkyboxCompute")
sky.Name = "HallSky"
sky.Seed = 11
sky.ZenithColor = Color3.fromRGB(22, 26, 58)
sky.HorizonColor = Color3.fromRGB(146, 92, 96)
sky.Parent = Lighting

local function block(name: string, size: Vector3, frame: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

block("Floor", Vector3.new(60, 1, 40), CFrame.new(0, -0.5, -8), Color3.fromRGB(58, 54, 66))
block("Wall", Vector3.new(60, 12, 1), CFrame.new(0, 6, -14), Color3.fromRGB(70, 64, 80))
for index = -3, 3 do
	block("Column", Vector3.new(1.4, 12, 1.4), CFrame.new(index * 7, 6, -12.6), Color3.fromRGB(88, 80, 98))
end
block("BannerBoard", Vector3.new(5, 7, 0.3), CFrame.new(-7.4, 4.6, -7) * CFrame.Angles(0, 0.35, 0), Color3.fromRGB(40, 24, 32))
local brazier = block("Brazier", Vector3.new(1, 2.4, 1), CFrame.new(5, 1.2, -6.5), Color3.fromRGB(52, 48, 56))
local flame = Instance.new("PointLight")
flame.Color = Color3.fromRGB(255, 150, 70)
flame.Range = 16
flame.Brightness = 2.4
flame.Parent = brazier

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "HallCamera")
demoCamera:SetAttribute("FieldOfView", 55)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 4, 8), Vector3.new(0, 4.2, -8)))

-- --- pictures ----------------------------------------------------------------

-- White, with the alpha `texel` gives for a place from -1 to 1 each way.
local function picture(name: string, side: number, texel: (number, number) -> number): string
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	assert(image:Resize(side, side), `{name} size was refused`)
	local pixels = buffer.create(side * side * 4)
	for y = 0, side - 1 do
		for x = 0, side - 1 do
			local at = (y * side + x) * 4
			buffer.fill(pixels, at, 255, 3)
			local alpha = texel((x + 0.5) / side * 2 - 1, (y + 0.5) / side * 2 - 1)
			buffer.writeu8(pixels, at + 3, math.clamp(alpha, 0, 1) * 255 // 1)
		end
	end
	assert(image:FromBuffer(pixels), `{name} pixels were refused`)
	return image.ContentId
end

-- Sixteen frames of a four-pointed star that opens, turns a little and closes.
local twinkle = picture("Twinkle", 256, function(u: number, v: number)
	local column, row = math.floor((u + 1) * 2), math.floor((v + 1) * 2)
	local age = (row * 4 + column + 0.5) / 16
	local x, y = ((u + 1) * 2 - column) * 2 - 1, ((v + 1) * 2 - row) * 2 - 1
	local turn = age * 0.8
	x, y = x * math.cos(turn) - y * math.sin(turn), x * math.sin(turn) + y * math.cos(turn)
	local open = math.sin(age * math.pi)
	local points = (open * 0.012) / (math.abs(x * y) + 0.012)
	local fade = math.clamp(1 - math.sqrt(x * x + y * y) / math.max(open * 0.95, 0.01), 0, 1)
	return points * fade * 1.6 + math.clamp(1 - math.sqrt(x * x + y * y) * 4 / math.max(open, 0.01), 0, 1)
end)
-- A streak, thin at both ends and brightest in front.
local streak = picture("Streak", 64, function(u: number, v: number)
	local along = (1 - v) / 2
	local width = 0.5 * math.sin(along ^ 1.6 * math.pi)
	return math.clamp(1 - math.abs(u) / math.max(width, 0.01), 0, 1) ^ 1.5 * along
end)
local smoke = picture("Smoke", 64, function(u: number, v: number)
	local lumps = 0.16 * math.noise(u * 2.3 + 7, v * 2.3, 1) + 0.1 * math.noise(u * 5, v * 5 + 3, 2)
	return math.clamp(1 - math.sqrt(u * u + v * v) * 1.08 + lumps, 0, 1) ^ 1.3 * 0.8
end)
-- The prize: a cut stone seen from in front.
local gem = picture("Gem", 128, function(u: number, v: number)
	local x, y = math.abs(u), v
	local top, waist = -0.55, -0.12
	if y < top or y > 0.92 then
		return 0
	end
	local half = if y < waist
		then 0.52 + (y - top) / (waist - top) * 0.36
		else 0.88 * (0.92 - y) / (0.92 - waist)
	if x > half then
		return 0
	end
	local facet = if y < waist
		then (if x < 0.3 then 0.95 else 0.72)
		else (if x < half * 0.4 then 0.82 elseif u < 0 then 0.6 else 0.46)
	return if math.abs(y - waist) < 0.02 then 1 else facet
end)

-- --- the interface -----------------------------------------------------------

-- `Interface.luau` says why the live copy goes to the player who is here already.
local localPlayer = Players.LocalPlayer
local hudParent: Instance = if localPlayer
	then localPlayer:FindFirstChild("PlayerGui") :: Instance
	else game:GetService("StarterGui")

local screen = Instance.new("ScreenGui")
screen.Name = "RewardScreen"
screen.Parent = hudParent

local function frame(
	name: string, parent: Instance, position: UDim2, size: UDim2, colour: Color3, radius: number?
): Frame
	local made = Instance.new("Frame")
	made.Name = name
	made.Position = position
	made.Size = size
	made.BackgroundColor3 = colour
	made.BorderSizePixel = 0
	made.Parent = parent
	if radius then
		local corner = Instance.new("UICorner")
		corner.CornerRadius = UDim.new(0, radius)
		corner.Parent = made
	end
	return made
end

local function outline(parent: Instance, colour: Color3, thickness: number)
	local stroke = Instance.new("UIStroke")
	stroke.Color = colour
	stroke.Thickness = thickness
	stroke.Parent = parent
end

local function label(
	name: string, parent: Instance, position: UDim2, size: UDim2, text: string, colour: Color3, height: number
): TextLabel
	local made = Instance.new("TextLabel")
	made.Name = name
	made.Position = position
	made.Size = size
	made.BackgroundTransparency = 1
	made.Text = text
	made.TextColor3 = colour
	made.TextSize = height
	made.ZIndex = 4
	made.Parent = parent
	return made
end

local function emitter(name: string, parent: Instance): ParticleEmitter2D
	local made = Instance.new("ParticleEmitter2D")
	made.Name = name
	made.Parent = parent
	return made
end

-- Points of a value over a particle's life, as `{ when, value }`.
local function curve(points: { { number } }): NumberSequence
	local keys = {}
	for _, point in points do
		table.insert(keys, NumberSequenceKeypoint.new(point[1], point[2]))
	end
	return NumberSequence.new(keys)
end
local function blend(from: Color3, to: Color3): ColorSequence
	return ColorSequence.new(from, to)
end
local FADE = curve({ { 0, 0 }, { 0.6, 0.15 }, { 1, 1 } })
local SWELL = curve({ { 0, 1 }, { 0.25, 0.2 }, { 0.7, 0.4 }, { 1, 1 } })

local shade = frame("Shade", screen, UDim2.new(), UDim2.new(1, 0, 1, 0), NIGHT)
shade.BackgroundTransparency = 0.86
-- Dust in the air, under everything that is drawn later.
local motes = emitter("Motes", shade)
motes.Shape = Enum.ParticleEmitter2DShape.Rectangle
motes.BlendMode = Enum.ParticleBlendMode.Additive
motes.Color = ColorSequence.new(Color3.fromRGB(120, 130, 190))
motes.Size = NumberSequence.new(5)
motes.Transparency = curve({ { 0, 1 }, { 0.3, 0.55 }, { 0.7, 0.55 }, { 1, 1 } })
motes.Lifetime = NumberRange.new(5, 9)
motes.Speed = NumberRange.new(6, 16)
motes.Spread = 40
motes.NoiseStrength = 14
motes.NoiseFrequency = 0.4
motes.Rate = 9

-- The prize card.
local card = frame("Card", screen, UDim2.new(0.5, -150, 0.5, -200), UDim2.new(0, 300, 0, 400), PANEL, 22)
outline(card, GOLD, 2)
label("Title", card, UDim2.new(0, 0, 0, 22), UDim2.new(1, 0, 0, 30), "LEGENDARY", GOLD, 26)
label("Name", card, UDim2.new(0, 0, 1, -92), UDim2.new(1, 0, 0, 26), "Heart of the Glacier", WHITE, 20)
label("Hint", card, UDim2.new(0, 0, 1, -60), UDim2.new(1, 0, 0, 20), "Added to your collection", MUTED, 14)

local rays = emitter("Rays", card)
rays.ZIndex = 1
rays.Position = UDim2.new(0.5, 0, 0.44, 0)
rays.EmissionMode = Enum.ParticleEmitter2DMode.Outward
rays.EmitterSize = UDim2.new(0, 90, 0, 90)
rays.Shape = Enum.ParticleEmitter2DShape.Ring
rays.BlendMode = Enum.ParticleBlendMode.Additive
rays.AlignToVelocity = true
rays.Texture = streak
rays.Color = blend(Color3.fromRGB(190, 236, 255), Color3.fromRGB(70, 120, 255))
rays.Size = curve({ { 0, 26 }, { 1, 54 } })
rays.Squash = NumberSequence.new(0.6)
rays.Transparency = curve({ { 0, 1 }, { 0.25, 0.05 }, { 1, 1 } })
rays.Lifetime = NumberRange.new(0.9, 1.3)
rays.Speed = NumberRange.new(50, 80)
rays.Rate = 26

local prize = Instance.new("ImageLabel")
prize.Name = "Prize"
prize.AnchorPoint = Vector2.new(0.5, 0.5)
prize.Position = UDim2.new(0.5, 0, 0.44, 0)
prize.Size = UDim2.new(0, 124, 0, 124)
prize.BackgroundTransparency = 1
prize.Image = gem
prize.ImageColor3 = Color3.fromRGB(140, 214, 255)
prize.ZIndex = 2
prize.Parent = card

local rim = emitter("Rim", card)
rim.ZIndex = 5
rim.Shape = Enum.ParticleEmitter2DShape.Border
rim.EmissionMode = Enum.ParticleEmitter2DMode.Outward
rim.BlendMode = Enum.ParticleBlendMode.Additive
rim.Texture = twinkle
rim.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4
rim.FlipbookMode = Enum.ParticleFlipbookMode.OneShot
rim.Color = blend(Color3.fromRGB(255, 240, 200), GOLD)
rim.Size = NumberSequence.new(34)
rim.Transparency = NumberSequence.new(0)
rim.Lifetime = NumberRange.new(0.7, 1.3)
rim.Speed = NumberRange.new(2, 12)
rim.Rate = 22

-- One emitter for each colour of paper, all thrown at once.
for index, colour in { GOLD, AZURE, ROSE, Color3.fromRGB(126, 226, 150) } do
	local paper = emitter("Confetti" .. tostring(index), card)
	paper.ZIndex = 6
	paper.Position = UDim2.new(0.5, 0, 0.44, 0)
	paper.EmitterSize = UDim2.new(0, 60, 0, 60)
	paper.Shape = Enum.ParticleEmitter2DShape.Circle
	paper.EmissionMode = Enum.ParticleEmitter2DMode.Outward
	paper.Spread = 25
	paper.SoftParticles = false
	paper.Color = blend(colour, colour:Lerp(NIGHT, 0.35))
	paper.Size = curve({ { 0, 9 }, { 0.8, 9 }, { 1, 5 } })
	-- Thinner and wider again as it turns over in the air.
	paper.Squash = curve({ { 0, 0.2 }, { 0.2, -1.6 }, { 0.4, 0.3 }, { 0.6, -1.4 }, { 0.8, 0.2 }, { 1, -1 } })
	paper.Transparency = curve({ { 0, 0 }, { 0.75, 0 }, { 1, 1 } })
	paper.Lifetime = NumberRange.new(1.5, 2.6)
	paper.Speed = NumberRange.new(180, 620)
	paper.Drag = 2.4
	paper.Acceleration = Vector2.new(0, 420)
	paper.Rotation = NumberRange.new(0, 360)
	paper.RotSpeed = NumberRange.new(-320, 320)
	paper.Rate = 0
end

-- The fuse.
local fuse = frame("Fuse", screen, UDim2.new(0.5, -150, 1, -56), UDim2.new(0, 300, 0, 12), Color3.fromRGB(38, 40, 54), 6)
local cord = frame("Cord", fuse, UDim2.new(), UDim2.new(1, 0, 1, 0), Color3.fromRGB(204, 120, 62), 6)
label("FuseHint", fuse, UDim2.new(0, 0, 0, 16), UDim2.new(1, 0, 0, 18), "next chest", MUTED, 13)
local smoulder = emitter("Smoulder", cord)
smoulder.ZIndex = 1
smoulder.Position = UDim2.new(1, 0, 0.5, 0)
smoulder.Texture = smoke
smoulder.Color = blend(Color3.fromRGB(150, 140, 150), Color3.fromRGB(70, 70, 90))
smoulder.Size = curve({ { 0, 10 }, { 1, 46 } })
smoulder.Transparency = SWELL
smoulder.Lifetime = NumberRange.new(0.8, 1.4)
smoulder.Speed = NumberRange.new(24, 44)
smoulder.Spread = 18
smoulder.Rotation = NumberRange.new(0, 360)
smoulder.RotSpeed = NumberRange.new(-40, 40)
smoulder.Rate = 16
local sparks = emitter("Sparks", cord)
sparks.ZIndex = 2
sparks.Position = UDim2.new(1, 0, 0.5, 0)
sparks.BlendMode = Enum.ParticleBlendMode.Additive
sparks.AlignToVelocity = true
sparks.Texture = streak
sparks.Squash = NumberSequence.new(1.1)
sparks.Color = blend(Color3.fromRGB(255, 236, 170), Color3.fromRGB(255, 96, 30))
sparks.Size = curve({ { 0, 13 }, { 1, 4 } })
sparks.Transparency = FADE
sparks.Lifetime = NumberRange.new(0.25, 0.6)
sparks.Speed = NumberRange.new(90, 240)
sparks.Spread = 80
sparks.EmissionAngle = 20
sparks.Acceleration = Vector2.new(0, 460)
sparks.Rate = 90
local tip = emitter("Tip", cord)
tip.ZIndex = 3
tip.Position = UDim2.new(1, 0, 0.5, 0)
tip.BlendMode = Enum.ParticleBlendMode.Additive
tip.LockedToParent = true
tip.Color = ColorSequence.new(Color3.fromRGB(255, 170, 80))
tip.Size = curve({ { 0, 34 }, { 1, 18 } })
tip.Transparency = curve({ { 0, 0.35 }, { 1, 1 } })
tip.Lifetime = NumberRange.new(0.12, 0.2)
tip.Speed = NumberRange.new(0, 0)
tip.Rate = 30

-- Two abilities: one drawing in, one ready.
local function slot(name: string, x: number, colour: Color3, letter: string): Frame
	local made = frame(name, screen, UDim2.new(0, x, 1, -188), UDim2.new(0, 84, 0, 84), PANEL, 42)
	outline(made, colour, 2)
	label("Key", made, UDim2.new(), UDim2.new(1, 0, 1, 0), letter, WHITE, 30)
	return made
end
local charging = slot("Charging", 56, AZURE, "Q")
local pull = emitter("Pull", charging)
pull.ZIndex = 2
pull.Shape = Enum.ParticleEmitter2DShape.Ring
pull.EmitterSize = UDim2.new(1.5, 0, 1.5, 0)
pull.EmissionMode = Enum.ParticleEmitter2DMode.Inward
pull.BlendMode = Enum.ParticleBlendMode.Additive
pull.Color = blend(Color3.fromRGB(60, 120, 255), Color3.fromRGB(200, 240, 255))
pull.Size = curve({ { 0, 12 }, { 1, 5 } })
pull.Transparency = curve({ { 0, 1 }, { 0.3, 0.1 }, { 0.85, 0.1 }, { 1, 1 } })
pull.Lifetime = NumberRange.new(0.7, 0.9)
pull.Speed = NumberRange.new(24, 34)
pull.RadialAcceleration = -70
pull.TangentialAcceleration = 120
pull.LockedToParent = true
pull.Rate = 60
local ready = slot("Ready", 164, ROSE, "E")
local halo = emitter("Halo", ready)
halo.ZIndex = 2
halo.Shape = Enum.ParticleEmitter2DShape.Ring
halo.EmissionMode = Enum.ParticleEmitter2DMode.Outward
halo.BlendMode = Enum.ParticleBlendMode.Additive
halo.AlignToVelocity = true
halo.Texture = streak
halo.Squash = NumberSequence.new(0.8)
halo.Color = blend(Color3.fromRGB(255, 210, 190), Color3.fromRGB(255, 50, 100))
halo.Size = curve({ { 0, 24 }, { 1, 8 } })
halo.Transparency = FADE
halo.Lifetime = NumberRange.new(0.35, 0.6)
halo.Speed = NumberRange.new(90, 170)
halo.Drag = 3
halo.Rate = 0

-- The window of snow.
local window = frame("Window", screen, UDim2.new(1, -316, 0, 104), UDim2.new(0, 260, 0, 168), Color3.fromRGB(44, 74, 128))
window.ClipsDescendants = true
outline(window, LINE, 2)
frame("FarHill", window, UDim2.new(0, -40, 0, 104), UDim2.new(0, 220, 0, 220), Color3.fromRGB(104, 140, 190), 110)
local near = frame("NearHill", window, UDim2.new(0, 90, 0, 122), UDim2.new(0, 280, 0, 280), Color3.fromRGB(196, 216, 240), 140)
near.ZIndex = 3
label("Pass", window, UDim2.new(0, 16, 0, 12), UDim2.new(1, -32, 0, 24), "WINTER PASS", WHITE, 20)
for index, depth in { 0.55, 1 } do
	local snow = emitter("Snow" .. tostring(index), window)
	-- The far flakes behind the near hill, the near ones in front of it.
	snow.ZIndex = if index == 1 then 2 else 3
	snow.Shape = Enum.ParticleEmitter2DShape.Line
	snow.Position = UDim2.new(0.5, 0, 0, -10)
	snow.EmitterSize = UDim2.new(1.3, 0, 0, 0)
	snow.EmissionAngle = 190
	snow.Spread = 10
	snow.Color = ColorSequence.new(WHITE)
	snow.Size = NumberSequence.new(10 * depth)
	snow.Transparency = NumberSequence.new(0.1)
	snow.Lifetime = NumberRange.new(5, 6)
	snow.Speed = NumberRange.new(36 * depth, 56 * depth)
	snow.NoiseStrength = 26 * depth
	snow.NoiseFrequency = 0.8
	snow.MaxSpeed = 60 * depth
	snow.Rate = 16
end

-- The letter the quill writes on.
local letter = frame("Letter", screen, UDim2.new(1, -316, 0, 304), UDim2.new(0, 260, 0, 150), PAPER, 4)
for line = 1, 4 do
	frame("Rule", letter, UDim2.new(0, 18, 0, 30 * line), UDim2.new(1, -36, 0, 1), Color3.fromRGB(198, 178, 140))
end
local nib = frame("Nib", letter, UDim2.new(0, 24, 0, 60), UDim2.new(0, 6, 0, 6), Color3.fromRGB(60, 44, 40), 3)
nib.ZIndex = 3
local ink = emitter("Ink", nib)
ink.BlendMode = Enum.ParticleBlendMode.Multiply
ink.Color = blend(Color3.fromRGB(34, 44, 120), Color3.fromRGB(70, 74, 130))
ink.Size = curve({ { 0, 5 }, { 0.04, 9 }, { 1, 11 } })
ink.Transparency = curve({ { 0, 0.1 }, { 0.7, 0.3 }, { 1, 1 } })
ink.Lifetime = NumberRange.new(3.4, 3.6)
ink.Speed = NumberRange.new(0, 0)
ink.Rate = 0
ink.RateOverDistance = 0.45

-- The purse and the coin on its way there.
local purse = frame("Purse", screen, UDim2.new(1, -196, 0, 36), UDim2.new(0, 140, 0, 40), PANEL, 20)
outline(purse, LINE, 1)
frame("Coin", purse, UDim2.new(0, 10, 0, 10), UDim2.new(0, 20, 0, 20), GOLD, 10)
local sum = label("Sum", purse, UDim2.new(0, 40, 0, 0), UDim2.new(1, -52, 1, 0), "1,240", WHITE, 18)
sum.TextXAlignment = Enum.TextXAlignment.Right
local pay = emitter("Pay", purse)
pay.ZIndex = 5
pay.Position = UDim2.new(0, 20, 0.5, 0)
pay.EmitterSize = UDim2.new(0, 20, 0, 20)
pay.Shape = Enum.ParticleEmitter2DShape.Ring
pay.EmissionMode = Enum.ParticleEmitter2DMode.Outward
pay.BlendMode = Enum.ParticleBlendMode.Additive
pay.Color = blend(Color3.fromRGB(255, 240, 190), Color3.fromRGB(255, 140, 40))
pay.Size = curve({ { 0, 10 }, { 1, 2 } })
pay.Transparency = FADE
pay.Lifetime = NumberRange.new(0.3, 0.7)
pay.Speed = NumberRange.new(40, 150)
pay.Drag = 3
pay.Rate = 0
local flying = frame("Flying", screen, UDim2.new(0.5, 0, 0.5, 0), UDim2.new(0, 20, 0, 20), GOLD, 10)
flying.AnchorPoint = Vector2.new(0.5, 0.5)
flying.ZIndex = 9
flying.Visible = false
local trail = emitter("Trail", flying)
trail.ZIndex = 0
trail.BlendMode = Enum.ParticleBlendMode.Additive
trail.Color = blend(Color3.fromRGB(255, 210, 120), Color3.fromRGB(255, 110, 30))
trail.Size = curve({ { 0, 18 }, { 1, 3 } })
trail.Transparency = curve({ { 0, 0.5 }, { 1, 1 } })
trail.Lifetime = NumberRange.new(0.3, 0.5)
trail.Speed = NumberRange.new(0, 14)
trail.Spread = 180
trail.Rate = 0
trail.RateOverDistance = 0.4

-- --- on canvases in the hall ---------------------------------------------------

local banner = Instance.new("SurfaceGui")
banner.Name = "Banner"
banner.Face = Enum.NormalId.Back
banner.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
banner.PixelsPerStud = 64
banner.LightInfluence = 0.2
banner.Parent = assert(workspace:FindFirstChild("BannerBoard"), "the banner board is missing")
local cloth = frame("Cloth", banner, UDim2.new(0, 12, 0, 12), UDim2.new(1, -24, 1, -24), Color3.fromRGB(34, 8, 16), 10)
cloth.ClipsDescendants = true
outline(cloth, GOLD, 4)
label("Clan", cloth, UDim2.new(0, 0, 0.18, 0), UDim2.new(1, 0, 0, 60), "EMBER", GOLD, 58)
label("Hall", cloth, UDim2.new(0, 0, 0.32, 0), UDim2.new(1, 0, 0, 40), "HALL", PAPER, 38)
local embers = emitter("Embers", cloth)
embers.ZIndex = 2
embers.Shape = Enum.ParticleEmitter2DShape.Line
embers.Position = UDim2.new(0.5, 0, 1, 0)
embers.BlendMode = Enum.ParticleBlendMode.Additive
embers.Color = blend(Color3.fromRGB(255, 170, 60), Color3.fromRGB(230, 40, 10))
embers.Size = curve({ { 0, 16 }, { 1, 4 } })
embers.Transparency = curve({ { 0, 1 }, { 0.1, 0 }, { 0.7, 0.2 }, { 1, 1 } })
embers.Lifetime = NumberRange.new(2, 4)
embers.Speed = NumberRange.new(60, 130)
embers.Spread = 12
embers.NoiseStrength = 90
embers.NoiseFrequency = 0.7
embers.Rate = 40

local torch = Instance.new("BillboardGui")
torch.Name = "Torch"
torch.Size = UDim2.new(3, 0, 4, 0)
torch.StudsOffset = Vector3.new(0, 2.6, 0)
torch.LightInfluence = 0
torch.Parent = brazier
local fire = emitter("Fire", torch)
fire.Position = UDim2.new(0.5, 0, 0.86, 0)
fire.EmitterSize = UDim2.new(0.22, 0, 0.05, 0)
fire.Shape = Enum.ParticleEmitter2DShape.Circle
fire.BlendMode = Enum.ParticleBlendMode.Additive
fire.Texture = smoke
fire.Color = blend(Color3.fromRGB(255, 140, 40), Color3.fromRGB(200, 30, 8))
fire.Size = curve({ { 0, 40 }, { 0.3, 56 }, { 1, 12 } })
fire.Transparency = curve({ { 0, 1 }, { 0.15, 0.62 }, { 0.6, 0.7 }, { 1, 1 } })
fire.Lifetime = NumberRange.new(0.6, 1)
fire.Speed = NumberRange.new(70, 130)
fire.Spread = 8
fire.Rotation = NumberRange.new(0, 360)
fire.RotSpeed = NumberRange.new(-90, 90)
fire.Rate = 40
