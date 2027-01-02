--!strict
-- A closed room with one red and one green wall. Its light is a panel in the ceiling and a small
-- cyan lamp that drifts through it, so whatever they do not shine on is lit by the walls alone.
local Lighting = game:GetService("Lighting")

local LightingStage = require(script.Parent.Parent.LightingStage)

local v = Vector3.new
local WHITE = Color3.fromRGB(196, 190, 180)
local CYAN = Color3.fromRGB(20, 200, 255)

-- The room in metres, with its floor at zero.
local WIDTH, HEIGHT, DEPTH = 18, 7, 15

local function build(stage: LightingStage.Stage)
	Lighting.Ambient = Color3.fromRGB(26, 26, 30)
	Lighting.OutdoorAmbient = Color3.new(0, 0, 0)
	Lighting.Brightness = 0
	Lighting.RaytraceProfile = Enum.RaytraceProfile.Quality
	Lighting.RaytraceGlobalIllumination = Enum.RaytraceResolution.Full
	-- Draws every pixel and smooths the edges.
	Lighting.RaytraceUpscaler = Enum.RaytraceUpscaler.Temporal
	Lighting.RaytraceResolutionScale = 1

	local bloom = Instance.new("BloomEffect")
	bloom.Intensity = 0.25
	bloom.Threshold = 1.2
	bloom.Radius = 12
	stage:Light(bloom)

	stage:Part("Floor", v(WIDTH + 2, 1, DEPTH + 2), CFrame.new(0, -0.5, 0), WHITE)
	stage:Part("Ceiling", v(WIDTH + 2, 1, DEPTH + 2), CFrame.new(0, HEIGHT + 0.5, 0), WHITE)
	stage:Part("RedWall", v(1, HEIGHT, DEPTH), CFrame.new(-WIDTH / 2 - 0.5, HEIGHT / 2, 0), Color3.fromRGB(150, 4, 4))
	stage:Part("GreenWall", v(1, HEIGHT, DEPTH), CFrame.new(WIDTH / 2 + 0.5, HEIGHT / 2, 0), Color3.fromRGB(52, 128, 44))
	stage:Part("BackWall", v(WIDTH + 2, HEIGHT, 1), CFrame.new(0, HEIGHT / 2, -DEPTH / 2 - 0.5), WHITE)
	stage:Part("FrontWall", v(WIDTH + 2, HEIGHT, 1), CFrame.new(0, HEIGHT / 2, DEPTH / 2 + 0.5), WHITE)

	stage:Part("TallBox", v(2.2, 3.9, 2.2), CFrame.new(-2.4, 1.95, -4.6) * CFrame.Angles(0, math.rad(12), 0), WHITE)
	stage:Part("SmallBox", v(2.1, 1.9, 2.1), CFrame.new(-5.6, 0.95, -1.4) * CFrame.Angles(0, math.rad(28), 0), WHITE)
	stage:Part("NearBox", v(2.5, 2.2, 2.5), CFrame.new(3, 1.1, -1) * CFrame.Angles(0, math.rad(-4), 0), WHITE)
	-- Stands off the wall, so its back and the wall behind it only get light that came off others.
	stage:Part("Board", v(7.4, 3.9, 0.2), CFrame.new(4.4, 2.35, -DEPTH / 2 + 0.7), WHITE)

	-- Any part that glows is a light to rays. The two lamps are for the rasteriser too.
	local panel = stage:Part("CeilingPanel", v(4.6, 0.08, 4.6), CFrame.new(-0.4, HEIGHT - 0.04, -1.2), WHITE)
	panel.EmissiveTint = Color3.fromRGB(255, 246, 230)
	panel.CastShadow = false
	stage:Lamp(panel, "EmissiveStrength", 4)

	local orb = stage:Part("CyanLamp", v(0.7, 0.7, 0.7), CFrame.new(-5.4, 3.6, -3.2), CYAN)
	orb.Shape = Enum.PartType.Ball
	orb.EmissiveTint = CYAN
	orb.CastShadow = false
	stage:Lamp(orb, "EmissiveStrength", 1.4)
	local glow = Instance.new("PointLight")
	glow.Color = CYAN
	glow.Range = 14
	glow.Parent = orb
	stage:Lamp(glow, "Brightness", 6)

	local clock = 0
	stage:Every(function(step: number)
		clock += step
		orb.CFrame = CFrame.new(
			-4.4 - 1.6 * math.cos(clock * 0.25),
			3.5 + 0.5 * math.sin(clock * 0.4),
			-2.6 + 1.8 * math.sin(clock * 0.25)
		)
	end)
end

return {
	Name = "ColourRoom",
	Label = "Colour room",
	Hint = "The white boxes take the red and the green of the walls.",
	View = {
		Camera = "ColourRoomCamera",
		Eye = CFrame.lookAt(v(6.4, 3, 7), v(-0.6, 3.1, -5)),
		FieldOfView = 68,
		Far = 200,
		Stand = v(7.8, 0, 4.4),
	},
	Build = build,
}
