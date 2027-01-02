--!strict
-- The light of the palace. The engine draws the 16 lamps that are nearest, so there are 11, and two are left for
-- magic: none ever goes out or comes on while somebody walks. The pools that repeat (each pillar's flame, the six
-- pillars of ice, the medallion and the windows) are painted by the looks instead: `PAINTED` answers for any place the
-- one lamp that reaches it. Crystals, runes and windows glow by themselves.

local Lighting = game:GetService("Lighting")

local Materials = require(script.Parent.Parent.IceThroneKit.Materials)

local Layout = require(script.Parent.Layout)
local Place = require(script.Parent.Place)

local rgb = Color3.fromRGB
local v = Vector3.new

local Lights = {}

export type Lamp = {
	Name: string,
	At: Vector3,
	Color: Color3,
	-- How much light it gives a metre off, and how far it reaches, in drawn metres.
	Power: number,
	Reach: number,
	Shadows: boolean?,
	-- Makes it a spot that shines towards this place, this many degrees wide.
	To: Vector3?,
	Angle: number?,
	-- How much of it hangs in the air, against the others.
	Glow: number?,
}

local COLD = rgb(140, 205, 255)
local CYAN = rgb(80, 190, 255)
local WHITE = rgb(190, 228, 255)
local VIOLET = rgb(140, 90, 255)

-- Only spots throw shadows. A spot draws the palace once for its shadow map and a lamp that shines all round draws it six
-- times, and the engine does either twice in a frame.
Lights.Lamps = {
	-- A low glow on the wall behind the throne, which never reaches past it.
	{ Name = "Throne", At = v(0, 2.9, -18), To = v(0, 6, -19.6), Angle = 160, Color = COLD, Power = 6, Reach = 11, Glow = 0.6 },
	-- The light on the queen, from high in front of her.
	{ Name = "ThroneFace", At = v(0, 8.6, -8), To = v(0, 3.8, -16.5), Angle = 46, Color = WHITE, Power = 85, Reach = 18, Shadows = true, Glow = 0.012 },
	{ Name = "Chandelier", At = v(0, 9.6, 0), Color = COLD, Power = 8, Reach = 18, Glow = 0.6 },
	{ Name = "BrazierWest", At = v(-3.2, 1.6, -9.2), Color = VIOLET, Power = 10, Reach = 9 },
	{ Name = "BrazierEast", At = v(3.2, 1.6, -9.2), Color = VIOLET, Power = 10, Reach = 9 },
	{ Name = "Doors", At = v(0, 8, 29), To = v(0, 3, 19), Angle = 80, Color = CYAN, Power = 90, Reach = 20, Glow = 0.05 },
	{ Name = "Horsemen", At = v(0, 7.2, 42), To = v(0, 0, 42.01), Angle = 140, Color = WHITE, Power = 180, Reach = 21, Shadows = true, Glow = 0.015 },
	{ Name = "SideWest", At = v(-12, 1.4, 42), Color = CYAN, Power = 14, Reach = 11, Glow = 0.4 },
	{ Name = "SideEast", At = v(12, 1.4, 42), Color = CYAN, Power = 14, Reach = 11, Glow = 0.4 },
	-- Over the stairs to the medallion, for the flanks of the horses as whoever comes sees them.
	{ Name = "NaveNorth", At = v(0, 9.5, 58), To = v(0, -0.5, 46), Angle = 84, Color = WHITE, Power = 330, Reach = 21.8, Glow = 0.02 },
	-- One pool on the way through the hall, with dark before and after it.
	{ Name = "NaveSouth", At = v(0, 8, 73), To = v(0, -3.2, 73.01), Angle = 110, Color = COLD, Power = 250, Reach = 21, Glow = 0.05 },
} :: { Lamp }

-- `$NAME` is a number of `Layout`.
local PAINTED = [[
#define PAINTED
void Painted(vec3 p, out vec3 lamp, out vec3 light, out vec3 side, out vec3 from) {
	const vec3 COLD = vec3(0.24, 0.76, 1.0);
	float way = p.x < 0.0 ? -1.0 : 1.0;
	light = side = vec3(0.0);
	if (p.z > $DOOR) {
		// A flame a little before every pillar of the hall, alike on both sides, and dark between them.
		float pillar = clamp(floor((p.z - $HALL_NORTH) / $HALL_BAY + 0.5), 1.0, $HALL_PILLARS);
		lamp = vec3(way * ($FLAME_X - 0.6), $FLAME_Y + 0.8, $HALL_NORTH + pillar * $HALL_BAY);
		vec3 off = lamp - p;
		float squared = dot(off, off), window = max(1.0 - squared / 19.4, 0.0);
		light = COLD * 30.0 * window * window / (4.0 + squared);
		// A faint wash from the nave on the long walls behind the pillars.
		from = vec3(-0.8 * way, 0.6, 0.0);
		side = COLD * 0.36 * smoothstep(11.5, 13.4, abs(p.x)) * smoothstep(9.0, 0.0, p.y);
		return;
	}
	float far = length(p.xz);
	if (far < $MEDALLION) {
		// The great flower keeps some of its light between two spells.
		lamp = vec3(0.0, 4.0, 0.0);
		light = COLD * 2.2 * smoothstep($MEDALLION, 2.0, far) * smoothstep(3.0, 0.0, p.y);
	} else {
		// The heart of the nearest pillar of ice.
		lamp = vec3(way * $PILLAR_X, 1.5, clamp(floor(p.z / $PILLAR_EACH + 0.5), -1.0, 1.0) * $PILLAR_EACH);
		vec3 off = lamp - p;
		float squared = dot(off, off), window = max(1.0 - squared / 9.6, 0.0);
		light = COLD * 4.5 * window * window / (0.3 + squared);
	}
	// What comes in through the tall windows lies before each of them and fades towards the pillars between.
	float along = ($WINDOW_Z - p.z) / $BAY, index = clamp(floor(along + 0.5), 0.0, 3.0);
	from = vec3(0.74 * way, 0.67, 0.0);
	float inward = max($WALL - 0.8 - abs(p.x), 0.0) / 2.4;
	side = vec3(0.12, 0.86, 0.92) * 3.0 * smoothstep(0.48, 0.08, abs(along - index)) * exp(-inward * inward) * smoothstep(6.0, 0.5, p.y);
}
]]

