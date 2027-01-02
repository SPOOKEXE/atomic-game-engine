--!native
--!strict
-- What the band plays on: two guitars, a bass, the drums, sticks and the microphone. Guitars lie along their own X with
-- the head at +X, strings towards +Z and the upper edge towards +Y; zero is between bridge and neck.

local Look = require(script.Parent.Parent.ConcertKit.Look)
local Mesh = require(script.Parent.Parent.ConcertKit.Mesh)

local Kit = {}

local V = Vector3.new
local V2 = Vector2.new

local LACQUER = [[
#pragma parameter vec4 Paint = 0.02, 0.02, 0.02, 1.0
#pragma parameter vec4 Trim = 0.7, 0.45, 0.15, 1.0
#pragma parameter float Metal = 0.0
#pragma parameter float Rough = 0.22
#pragma parameter float Edge = 0.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	o.Albedo = mix(Paint.rgb, Trim.rgb, Edge * smoothstep(0.25, 0.6, 1.0 - abs(i.Attributes[0].x)));
	o.Metalness = Metal; o.Roughness = Rough;
}
void Vertex(inout VertexInput v) { v.Attribute[0] = vec4(v.RestNormal.z, 0.0, 0.0, 0.0); }
]]

local looks: { [string]: Material } = {}

local function look(name: string, paint: Color3, metal: number, rough: number, trim: Color3?)
	local edge = trim or paint
	looks[name] = Look.Material(`ConcertKit{name}`, "ConcertLacquer", {
		Values = { Paint = Rect.new(paint.R, paint.G, paint.B, 1), Trim = Rect.new(edge.R, edge.G, edge.B, 1), Metal = metal, Rough = rough, Edge = if trim then 1 else 0 },
	})
end

-- Outlines run counter-clockwise seen from the strings' side.
local BODIES: { [string]: { Vector2 } } = {
	-- A V whose two wings point back.
	axel = { V2(0.16, 0.055), V2(0.10, 0.075), V2(-0.33, 0.25), V2(-0.37, 0.235), V2(-0.36, 0.19), V2(-0.17, 0.02), V2(-0.17, -0.02), V2(-0.36, -0.19), V2(-0.37, -0.235), V2(-0.33, -0.25), V2(0.10, -0.075), V2(0.16, -0.055) },
	-- A slanted star.
	vera = { V2(0.15, 0.05), V2(0.13, 0.13), V2(0.09, 0.145), V2(-0.02, 0.10), V2(-0.27, 0.235), V2(-0.31, 0.22), V2(-0.20, 0.03), V2(-0.24, -0.10), V2(-0.22, -0.15), V2(0.02, -0.125), V2(0.21, -0.18), V2(0.235, -0.155), V2(0.16, -0.05) },
	tor = { V2(0.17, 0.05), V2(0.23, 0.15), V2(0.19, 0.175), V2(0.02, 0.11), V2(-0.15, 0.13), V2(-0.31, 0.17), V2(-0.34, 0.13), V2(-0.29, 0.0), V2(-0.33, -0.15), V2(-0.28, -0.18), V2(-0.02, -0.135), V2(0.15, -0.16), V2(0.19, -0.13), V2(0.17, -0.05) },
}
Kit.Neck = { axel = 0.70, vera = 0.68, tor = 0.86 } :: { [string]: number }

local function part(name: string, b: Mesh.Builder, material: string, parent: Instance): { Part: MeshPart, Middle: CFrame }
	local shape = Mesh.Finish(b, name)
	local made = Mesh.Part(name, shape, looks[material], CFrame.identity, parent)
	return { Part = made, Middle = CFrame.new((shape.High + shape.Low) / 2) }
end

export type Thing = { { Part: MeshPart, Middle: CFrame } }

function Kit.Place(thing: Thing, at: CFrame)
	for _, piece in thing do
		piece.Part.CFrame = at * piece.Middle
	end
end

