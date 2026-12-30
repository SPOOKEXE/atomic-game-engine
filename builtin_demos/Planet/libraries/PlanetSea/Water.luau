--!strict
-- How clear the water is and of what colour, by the place that the eye is over: blue and clear in warm seas, green and full
-- of life in cool ones, clear again by the ice, and brown green in lakes. From high up it is the water that the planet has
-- without anybody's word. It says as well how much light is left at the eye's depth, and carries a lamp where that is none.

local Smooth = require(script.Parent.Where).Smooth

local Water = {}

type Look = { Color: Vector3, Absorption: Vector3, Turbidity: number }

local v3 = Vector3.new

-- What a `WaterBody` begins with.
local PLAIN: Look = { Color = v3(0.02, 0.11, 0.13), Absorption = v3(0.45, 0.09, 0.06), Turbidity = 0.12 }
local WARM: Look = { Color = v3(0.030, 0.270, 0.430), Absorption = v3(0.075, 0.017, 0.010), Turbidity = 0.022 }
local COOL: Look = { Color = v3(0.050, 0.240, 0.205), Absorption = v3(0.120, 0.028, 0.040), Turbidity = 0.045 }
local COLD: Look = { Color = v3(0.035, 0.225, 0.320), Absorption = v3(0.110, 0.024, 0.018), Turbidity = 0.030 }
local FRESH: Look = { Color = v3(0.150, 0.200, 0.115), Absorption = v3(0.105, 0.058, 0.115), Turbidity = 0.070 }
-- Metres over the water up to which the look of the place counts, and from which on it does not.
local LOW, HIGH = 350, 1400
-- How far a value may be from what the water was last given. A new one makes the engine work its water out again.
local ENOUGH = 0.05

local function Mix(a: Look, b: Look, part: number): Look
	return { Color = a.Color:Lerp(b.Color, part), Absorption = a.Absorption:Lerp(b.Absorption, part), Turbidity = a.Turbidity + (b.Turbidity - a.Turbidity) * part }
end

local function Far(a: Look, b: Look): boolean
	return (a.Color - b.Color).Magnitude > ENOUGH * a.Color.Magnitude
		or (a.Absorption - b.Absorption).Magnitude > ENOUGH * a.Absorption.Magnitude
		or math.abs(a.Turbidity - b.Turbidity) > ENOUGH * a.Turbidity
end

export type Water = {
	Step: (delta: number, eye: Vector3, over: number) -> (),
	-- Metres of water over the eye, 0 out of it, and the share of the light above that comes down to it.
	Depth: number,
	Light: number,
	Destroy: () -> (),
}

function Water.new(planet: TerrainPlanet, camera: Camera): Water
	-- The waves are those the planet gives a water that nobody describes.
	local function body(name: string, shape: any, density: number, wind: number, fetch: number, length: number, count: number): WaterBody
		local water = Instance.new("WaterBody")
		water.Name = name
		water.Shape = shape
		water.Density = density
		water.WaveModel = Enum.WaterWaveModel.WindSea
		water.WindSpeed, water.Fetch, water.WaveLength, water.WaveCount = wind, fetch, length, count
		return water
	end
	local sea = body("Sea", Enum.WaterShape.Ocean, 1025, 8, math.clamp(planet.Radius * 1e-4, 0.1, 100), math.clamp(planet.Radius * 0.01, 5, 90), 14)
	local lake = body("Lakes", Enum.WaterShape.Terrain, 1000, 5, 1.5, 9, 12)
	sea.Parent, lake.Parent = planet, planet

	local holder = Instance.new("Part")
	holder.Name = "DiversLamp"
	holder.Anchored, holder.CanCollide, holder.CanQuery, holder.CanTouch = true, false, false, false
	holder.Transparency, holder.Size = 1, Vector3.one * 0.05
	local lamp = Instance.new("SpotLight")
	lamp.Angle, lamp.Range, lamp.Brightness, lamp.Color = 100, 48, 0, Color3.new(1, 0.96, 0.86)
	lamp.Face = Enum.NormalId.Front
	lamp.Shadows = false
	lamp.Parent = holder

	local waters = { { Body = sea, At = PLAIN, Given = PLAIN }, { Body = lake, At = PLAIN, Given = PLAIN } }
	local since, shown = math.huge, false
	-- The height of the water that the eye is in, and how high it was when that was asked.
	local level: number?, asked, age = nil, math.huge, 0
	local self: Water = nil :: any
	self = {
		Depth = 0,
		Light = 1,
		Step = function(delta: number, eye: Vector3, over: number)
			age += delta
			if age > 0.1 or not (math.abs(over - asked) < 2) then
				local water = if over < 9000 then workspace:GetWaterAt(eye) else nil
				level, asked, age = if water ~= nil then water.RestHeight else nil, over, 0
			end
			local depth = if level ~= nil then math.max(level - over, 0) else 0
			-- Blue water takes half the light in some 20 m, and leaves a little of it for a long way down.
			local light = math.exp(-0.026 * depth) * 0.985 + 0.015 * math.exp(-0.004 * depth)
			self.Light += (light - self.Light) * (if math.abs(depth - self.Depth) > 15 then 1 else 1 - math.exp(-delta * 6))
			self.Depth = depth
			local shine = Smooth(0.2, 0.06, self.Light)
			if shine > 0 then
				holder.CFrame = camera.CFrame * CFrame.new(0.35, 0.25, 0)
				lamp.Brightness = 110 * shine
			end
			if (shine > 0) ~= shown then
				shown = shine > 0;
				(holder :: any).Parent = if shown then workspace else nil
			end

			since += delta
			if since < 0.25 then
				return
			end
			local first = since > 1e6
			since = 0
			local near = 1 - Smooth(LOW, HIGH, over)
			local wanted, fresh = PLAIN, PLAIN
			local climate = if near > 0 then planet:GetClimateAt(eye) else nil
			if near > 0 and climate == nil then
				return
			end
			if climate ~= nil then
				local warm = climate.Temperature
				wanted = Mix(PLAIN, Mix(Mix(COLD, COOL, Smooth(0, 6, warm)), WARM, Smooth(14, 21, warm)), near)
				fresh = Mix(PLAIN, Mix(FRESH, COLD, 0.6 * Smooth(8, 1, warm)), near)
			end
			for index, one in waters do
				local to = if index == 1 then wanted else fresh
				-- Somebody who comes down from the sky sees it change slowly, and one who is put somewhere else at once.
				one.At = if first then to else Mix(one.At, to, 0.35)
				if Far(one.Given, one.At) then
					local look, water = one.At, one.Body
					one.Given = look
					water.Color = Color3.new(look.Color.X, look.Color.Y, look.Color.Z)
					water.Absorption = Color3.new(look.Absorption.X, look.Absorption.Y, look.Absorption.Z)
					water.Turbidity = look.Turbidity
				end
			end
		end,
		Destroy = function()
			sea:Destroy()
			lake:Destroy()
			holder:Destroy()
		end,
	}
	return self
end

return Water