-- The painted lamps as GLSL, for the looks and for the air.
function Lights.Painted(): string
	local throne, hall = Layout.Throne, Layout.Hall
	local numbers: { [string]: number } = {
		DOOR = Layout.Doorway.Z,
		HALL_NORTH = hall.North,
		HALL_BAY = hall.Bay,
		HALL_PILLARS = hall.Bays - 1,
		FLAME_X = hall.Sconce.X,
		FLAME_Y = hall.Sconce.Y,
		MEDALLION = throne.Medallion / 2,
		PILLAR_X = throne.ShortPillarX,
		PILLAR_EACH = throne.ShortPillars[3],
		WINDOW_Z = throne.Windows[1],
		BAY = throne.Bay,
		WALL = throne.East,
	}
	local source = string.gsub(PAINTED, "%$([%u_]+)", function(name: string): string
		return string.format("%.4f", numbers[name])
	end)
	return source
end

-- Whoever needs the lights has them in the looks, before a part is dressed, on a server and on each screen.
Materials.Paint(Lights.Painted())

-- The engine places its moon by the hour and the latitude, and dims it as it sinks. This finds both for a direction.
local function moon(toward: Vector3, power: number)
	Lighting.ClockTime = 12 + math.deg(math.atan2(toward.X, math.sqrt(toward.Y ^ 2 + toward.Z ^ 2))) / 15
	Lighting.GeographicLatitude = math.deg(math.atan2(toward.Z, toward.Y))
	Lighting.Brightness = power / math.max(toward.Y, 0.05)
end

function Lights.Build(parent: Instance)
	moon(Layout.Moon, 2)
	-- The looks of the crystals take their own faint room from the first; at nothing they are dead.
	Lighting.Ambient = rgb(17, 36, 42)
	Lighting.OutdoorAmbient = rgb(9, 19, 23)

	local sky = Instance.new("SkyboxCompute")
	sky.Name = "NightSky"
	sky.Shader = Enum.SkyboxComputeShader.Gradient
	sky.ZenithColor = rgb(10, 22, 48)
	sky.HorizonColor = rgb(26, 58, 96)
	sky.GroundColor = rgb(6, 12, 24)
	sky.SunSize = 0
	sky.Parent = Lighting

	-- Far things sink into dark teal, so the rooms read as deep.
	local haze = Instance.new("FogEffect")
	haze.Name = "ColdHaze"
	haze.Color = rgb(18, 42, 62)
	haze.HazeDistance = 420 * Layout.SCALE
	haze.Parent = Lighting

	local bloom = Instance.new("BloomEffect")
	bloom.Name = "IceBloom"
	bloom.Intensity = 0.45
	bloom.Threshold = 1
	bloom.Radius = 7
	bloom.Parent = Lighting

	local folder = Place.Folder(parent, "Lamps")
	for _, lamp in Lights.Lamps do
		local holder = Instance.new("Part")
		holder.Name = lamp.Name
		holder.Size = Vector3.one * 0.1
		holder.CFrame = Layout.At(lamp.At.X, lamp.At.Y, lamp.At.Z)
		holder.Anchored, holder.CanCollide, holder.CanQuery, holder.CanTouch = true, false, false, false
		holder.Visible, holder.CastShadow = false, false
		holder.Parent = folder
		local light: PointLight | SpotLight
		if lamp.To then
			local spot = Instance.new("SpotLight")
			spot.Face, spot.Angle = Enum.NormalId.Front, lamp.Angle or 90
			holder.CFrame = CFrame.lookAt(lamp.At * Layout.SCALE, lamp.To * Layout.SCALE)
			light = spot
		else
			light = Instance.new("PointLight")
		end
		light.Color = lamp.Color
		-- Light thins with the square of the way, and the way is longer here than in the drawing.
		light.Brightness = lamp.Power * Layout.SCALE ^ 2
		light.Range = lamp.Reach * Layout.SCALE
		light.Shadows = lamp.Shadows == true
		light.Parent = holder
	end
end

return Lights