function Kit.Guitar(who: string, parent: Instance): Thing
	local long = Kit.Neck[who]
	local strings = if who == "tor" then 4 else 6
	local thing: Thing = {}
	local b = Mesh.New()
	Mesh.Plate(b, CFrame.identity, BODIES[who], V2(0.02, 0), 0.042, 0.007)
	-- The head, an arrow bent back a little.
	local head = CFrame.new(long, 0, 0.012) * CFrame.Angles(0, math.rad(11), 0)
	Mesh.Plate(b, head, { V2(0, 0.022), V2(0, -0.022), V2(0.04, -0.045), V2(0.19, -0.035), V2(0.235, 0.06), V2(0.03, 0.045) }, V2(0.09, 0), 0.016, 0.003)
	table.insert(thing, part(`{who}Body`, b, `{who}Paint`, parent))
	b = Mesh.New()
	-- The neck is round at the back, with the board on it.
	Mesh.Bar(b, V(0.10, 0, 0.012), V(long, 0, 0.014), 0.028, 10, false, 0.022)
	Mesh.Box(b, CFrame.new((0.10 + long) / 2 + 0.01, 0, 0.0315), V(long - 0.08, if strings == 4 then 0.052 else 0.05, 0.008))
	table.insert(thing, part(`{who}Neck`, b, "Ebony", parent))
	b = Mesh.New()
	for fret = 0, 21 do
		local x = long - (long + 0.075) * (1 - 2 ^ (-fret / 12))
		if x > 0.11 then
			Mesh.Box(b, CFrame.new(x, 0, 0.0362), V(0.0022, 0.049, 0.0018))
		end
	end
	for index = 1, strings do
		local y = (index - (strings + 1) / 2) * (0.040 / (strings - 1))
		Mesh.Bar(b, V(-0.075, y * 1.25, 0.0405), V(long, y, 0.0395), if strings == 4 then 0.0011 else 0.0007, 4)
		local side = if index % 2 == 0 then 1 else -1
		local peg = head * CFrame.new(0.035 + index * 0.024, side * 0.03, 0)
		Mesh.Bar(b, peg.Position, peg:PointToWorldSpace(V(0, side * 0.035, 0)), 0.0065, 8, true)
	end
	-- Bridge, pickups, knobs and strap pins.
	Mesh.Box(b, CFrame.new(-0.078, 0, 0.028), V(0.022, 0.082, 0.014))
	Mesh.Box(b, CFrame.new(-0.115, 0, 0.027), V(0.012, 0.09, 0.012))
	for _, x in { -0.045, 0.075 } do
		Mesh.Box(b, CFrame.new(x, 0, 0.026), V(0.038, 0.076, 0.016))
	end
	for index = 0, 2 do
		Mesh.Turn(b, CFrame.new(-0.13 - index * 0.035, -0.075 - index * 0.018, 0.02) * CFrame.Angles(math.rad(90), 0, 0), { V2(0.012, 0), V2(0.011, 0.016), V2(0.001, 0.017) }, 12)
	end
	table.insert(thing, part(`{who}Strings`, b, "Chrome", parent))
	return thing
end

