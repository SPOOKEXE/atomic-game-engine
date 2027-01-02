--!native
--!strict
-- The lamps of the show. Some eighty moving heads hang on the trusses and stand on the deck, each with a beam in the
-- haze; rows of blinders and strobes face the crowd; searchlights stand behind the stage. What they do follows the
-- song sheet: each kind of section has a look, and beats, bars and drums drive it. The beams are drawn light. What
-- falls on the band and the deck comes from a handful of real lights that share their colours.

local Look = require(script.Parent.ConcertKit.Look)
local Mesh = require(script.Parent.ConcertKit.Mesh)
local Swarm = require(script.Parent.ConcertKit.Swarm)
local Pyro = require(script.Parent.ConcertPyro)
local Places = require(script.Parent.ConcertShow.Places)
local Sheet = require(script.Parent.ConcertShow.Sheet)
local Types = require(script.Parent.ConcertShow.Types)

local Lights = {}

-- What the show looks like at this second, for all that it falls on.
Lights.Colour = Color3.new(1, 0.6, 0.3)
Lights.Strength = 0
Lights.Blind = 0

local LONG = 46

-- A beam is a flat piece along Y that turns about its length to the eye. Red, green and blue are the point's own.
local BEAM = Look.Eye
	.. Look.Adds
	.. [[
#pragma parameter float Haze = 1.0
#include "engine/look"
void Vertex(inout VertexInput v) {
	vec3 along = TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0));
	float far = v.UV.y * v.Attribute[0].x;
	vec3 at = v.Origin + along * (far - 0.5 * v.Attribute[0].x);
	vec3 across = normalize(cross(along, Eye.xyz - at) + vec3(1e-5, 0.0, 0.0));
	float wide = 0.13 + far * 0.026;
	v.Position = at + across * (v.UV.x - 0.5) * 2.0 * wide;
	v.Normal = normalize(Eye.xyz - at);
	// Seen along its length a beam is longer in the haze than from the side.
	float side = length(cross(along, normalize(Eye.xyz - at)));
	v.Attribute[1] = vec4(v.Value, far, wide, 1.0 / max(side, 0.45));
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float x = (i.MeshUV.x - 0.5) * 2.0;
	float far = i.Attributes[1].y;
	float body = exp(-x * x * 4.5) - 0.011;
	float smoke = 0.55 + 0.9 * LookFbm(i.WorldPosition * 0.33 + vec3(i.Time * 0.12, -i.Time * 0.05, i.Time * 0.08));
	float fall = 1.0 / (1.0 + far * 0.16) * smoothstep(46.0, 24.0, far) * smoothstep(0.0, 0.25, far);
	float air = smoothstep(0.0, 1.6, distance(i.WorldPosition, Eye.xyz));
	Adds(o, i.Tint.rgb * i.Attributes[1].x * max(body, 0.0) * fall * smoke * i.Attributes[1].w * air * Haze * 0.62);
}
]]

-- The face of a lamp: a disc that glares at whoever it looks at. The value is how bright it is.
local GLARE = Look.Eye
	.. Look.Adds
	.. [[
#pragma parameter float Size = 1.0
void Vertex(inout VertexInput v) {
	vec3 along = TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0));
	vec3 sight = Eye.xyz - v.Origin;
	float far = length(sight); sight /= far;
	float facing = max(dot(along, sight), 0.0);
	vec3 across = normalize(cross(vec3(0.0, 1.0, 0.0), sight) + vec3(1e-5, 0.0, 0.0)), up = cross(sight, across);
	float glare = 0.05 + 0.30 * facing + 0.65 * pow(facing, 24.0);
	float wide = (0.22 + 1.5 * glare * v.Value * Size) * (1.0 + far * 0.012);
	v.Position = v.Origin + sight * 0.22 + (across * (v.UV.x - 0.5) + up * (v.UV.y - 0.5)) * 2.0 * wide;
	v.Normal = sight;
	v.Attribute[1] = vec4(v.Value, glare, wide, 0.12 / wide);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 at = (i.MeshUV - 0.5) * 2.0;
	float r = length(at), glare = i.Attributes[1].y, disc = i.Attributes[1].w;
	float core = smoothstep(disc * 1.25, disc * 0.75, r) * (0.25 + glare * 1.6) * 24.0;
	float halo = pow(max(1.0 - r, 0.0), 3.5) * glare * 3.4;
	float star = max(0.0, 1.0 - abs(at.y) * 26.0) * pow(max(1.0 - abs(at.x), 0.0), 3.0) * pow(glare, 2.0) * 3.0;
	Adds(o, (mix(i.Tint.rgb, vec3(1.0), 0.35) * core + i.Tint.rgb * (halo + star)) * i.Attributes[1].x);
}
]]

