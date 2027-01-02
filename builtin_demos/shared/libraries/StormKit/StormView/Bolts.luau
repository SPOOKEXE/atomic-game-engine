--!strict
-- A stroke of lightning: a jagged channel from the cloud to the ground with some side branches, that
-- flickers for a moment and lights the land round it.
local RunService = game:GetService("RunService")

local Bolts = {}

-- Metres the channel starts over the ground, how often it is broken in two, and how far each break
-- strays from the line, as a share of its length.
local CLOUD, BREAKS, STRAY = 380, 5, 0.17
local LASTS = 0.42

type Bolt = { Parts: { BasePart }, Light: PointLight, Age: number, Seed: number }
local bolts: { Bolt } = {}

local folder = Instance.new("Folder")
folder.Name = "Lightning"

local function channel(points: { Vector3 }, wide: number, into: { BasePart })
	for index = 2, #points do
		local a, b = points[index - 1], points[index]
		local part = Instance.new("Part")
		part.Name = "Channel"
		part.Anchored = true
		part.CanCollide = false
		part.CanQuery = false
		part.CastShadow = false
		part.Material = Enum.Material.Neon
		part.Color = Color3.fromRGB(226, 232, 255)
		-- From far off it has to be some pixels wide still.
		part.Size = Vector3.new(wide, wide, (b - a).Magnitude + wide)
		part.CFrame = CFrame.lookAt((a + b) / 2, b)
		part.Parent = folder
		table.insert(into, part)
	end
end

local function jag(from: Vector3, to: Vector3, breaks: number, random: Random): { Vector3 }
	local points = { from, to }
	for _ = 1, breaks do
		local finer = { points[1] }
		for index = 2, #points do
			local a, b = points[index - 1], points[index]
			local far = (b - a).Magnitude * STRAY
			table.insert(finer, (a + b) / 2 + Vector3.new(random:NextNumber(-far, far), random:NextNumber(-far, far) * 0.3, random:NextNumber(-far, far)))
			table.insert(finer, b)
		end
		points = finer
	end
	return points
end

-- Shows a stroke that hits `at`. The same `seed` gives the same stroke to every player.
function Bolts.Strike(at: Vector3, seed: number)
	folder.Parent = workspace
	local random = Random.new(seed)
	local camera = workspace.CurrentCamera :: Camera?
	local far = if camera ~= nil then (camera.CFrame.Position - at).Magnitude else 200
	local wide = math.clamp(far * 0.0035, 0.5, 4)
	local top = at + Vector3.new(random:NextNumber(-90, 90), CLOUD, random:NextNumber(-90, 90))
	local parts: { BasePart } = {}
	local main = jag(top, at, BREAKS, random)
	channel(main, wide, parts)
	for _ = 1, 3 do
		local from = main[random:NextInteger(4, math.floor(#main * 0.7))]
		local out = Vector3.new(random:NextNumber(-1, 1), -1.1, random:NextNumber(-1, 1)) * random:NextNumber(35, 90)
		channel(jag(from, from + out, 3, random), wide * 0.45, parts)
	end
	-- The flash lights what is near the foot.
	local light = Instance.new("PointLight")
	light.Color = Color3.fromRGB(208, 220, 255)
	light.Range = 260
	light.Brightness = 40
	light.Shadows = false
	light.Parent = parts[math.max(1, #main - 5)]
	table.insert(bolts, { Parts = parts, Light = light, Age = 0, Seed = seed % 97 })
end

RunService.RenderStepped:Connect(function(delta: number)
	for index = #bolts, 1, -1 do
		local bolt = bolts[index]
		bolt.Age += delta
		if bolt.Age > LASTS then
			for _, part in bolt.Parts do
				part:Destroy()
			end
			table.remove(bolts, index)
			continue
		end
		-- Several strokes run down one channel.
		local pulse = math.max(math.exp(-bolt.Age * 22), 0.8 * math.exp(-math.abs(bolt.Age - 0.13) * 30), 0.55 * math.exp(-math.abs(bolt.Age - 0.26) * 26))
		bolt.Light.Brightness = 40 * pulse
		local see = 1 - math.clamp(pulse * 1.6, 0, 1)
		for _, part in bolt.Parts do
			part.Transparency = see
		end
	end
end)

return Bolts