-- The strap of a guitar: over the left shoulder. It is a band between two pins, made for that body's size.
function Kit.Strap(who: string, points: { Vector3 }, outs: { Vector3 }, parent: Instance): Thing
	local b = Mesh.New()
	for index, at in points do
		local way = (points[math.min(index + 1, #points)] - points[math.max(index - 1, 1)]).Unit
		local out = outs[index].Unit
		local side = way:Cross(out).Unit * 0.028
		Mesh.Point(b, at - side, out, 0, index)
		Mesh.Point(b, at + side, out, 1, index)
		Mesh.Point(b, at + side, -out, 0, index)
		Mesh.Point(b, at - side, -out, 1, index)
	end
	for index = 0, #points - 2 do
		local a, c = index * 4, index * 4 + 4
		Mesh.Triangle(b, a, a + 1, c)
		Mesh.Triangle(b, a + 1, c + 1, c)
		Mesh.Triangle(b, a + 2, a + 3, c + 2)
		Mesh.Triangle(b, a + 3, c + 3, c + 2)
	end
	return { part(`{who}Strap`, b, "Leather", parent) }
end

function Kit.Stick(name: string, parent: Instance): Thing
	local b = Mesh.New()
	-- From the hand at zero to the tip along +X.
	Mesh.Bar(b, V(-0.10, 0, 0), V(0.26, 0, 0), 0.0075, 7, true)
	Mesh.Bar(b, V(0.26, 0, 0), V(0.32, 0, 0), 0.0075, 7, true, 0.004)
	return { part(name, b, "Wood", parent) }
end

function Kit.Microphone(parent: Instance): Thing
	local b = Mesh.New()
	-- Its head is at zero and its handle along -Y.
	Mesh.Turn(b, CFrame.identity, { V2(0.010, -0.20), V2(0.012, -0.195), V2(0.0185, -0.05), V2(0.024, -0.04), V2(0.024, -0.035) }, 14)
	local black = part("Microphone", b, "Black", parent)
	b = Mesh.New()
	Mesh.Turn(b, CFrame.identity, { V2(0.024, -0.036), V2(0.027, -0.02), V2(0.026, 0.0), V2(0.018, 0.016), V2(0.002, 0.021) }, 16)
	return { black, part("MicrophoneHead", b, "Chrome", parent) }
end

-- Where each drum is struck, from where the drummer sits, and which way its skin or metal looks.
local D = {
	Snare = { V(0.17, 0.68, 0.42), 0.18, 0.15 },
	Tom = { V(0.22, 0.92, 0.74), 0.155, 0.24 },
	Tom2 = { V(-0.18, 0.92, 0.74), 0.165, 0.26 },
	Floor = { V(-0.55, 0.66, 0.38), 0.20, 0.38 },
	Hat = { V(0.58, 0.93, 0.46), 0.18, 0 },
	Ride = { V(-0.70, 1.02, 0.62), 0.27, 0 },
	Crash = { V(0.58, 1.34, 0.80), 0.22, 0 },
	Crash2 = { V(-0.50, 1.38, 0.90), 0.23, 0 },
}
Kit.Drums = {} :: { [string]: Vector3 }
for name, drum in D :: { [string]: { any } } do
	Kit.Drums[name] = drum[1]
end
Kit.Seat = 0.50

local cymbals: { [string]: Thing } = {}
local function tilt(name: string): CFrame
	local at = (D :: any)[name][1] :: Vector3
	if name == "Hat" or name == "Snare" or name == "Floor" then
		return CFrame.new(at)
	end
	-- Towards the one who plays.
	return CFrame.new(at) * CFrame.Angles(math.rad(if name == "Tom" or name == "Tom2" then -22 else -16), 0, math.rad(at.X * -14))
end

function Kit.MakeDrums(at: CFrame, parent: Instance)
	local shell, skin, hoop, stand = Mesh.New(), Mesh.New(), Mesh.New(), Mesh.New()
	local function drum(frame: CFrame, radius: number, deep: number, lugs: number)
		Mesh.Turn(shell, frame, { V2(radius, -deep), V2(radius, -0.012) }, 28)
		Mesh.Turn(skin, frame, { V2(radius * 0.985, -0.002), V2(0.001, 0) }, 28)
		Mesh.Turn(skin, frame * CFrame.new(0, -deep, 0) * CFrame.Angles(math.pi, 0, 0), { V2(radius * 0.985, -0.002), V2(0.001, 0) }, 28)
		for _, y in { 0, -deep } do
			Mesh.Turn(hoop, frame * CFrame.new(0, y, 0), { V2(radius + 0.002, -0.02), V2(radius + 0.014, -0.018), V2(radius + 0.014, 0.009), V2(radius + 0.002, 0.011), V2(radius - 0.004, 0.0) }, 28)
		end
		for lug = 1, lugs do
			local a = lug / lugs * 2 * math.pi
			local x, z = math.cos(a) * (radius + 0.012), math.sin(a) * (radius + 0.012)
			Mesh.Bar(hoop, frame:PointToWorldSpace(V(x, -0.01, z)), frame:PointToWorldSpace(V(x, -deep + 0.01, z)), 0.005, 5)
			Mesh.Box(hoop, frame * CFrame.Angles(0, -a, 0) * CFrame.new(radius + 0.008, -deep / 2, 0), V(0.018, 0.05, 0.02))
		end
	end
	for _, name in { "Snare", "Tom", "Tom2", "Floor" } do
		local spec = (D :: any)[name]
		drum(tilt(name), spec[2], spec[3], 8)
	end
	-- Two bass drums, their fronts to the crowd.
	for side = -1, 1, 2 do
		drum(CFrame.new(side * 0.29, 0.29, 1.16) * CFrame.Angles(math.rad(90), 0, 0), 0.28, 0.44, 10)
	end
	local function leg(foot: Vector3, top: Vector3)
		Mesh.Bar(stand, foot + V(0, 0.32, 0), top, 0.011, 7)
		for step = 0, 2 do
			local a = step / 3 * 2 * math.pi + 0.5
			Mesh.Bar(stand, foot + V(0, 0.32, 0), foot + V(math.cos(a) * 0.26, 0.01, math.sin(a) * 0.26), 0.009, 5)
		end
	end
	leg(V(0.17, 0, 0.42), V(0.17, 0.52, 0.42))
	leg(V(0.62, 0, 0.5), V(0.58, 1.02, 0.46))
	leg(V(-0.86, 0, 0.86), V(-0.70, 1.02, 0.62))
	leg(V(0.80, 0, 1.0), V(0.58, 1.35, 0.80))
	leg(V(-0.78, 0, 1.12), V(-0.50, 1.39, 0.90))
	leg(V(0.02, 0, 0.98), V(0.02, 0.78, 0.92))
	Mesh.Bar(stand, V(-0.18, 0.76, 0.92), V(0.22, 0.76, 0.92), 0.012, 7)
	for step = 0, 2 do
		local a = step / 3 * 2 * math.pi
		local foot = V(-0.55 + math.cos(a) * 0.22, 0, 0.38 + math.sin(a) * 0.22)
		Mesh.Bar(stand, foot, foot + V(0, 0.5, 0), 0.008, 6)
	end
	-- Two over the whole kit and one before each large drum, for the engineer at the desk.
	for side = -1, 1, 2 do
		Mesh.Bar(stand, V(side * 1.15, 0, 0.9), V(side * 1.15, 1.75, 0.9), 0.012, 7)
		Mesh.Bar(stand, V(side * 1.15, 1.75, 0.9), V(side * 0.45, 1.98, 0.6), 0.009, 7)
		Mesh.Bar(stand, V(side * 0.45, 1.98, 0.6), V(side * 0.40, 1.86, 0.58), 0.014, 8, true)
	end
	for name, spec in { { "ConcertShells", shell, "Shell" }, { "ConcertSkins", skin, "Skin" }, { "ConcertHoops", hoop, "Chrome" }, { "ConcertStands", stand, "Chrome" } } :: { { any } } do
		local thing: Thing = { part(spec[1], spec[2], spec[3], parent) }
		Kit.Place(thing, at)
	end
	local seat = Mesh.New()
	Mesh.Turn(seat, CFrame.new(0, Kit.Seat, -0.02), { V2(0.01, -0.09), V2(0.17, -0.09), V2(0.185, -0.05), V2(0.17, -0.01), V2(0.01, 0) }, 20)
	Mesh.Bar(seat, V(0, 0.05, -0.02), V(0, Kit.Seat - 0.05, -0.02), 0.02, 8)
	Kit.Place({ part("ConcertSeat", seat, "Leather", parent) }, at)
	for _, name in { "Hat", "Ride", "Crash", "Crash2" } do
		local radius = (D :: any)[name][2] :: number
		local b = Mesh.New()
		local function plate(lift: number, turned: number)
			local line = { V2(radius, -0.030), V2(radius * 0.6, -0.012), V2(radius * 0.24, 0), V2(radius * 0.2, 0.012), V2(radius * 0.1, 0.026), V2(0.006, 0.028) }
			local frame = CFrame.new(0, lift, 0) * CFrame.Angles(turned, 0, 0)
			Mesh.Turn(b, frame, line, 30)
			-- Its under side.
			local under = {}
			for index = #line, 1, -1 do
				table.insert(under, line[index] - Vector2.new(0, 0.002))
			end
			Mesh.Turn(b, frame, under, 30)
		end
		plate(0, 0)
		if name == "Hat" then
			plate(-0.05, math.pi)
		end
		cymbals[name] = { part(`Concert{name}`, b, "Brass", parent) }
		Kit.Place(cymbals[name], at * tilt(name))
	end
end

-- A cymbal swings after it was struck: `age` seconds ago, or never.
function Kit.Swing(at: CFrame, name: string, age: number)
	local thing = cymbals[name]
	if thing then
		local amount = if name == "Hat" then 0.03 else 0.30
		local angle = if age < 4 then amount * math.exp(-age * 1.8) * math.sin(age * 13) else 0
		Kit.Place(thing, at * tilt(name) * CFrame.Angles(angle, 0, angle * 0.4))
	end
end

function Kit.Make()
	Look.Shader("ConcertLacquer", LACQUER)
	look("axelPaint", Color3.new(0.62, 0.58, 0.50), 0, 0.2, Color3.new(0.02, 0.02, 0.02))
	look("veraPaint", Color3.new(0.10, 0.004, 0.004), 0, 0.15, Color3.new(0.55, 0.32, 0.08))
	look("torPaint", Color3.new(0.012, 0.012, 0.014), 0, 0.18, Color3.new(0.45, 0.42, 0.38))
	look("Ebony", Color3.new(0.035, 0.018, 0.010), 0, 0.35)
	look("Chrome", Color3.new(0.62, 0.62, 0.62), 1, 0.16)
	look("Brass", Color3.new(0.82, 0.50, 0.16), 1, 0.24)
	look("Leather", Color3.new(0.02, 0.017, 0.014), 0, 0.5)
	look("Black", Color3.new(0.012, 0.012, 0.012), 0.2, 0.4)
	look("Wood", Color3.new(0.42, 0.26, 0.12), 0, 0.5)
	look("Shell", Color3.new(0.07, 0.005, 0.004), 0.3, 0.16)
	look("Skin", Color3.new(0.55, 0.53, 0.48), 0, 0.5)
end

return Kit