local SHELL = [[
#pragma parameter float Rough = 0.5
void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0.012); o.Roughness = Rough; }
]]

type Head = { At: Vector3, Group: string, Index: number, Count: number, Down: boolean, Across: number }
local heads: { Head } = {}
local beams: Swarm.Swarm, faces: Swarm.Swarm, bodies: Swarm.Swarm, bars: Swarm.Swarm
local blinders: { { At: CFrame, Row: string, Across: number } } = {}
local beamMaterial: Material

type Wash = { Light: SpotLight, Holder: BasePart, Base: number }
local washes: { [string]: Wash } = {}

local AMBER, GOLD, RED, WHITE = Color3.new(1, 0.27, 0.03), Color3.new(1, 0.46, 0.08), Color3.new(1, 0.04, 0.015), Color3.new(1, 0.80, 0.55)
local BLUE, ICE, VIOLET = Color3.new(0.04, 0.16, 1), Color3.new(0.40, 0.68, 1), Color3.new(0.32, 0.07, 1)

local function hang(group: string, count: number, from: Vector3, to: Vector3, down: boolean)
	for index = 1, count do
		local part = (index - 1) / (count - 1)
		table.insert(heads, { At = from:Lerp(to, part), Group = group, Index = index, Count = count, Down = down, Across = part * 2 - 1 })
	end
end

local function quad(name: string, long: number): Mesh.Shape
	local b = Mesh.New(16)
	for corner = 0, 3 do
		local x, y = if corner == 1 or corner == 2 then 1 else 0, if corner >= 2 then 1 else 0
		Mesh.Point(b, Vector3.new((x - 0.5) * 2, (y - 0.5) * long, 0), Vector3.zAxis, x, y)
		Mesh.Row(b, 0, long, 0, 0, 0)
	end
	Mesh.Triangle(b, 0, 1, 2)
	Mesh.Triangle(b, 0, 2, 3)
	Mesh.Point(b, Vector3.new(-1, -long / 2, -1), Vector3.yAxis)
	Mesh.Point(b, Vector3.new(1, long / 2, 1), Vector3.yAxis)
	return Mesh.Finish(b, name)
end

local function wash(name: string, at: Vector3, to: Vector3, angle: number, range: number, base: number, shadows: boolean, root: Instance)
	local holder = Mesh.Holder(at, root)
	holder.CFrame = CFrame.lookAt(at, to)
	local light = Instance.new("SpotLight")
	light.Face = Enum.NormalId.Front
	light.Angle = angle
	light.Range = range
	light.Brightness = 0
	light.Shadows = shadows
	light.Parent = holder
	washes[name] = { Light = light, Holder = holder, Base = base }
end

function Lights.Build(stage: Types.Stage)
	Look.Shader("ConcertBeam", BEAM)
	Look.Shader("ConcertGlare", GLARE)
	Look.Shader("ConcertLamp", SHELL)
	local roof, deck, half = Places.Roof, Places.Deck, 17
	hang("Front", 14, Vector3.new(-half, roof - 0.7, -0.8), Vector3.new(half, roof - 0.7, -0.8), true)
	hang("Middle", 12, Vector3.new(-half + 1, roof - 0.5, -6), Vector3.new(half - 1, roof - 0.5, -6), true)
	hang("Rear", 14, Vector3.new(-half, roof - 1.6, -12.2), Vector3.new(half, roof - 1.6, -12.2), true)
	hang("Floor", 12, Vector3.new(-half + 1, deck + 1.75, -12.6), Vector3.new(half - 1, deck + 1.75, -12.6), false)
	hang("Left", 7, Vector3.new(-18.7, deck + 1.5, -2.2), Vector3.new(-18.7, roof - 2.4, -2.2), true)
	hang("Right", 7, Vector3.new(18.7, deck + 1.5, -2.2), Vector3.new(18.7, roof - 2.4, -2.2), true)
	hang("Search", 6, Vector3.new(-46, 1, -24), Vector3.new(46, 1, -24), false)

	-- A yoke and a barrel with its lens end at the origin, looking along Y.
	local b = Mesh.New()
	Mesh.Turn(b, CFrame.identity, { Vector2.new(0.02, -0.42), Vector2.new(0.13, -0.40), Vector2.new(0.17, -0.3), Vector2.new(0.17, -0.12), Vector2.new(0.15, -0.1), Vector2.new(0.15, 0.02), Vector2.new(0.135, 0.02), Vector2.new(0.13, -0.05), Vector2.new(0.01, -0.06) }, 14)
	Mesh.Box(b, CFrame.new(-0.2, -0.22, 0), Vector3.new(0.05, 0.4, 0.16))
	Mesh.Box(b, CFrame.new(0.2, -0.22, 0), Vector3.new(0.05, 0.4, 0.16))
	local barrel = Mesh.Finish(b, "ConcertHead")
	-- Two lamps over two, as blinders are, looking along Y.
	b = Mesh.New()
	Mesh.Box(b, CFrame.new(0, -0.08, 0), Vector3.new(0.46, 0.12, 0.46))
	for x = -1, 1, 2 do
		for z = -1, 1, 2 do
			Mesh.Turn(b, CFrame.new(x * 0.115, 0, z * 0.115), { Vector2.new(0.105, -0.02), Vector2.new(0.105, 0.03), Vector2.new(0.09, 0.03), Vector2.new(0.05, -0.015), Vector2.new(0.004, -0.018) }, 12)
		end
	end
	local blinder = Mesh.Finish(b, "ConcertBlinder")

	local shell = Look.Material("ConcertLampShell", "ConcertLamp")
	beamMaterial = Look.Material("ConcertBeams", "ConcertBeam", { Eye = true })
	local glare = Look.Material("ConcertGlares", "ConcertGlare", { Eye = true })
	local blind = Look.Material("ConcertBlinds", "ConcertGlare", { Eye = true, Values = { Size = 1.5 } })
	local beam, face = quad("ConcertBeamPiece", LONG), quad("ConcertFacePiece", 2)
	beams = Swarm.new("ConcertBeams", #heads, { { Shape = beam, Material = beamMaterial, Clear = true } }, stage.Root)
	faces = Swarm.new("ConcertFaces", #heads, { { Shape = face, Material = glare, Clear = true } }, stage.Root)
	bodies = Swarm.new("ConcertHeads", #heads, { { Shape = barrel, Material = shell } }, stage.Root)

	local function row(name: string, count: number, from: Vector3, to: Vector3, tilt: number)
		for index = 1, count do
			local part = (index - 1) / (count - 1)
			local at = CFrame.new(from:Lerp(to, part)) * CFrame.Angles(math.rad(90 - tilt), 0, 0)
			table.insert(blinders, { At = at, Row = name, Across = part * 2 - 1 })
		end
	end
	row("Lip", 16, Vector3.new(-18.4, deck - 0.45, 0.32), Vector3.new(18.4, deck - 0.45, 0.32), 12)
	row("Sky", 12, Vector3.new(-16, roof + 0.1, -0.5), Vector3.new(16, roof + 0.1, -0.5), -20)
	row("Tank", 6, Vector3.new(-9.2, deck + 1.7, -9.9), Vector3.new(-3.6, deck + 1.7, -9.9), 6)
	row("Tank", 6, Vector3.new(3.6, deck + 1.7, -9.9), Vector3.new(9.2, deck + 1.7, -9.9), 6)
	bars = Swarm.new("ConcertBlinderFaces", #blinders, { { Shape = face, Material = blind, Clear = true } }, stage.Root)
	local boxes = Swarm.new("ConcertBlinders", #blinders, { { Shape = blinder, Material = shell } }, stage.Root)
	for index, lamp in blinders do
		boxes:Put(index, 1, lamp.At)
	end
	boxes:Show()

	local root = stage.Root
	wash("Spot", Vector3.new(0, 19, 30), Vector3.new(0, deck + 1.2, -2.1), 9, 60, 900, true, root)
	wash("KeyLeft", Vector3.new(-13, roof, 7), Vector3.new(-5, deck, -4), 62, 34, 210, true, root)
	wash("KeyRight", Vector3.new(13, roof, 7), Vector3.new(5, deck, -4), 62, 34, 210, true, root)
	wash("BackLeft", Vector3.new(-9, roof - 1, -12.5), Vector3.new(-5, deck, -2), 74, 30, 190, false, root)
	wash("BackRight", Vector3.new(9, roof - 1, -12.5), Vector3.new(5, deck, -2), 74, 30, 190, false, root)
	wash("Drums", Vector3.new(0, roof - 1, -4.6), Vector3.new(0, deck + 2.4, -9), 48, 20, 170, false, root)
end

-- One look: the way a head points, its colour and how bright it is.
type Look3 = (head: Head, now: Sheet.Now) -> (Vector3, Color3, number)

local function toward(head: Head, target: Vector3): Vector3
	return (target - head.At).Unit
end
-- A way from angles: `out` to the side, `forth` to the crowd, down from the roof or up from the floor.
local function aim(head: Head, out: number, forth: number): Vector3
	local up = if head.Down then -1 else 1
	return Vector3.new(math.tan(out), up, math.tan(forth)).Unit
end
local function saw(x: number): number
	return x - math.floor(x)
end
local function bump(phase: number, sharp: number): number
	return math.exp(-saw(phase) * sharp)
end

local LOOKS: { [string]: Look3 } = {}
-- The chest of the one whom the spot follows.
local followed = Vector3.new(0, Places.Deck + 1.3, -2)

-- Before it begins: red from behind, and searchlights over the sky.
function LOOKS.Intro(head, now)
	if head.Group == "Search" then
		local a = now.Clock * 0.35 + head.Index * 1.3
		return Vector3.new(math.sin(a) * 0.55, 1, 0.35 + 0.3 * math.cos(a * 0.8)).Unit, ICE, 0.75
	elseif head.Group == "Rear" or head.Group == "Floor" then
		local grow = math.clamp(now.In / 4, 0.12, 1)
		return aim(head, head.Across * 0.5 + 0.12 * math.sin(now.Clock * 0.4), 0.55), RED, 0.5 * grow
	end
	return aim(head, 0, -0.3), RED, if now.Left < 1 then 0.4 * now.Snare else 0
end

function LOOKS.Riff(head, now)
	local bar = now.Bar
	local side = if (bar + head.Index) % 2 == 0 then 1 else -1
	local swing = math.sin(now.Beat * math.pi / 2 + head.Index * 0.5) * 0.35
	local colour = if bar % 2 == 0 then AMBER else WHITE
	if head.Group == "Search" then
		return Vector3.new(head.Across * 0.4 + swing, 1, 0.4).Unit, WHITE, 0.6
	elseif head.Group == "Left" or head.Group == "Right" then
		local inward = if head.Group == "Left" then 1 else -1
		return Vector3.new(inward, 0.25 * math.sin(now.Beat * math.pi / 4 + head.Index), 0.55 + swing * 0.5).Unit, AMBER, 0.35 + 0.65 * now.Stroke
	end
	return aim(head, head.Across * 0.7 + swing * side, 0.45 + 0.25 * side), colour, 0.3 + 0.7 * bump(now.Beat, 2.2)
end

function LOOKS.Verse(head, now)
	-- Still fans in amber, blue from behind. Every second pair is out, and they change places on the bar.
	local on = (head.Index + math.floor(now.Bar / 2)) % 2 == 0
	if head.Group == "Rear" or head.Group == "Floor" then
		return aim(head, head.Across * 0.75 + 0.1 * math.sin(now.Clock * 0.5), 0.35), BLUE, 0.55 + 0.25 * now.Kick
	elseif head.Group == "Search" then
		return Vector3.new(head.Across * 0.5, 1, 0.2).Unit, BLUE, 0
	end
	return aim(head, -head.Across * 0.55 + 0.06 * math.sin(now.Clock * 0.6 + head.Index), 0.15), AMBER, if on then 0.42 + 0.3 * now.Snare else 0
end

function LOOKS.Build(head, now)
	-- They draw together to the middle and rise while the beat gets denser.
	local part = math.clamp(now.In / now.Section.Bars, 0, 1)
	local rate = if part < 0.5 then 1 elseif part < 0.88 then 2 else 4
	local flash = bump(now.Beat * rate, 3)
	-- The last beat before what comes is dark.
	local out = if now.Left < 0.25 then 0 else 1
	return aim(head, head.Across * (0.9 - 0.9 * part), -0.2 + 0.9 * part), AMBER:Lerp(WHITE, part), (0.25 + 0.75 * flash) * out
end

function LOOKS.Chorus(head, now)
	-- Wide open over the crowd, and one sweep a bar from the middle to the sides.
	local sweep = math.sin((now.Beat / 4) * 2 * math.pi)
	local colour = if head.Group == "Middle" or head.Group == "Left" or head.Group == "Right" then WHITE else GOLD
	local wave = bump(now.Beat / 2 - math.abs(head.Across) * 0.4, 2.0)
	if head.Group == "Search" then
		return Vector3.new(head.Across * 0.6 + sweep * 0.25, 1, 0.7).Unit, WHITE, 0.85
	elseif head.Group == "Left" or head.Group == "Right" then
		local inward = if head.Group == "Left" then 1 else -1
		return Vector3.new(inward * 0.5, 0.12 * head.Across + 0.2 * sweep, 1).Unit, colour, 0.4 + 0.6 * wave
	end
	return aim(head, head.Across * 0.95 + 0.25 * sweep, 0.85 + 0.2 * math.cos((now.Beat / 4) * 2 * math.pi + head.Index)), colour, 0.45 + 0.55 * wave
end

function LOOKS.Solo(head, now)
	-- A star of beams behind the one who plays.
	if head.Group == "Search" then
		return Vector3.new(head.Across * 0.4, 1, 0.4).Unit, ICE, 0.4
	elseif head.Group == "Floor" or head.Group == "Rear" then
		local turn = now.Beat * math.pi / 8 + head.Index * 0.52
		return aim(head, math.sin(turn) * 0.8, 0.45 + 0.3 * math.cos(turn)), if head.Index % 2 == 0 then ICE else VIOLET, 0.4 + 0.4 * now.Kick
	end
	local on = (head.Index + math.floor(now.Beat)) % 2 == 0
	return toward(head, followed + Vector3.new(0, 1.3, -2.6)), if on then WHITE else ICE, if on then 0.2 else 0.07
end

function LOOKS.Break(head, now)
	-- Quiet: blue beams that cross slowly over the lights of the crowd.
	local slow = now.Clock * 0.22 + head.Index * 0.5
	if head.Group == "Search" then
		return Vector3.new(math.sin(slow) * 0.35, 1, 0.5).Unit, ICE, 0.5
	elseif head.Group == "Middle" or head.Group == "Left" or head.Group == "Right" then
		return aim(head, 0, 0), VIOLET, 0
	end
	local rise = if now.Left < 1 then 1 - now.Left else 0
	return aim(head, math.sin(slow) * 0.7, 0.75 + 0.25 * math.cos(slow * 0.7)), BLUE:Lerp(VIOLET, 0.5 + 0.5 * math.sin(slow * 0.6)):Lerp(WHITE, rise), 0.38 + 0.6 * rise
end

function LOOKS.Finale(head, now)
	local aimed, _, bright = LOOKS.Chorus(head, now)
	local turn = (math.floor(now.Beat) + head.Index) % 3
	return aimed, if turn == 0 then WHITE elseif turn == 1 then GOLD else RED:Lerp(AMBER, 0.35), math.min(1, bright + 0.15)
end

function LOOKS.Outro(head, now)
	local open = math.clamp(now.In / 3, 0, 1)
	local fade = math.clamp(now.Left / 2.2, 0, 1)
	return aim(head, head.Across * (0.3 + 0.8 * open), 0.3 + 0.6 * open), WHITE:Lerp(GOLD, 0.4), (0.5 + 0.5 * now.Snare) * fade
end

-- How bright the lamps that face the crowd are.
local function blind(row: string, across: number, now: Sheet.Now): number
	local kind = now.Section.Kind
	local crash = now.Crash
	if kind == "Riff" then
		return if row == "Lip" then crash * 0.8 else 0.6 * bump(now.Beat / 2 + 0.5, 3) + crash * 0.5
	elseif kind == "Chorus" or kind == "Finale" then
		local snare = now.Snare * (if row == "Tank" then 0.8 else 0.4)
		return math.min(1, snare + crash * 0.9 + (if kind == "Finale" and row == "Sky" then 0.35 else 0))
	elseif kind == "Build" then
		return if now.Left < 1 and now.Left > 0.25 then bump(now.Beat * 4, 3) else 0
	elseif kind == "Verse" then
		return if row == "Tank" then now.Snare * 0.35 elseif row == "Lip" then crash * 0.4 else 0
	elseif kind == "Solo" then
		return if row == "Lip" then crash * 0.7 else 0
	elseif kind == "Outro" then
		return math.min(1, now.Snare * 0.5 + crash)
	elseif kind == "Intro" then
		-- One after another along the lip, like something that wakes up.
		return if now.Left < 4 and row == "Lip" then 0.4 * now.Kick else 0
	end
	return if now.Left < 0.5 then bump(now.Beat * 2, 3) else 0
end

-- Colours and strengths of what falls on the band: the front, the back, and the one spot on the singer.
local WASH: { [string]: { Front: Color3, Back: Color3, F: number, B: number, Spot: number } } = {
	Intro = { Front = RED, Back = RED, F = 0.05, B = 0.5, Spot = 0 },
	Riff = { Front = GOLD, Back = AMBER, F = 0.55, B = 1.2, Spot = 0.35 },
	Verse = { Front = AMBER, Back = BLUE, F = 0.55, B = 1.2, Spot = 0.9 },
	Build = { Front = AMBER, Back = AMBER, F = 0.35, B = 1.0, Spot = 0.8 },
	Chorus = { Front = GOLD, Back = WHITE, F = 0.7, B = 1.3, Spot = 0.8 },
	Solo = { Front = ICE, Back = VIOLET, F = 0.6, B = 1.3, Spot = 1 },
	Break = { Front = BLUE, Back = BLUE, F = 0.06, B = 0.55, Spot = 0.75 },
	Finale = { Front = GOLD, Back = WHITE, F = 0.8, B = 1.5, Spot = 0.8 },
	Outro = { Front = WHITE, Back = WHITE, F = 0.6, B = 1.3, Spot = 0.5 },
}

function Lights.Step(_: number, _: CFrame, now: Sheet.Now)
	local kind = now.Section.Kind
	local look = LOOKS[kind]
	local sum = 0
	for index, head in heads do
		local way, colour, bright = look(head, now)
		-- A lamp has a frame whose Y is the way it looks.
		local side = (if math.abs(way.Y) > 0.99 then Vector3.xAxis else Vector3.yAxis):Cross(way).Unit
		local turn = CFrame.fromMatrix(head.At, side, way, side:Cross(way))
		bodies:Put(index, 1, turn)
		if bright > 0.01 then
			beams:Put(index, 1, turn * CFrame.new(0, LONG / 2, 0), nil, colour, bright)
			faces:Put(index, 1, turn, nil, colour, bright)
			sum += bright
		else
			beams:Hide(index)
			faces:Hide(index)
		end
	end
	beams:Show()
	faces:Show()
	bodies:Show()

	local most = 0
	for index, lamp in blinders do
		local bright = blind(lamp.Row, lamp.Across, now)
		most = math.max(most, bright)
		if bright > 0.015 then
			bars:Put(index, 1, lamp.At, nil, Color3.new(1, 0.72, 0.42), bright)
		else
			bars:Hide(index)
		end
	end
	bars:Show()
	Lights.Blind = most

	local set = WASH[kind]
	local fade = if kind == "Outro" then math.clamp(now.Left / 2.2, 0.08, 1) elseif kind == "Build" and now.Left < 0.25 then 0.05 else 1
	local beat = 0.75 + 0.35 * now.Kick + 0.2 * now.Crash
	local function give(name: string, colour: Color3, strength: number)
		local lamp = washes[name]
		lamp.Light.Color = colour
		lamp.Light.Brightness = lamp.Base * strength * fade
		lamp.Light.Enabled = strength > 0.001
	end
	give("KeyLeft", set.Front, set.F * beat)
	give("KeyRight", set.Front, set.F * beat)
	give("BackLeft", set.Back, set.B * beat)
	give("BackRight", set.Back, set.B * beat)
	give("Drums", set.Front:Lerp(WHITE, 0.4), 0.5 + 0.5 * now.Snare)
	give("Spot", Color3.new(1, 0.93, 0.85), set.Spot)
	Lights.Colour = set.Front:Lerp(set.Back, 0.45)
	Lights.Strength = (0.10 + 0.75 * sum / #heads + 1.6 * most) * fade
	Pyro.Tint(Lights.Colour, Lights.Strength * 0.5)
end

-- The spot goes where the singer does, or the one who plays the solo.
function Lights.Follow(at: Vector3)
	followed = at
	local lamp = washes.Spot
	if lamp then
		lamp.Holder.CFrame = CFrame.lookAt(lamp.Holder.Position, at)
	end
end

return Lights
