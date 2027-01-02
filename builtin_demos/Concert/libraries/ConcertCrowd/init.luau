--!native
--!strict
--!optimize 2
-- The people before the stage: one `InstanceGroup` of some thousands, all moved by one vertex shader. A song sheet's
-- parts say what they do; chance says who of them does it.

local Look = require(script.Parent.ConcertKit.Look)
local Mesh = require(script.Parent.ConcertKit.Mesh)
local Swarm = require(script.Parent.ConcertKit.Swarm)
local Lights = require(script.Parent.ConcertLights)
local Pyro = require(script.Parent.ConcertPyro)
local Places = require(script.Parent.ConcertShow.Places)
local Sheet = require(script.Parent.ConcertShow.Sheet)
local Types = require(script.Parent.ConcertShow.Types)
local Shape = require(script.Shape)
local Fans = require(script.Fans)

local Crowd = {}

local SHADER = [[
#pragma texture picture
// The beat of the song, and what share of the people jumps, throws the head and claps.
#pragma parameter vec4 Move = 0.0, 0.0, 0.0, 0.0
// What share has an arm up, both arms up, and a light in the hand, and how far all sway.
#pragma parameter vec4 Arms = 0.3, 0.0, 0.0, 0.0
// The light of the stage on them, and of the fire.
#pragma parameter vec4 Stage = 1.0, 0.6, 0.3, 0.2
#pragma parameter float Fire = 0.0
void Vertex(inout VertexInput v) {
// The shader of the points is given the text of this function alone, so what it calls are macros. BRING turns as the
// shortest turn from one way to another does. In a group the origin of a point is the mesh's own zero, here the feet.
#define CHANCE(r, n) fract(sin((r) * 911.7 + (n) * 37.31) * 43758.5453)
#define BRING(p, f, t) ((p) * dot(f, t) + cross(cross(f, t), (p)) + cross(f, t) * dot(cross(f, t), (p)) / max(1.0 + dot(f, t), 0.02))
#define NOD(p, a) vec3((p).x, (p).y * cos(a) - (p).z * sin(a), (p).y * sin(a) + (p).z * cos(a))
#define LEAN(p, a) vec3((p).x * cos(a) - (p).y * sin(a), (p).x * sin(a) + (p).y * cos(a), (p).z)
	vec4 own = v.Attribute[0], a1 = v.Attribute[1], a2 = v.Attribute[2];
	float r = v.Random;
	vec4 home = vec4(-v.Rotation.xyz, v.Rotation.w);
	vec3 p = v.Local, n = TurnToWorld(home, v.Normal);
	float side = own.z < 0.0 ? -1.0 : 1.0;
	float upper = abs(own.z), fore = abs(own.w);
	vec3 mirror = vec3(side, 1.0, 1.0);
	vec3 shoulder = a1.xyz * mirror, elbow = a2.xyz * mirror;
	// Nobody is quite on the beat.
	float beat = Move.x - 0.05 - 0.16 * CHANCE(r, 1.0);
	float phase = fract(beat), pulse = 0.5 + 0.5 * cos(6.2832 * phase);
	float half_ = fract(beat * 0.5);
	bool right = side < 0.0;

	// What this one does.
	bool jumps = CHANCE(r, 2.0) < Move.y, bangs = CHANCE(r, 3.0) < Move.z, claps = CHANCE(r, 4.0) < Move.w;
	float raised = CHANCE(r, 5.0);
	bool both = raised < Arms.y, one = raised < Arms.x + Arms.y && right;
	bool holds = CHANCE(r, 6.0) < Arms.z;

	float idle = sin(v.Time * (0.6 + r) + r * 40.0);
	vec3 up = normalize(vec3(0.30 * side, -0.93, 0.12 + 0.05 * idle)), low = normalize(vec3(-0.12 * side, -0.55 - 0.2 * CHANCE(r, 7.0), 0.75));
	if (claps) {
		float shut = pow(pulse, 2.0);
		float high = CHANCE(r, 8.0) < 0.6 ? 1.0 : 0.0;
		up = normalize(vec3((0.34 - 0.16 * shut) * side, mix(-0.25, 0.8, high), 0.6));
		low = normalize(vec3((0.10 - 0.46 * shut) * side, mix(0.6, 1.0, high), mix(0.6, 0.12, high)));
	} else if (both || one) {
		// A fist or horns thrown up on the beat, a little way down between.
		float push = pow(pulse, 1.5) * (0.6 + 0.4 * CHANCE(r, 9.0));
		up = normalize(vec3((0.30 - 0.12 * push) * side, 0.55 + 0.6 * push, 0.5 - 0.3 * push));
		low = normalize(vec3((0.02 + 0.2 * (CHANCE(r, 10.0) - 0.5)) * side, 1.0, 0.45 - 0.42 * push));
	}
	if (holds && right) {
		float w = sin(3.1416 * beat * 0.5 + r) * 0.22 * Arms.w;
		up = normalize(vec3(0.2 * side + w, 0.8, 0.45)); low = normalize(vec3(w * 1.4, 1.0, 0.12));
	}
	vec3 upRest = normalize(elbow - shoulder), lowRest = normalize(vec3(0.58 * side, -0.55, 0.60));
	vec3 bent = shoulder + BRING(p - shoulder, upRest, up);
	vec3 joint = shoulder + BRING(elbow - shoulder, upRest, up);
	vec3 far = joint + BRING(p - elbow, lowRest, low);
	p = mix(mix(p, bent, upper), far, fore);
	n = mix(mix(n, BRING(n, upRest, up), upper), BRING(n, lowRest, low), fore);

	// Head and back.
	vec3 neck = vec3(0.0, a2.w, 0.01), hip = vec3(0.0, a1.w, 0.0);
	float nod = 0.10 * pulse + 0.05 * idle, bow = 0.02 * idle;
	if (bangs) { nod = 0.75 * pulse - 0.25; bow = 0.30 * pulse; }
	if (CHANCE(r, 11.0) < 0.75 && !bangs) nod -= 0.22;
	p = mix(p, neck + NOD(p - neck, nod), own.y); n = mix(n, NOD(n, nod), own.y);
	p = mix(p, hip + NOD(p - hip, bow), own.x); n = mix(n, NOD(n, bow), own.x);
	float sway = Arms.w * 0.10 * sin(3.1416 * beat * 0.5) + 0.02 * idle;
	p = LEAN(p, sway * step(0.4, p.y) * 0.8); 
	if (jumps) p.y += 0.24 * max(0.0, sin(3.1416 * phase)) * (0.6 + 0.6 * CHANCE(r, 12.0));
	else p.y -= 0.03 * pulse * smoothstep(0.3, 0.9, p.y) * step(0.01, Move.y + Move.z + Arms.x);

	v.Position = v.Origin + TurnToWorld(v.Rotation, p);
	v.Normal = TurnToWorld(v.Rotation, n);
	// A light in a hand, and how far from the stage this one stands.
	v.Attribute[0] = vec4(holds && right ? smoothstep(0.85, 0.99, fore) : 0.0, r, 0.0, 0.0);
	v.Attribute[1] = vec4(v.Local - elbow - lowRest * 0.38, 0.0);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 seen = texture(picture, i.MeshUV).rgb;
	o.Albedo = seen * i.Tint.rgb;
	o.Roughness = 0.75;
	vec3 n = i.Normal;
	// The whole width of the stage shines on them, and the fire over it.
	vec3 way = vec3(clamp(i.WorldPosition.x, -14.0, 14.0), 7.0, -3.0) - i.WorldPosition;
	float far = dot(way, way);
	way = normalize(way);
	float facing = max(dot(n, way) * 0.85 + 0.15, 0.0);
	vec3 light = (Stage.rgb * Stage.w + vec3(1.0, 0.42, 0.11) * Fire) * facing * 420.0 / (far + 260.0);
	float rim = pow(1.0 - max(dot(n, i.View), 0.0), 2.0) * max(dot(-i.View, way), 0.0);
	light += (Stage.rgb * Stage.w + vec3(1.0, 0.42, 0.11) * Fire) * rim * 260.0 / (far + 260.0);
	// What is held up: a small flame, or the lamp of a phone, and its shine on the fingers.
	float held = length(i.Attributes[1].xyz);
	vec3 lamp = mix(vec3(1.0, 0.62, 0.26), vec3(0.75, 0.88, 1.0), step(0.55, fract(i.Attributes[0].y * 7.3)));
	o.Emissive = o.Albedo * light + lamp * i.Attributes[0].x * (smoothstep(0.055, 0.03, held) * 9.0 + 0.7 * exp(-held * 20.0));
}
]]

type Person = { At: Vector3, Body: number }
local people: { Person } = {}
local swarm: Swarm.Swarm
local material: Material
local seenFrom = Vector3.one * 1e6
local LEVELS = Shape.Levels
-- How far from the eye each fineness goes.
local REACH = { 4.5, 11, 26 }
Crowd.Triangles = 0
local triangles: { number } = {}

-- Rows that get looser towards the back, with room for the towers.
local function strew(count: number)
	local z, number = Places.Rail + 0.75, 0
	while #people < count and z < 170 do
		local apart = 0.60 + z * 0.0075
		local half = math.min(19 + z * 0.75, 48)
		local steps = math.floor(half * 2 / apart)
		for step = 0, steps do
			number += 1
			local x = -half + (step + 0.5 * (Mesh.Chance(1, number) - 0.5) + (number % 2) * 0.25) * apart
			local deep = z + (Mesh.Chance(2, number) - 0.5) * apart * 0.7
			local tower = math.abs(math.abs(x) - 21) < 1.6 and math.abs(deep - 34) < 1.6
			local desk = math.abs(x) < 4.2 and deep > 43 and deep < 50
			-- The edge of a crowd is loose.
			local edge = (math.abs(x) - half * 0.86) / (half * 0.14)
			if tower or desk or Mesh.Chance(9, number) < edge * 0.7 or Mesh.Chance(4, number) < z * 0.002 then
				continue
			end
			table.insert(people, { At = Vector3.new(x, 0, deep), Body = math.floor(Mesh.Chance(6, number) * #Fans * 0.9999) + 1 })
			if #people >= count then
				return
			end
		end
		z += apart * 0.95
	end
end

function Crowd.Build(stage: Types.Stage)
	Look.Shader("ConcertCrowd", SHADER)
	material = Look.Material("ConcertPeople", "ConcertCrowd", { Pictures = { picture = "people/fans" } })
	local shapes = Shape.Make(stage.Root, stage.Pause)
	local kinds: { Swarm.Kind } = {}
	for index, shape in shapes do
		-- All have the same box, so each can stand in for another.
		kinds[index] = { Shape = shape, Material = material }
		triangles[index] = shape.Triangles
	end
	strew(stage.People)
	swarm = Swarm.new("ConcertCrowd", #people, kinds, stage.Root)
	for index, person in people do
		-- They face the middle of the stage, more or less.
		local to = Vector3.new(person.At.X * 0.35, 0, -4) - person.At
		local turn = math.atan2(to.X, to.Z) + (Mesh.Chance(12, index) - 0.5) * 0.5
		local tall = 0.94 + 0.11 * Mesh.Chance(13, index)
		local shade = 0.55 + 0.6 * Mesh.Chance(14, index)
		swarm:Put(index, (person.Body - 1) * LEVELS + LEVELS, CFrame.new(person.At) * CFrame.Angles(0, turn, 0), Vector3.one * tall, Color3.new(math.min(shade, 1), math.min(shade * 0.97, 1), math.min(shade * 0.94, 1)))
	end
	swarm:Show()
	print(`Concert: {#people} people, {triangles[1]} to {triangles[LEVELS]} triangles each`)
end

-- Gives each person the fineness that the distance to the eye wants.
local function refine(eye: Vector3)
	if (eye - seenFrom).Magnitude < 1.2 then
		return
	end
	seenFrom = eye
	local sum = 0
	for index, person in people do
		local far = (person.At - eye).Magnitude
		local level = if far < REACH[1] then 1 elseif far < REACH[2] then 2 elseif far < REACH[3] then 3 else 4
		local kind = (person.Body - 1) * LEVELS + level
		sum += triangles[kind]
		swarm:Swap(index, kind)
	end
	Crowd.Triangles = sum
	swarm:Show()
end

type Mood = { Jump: number, Bang: number, Clap: number, Arm: number, Both: number, Lights: number, Sway: number }
local MOODS: { [string]: Mood } = {
	Intro = { Jump = 0, Bang = 0, Clap = 0, Arm = 0.12, Both = 0.03, Lights = 0.03, Sway = 0.3 },
	Riff = { Jump = 0.45, Bang = 0.4, Clap = 0, Arm = 0.5, Both = 0.1, Lights = 0.01, Sway = 0 },
	Verse = { Jump = 0, Bang = 0.45, Clap = 0, Arm = 0.22, Both = 0.03, Lights = 0.02, Sway = 0.1 },
	Build = { Jump = 0.1, Bang = 0.1, Clap = 0.35, Arm = 0.5, Both = 0.08, Lights = 0.02, Sway = 0 },
	Chorus = { Jump = 0.6, Bang = 0.12, Clap = 0, Arm = 0.55, Both = 0.2, Lights = 0.02, Sway = 0 },
	Solo = { Jump = 0.05, Bang = 0.55, Clap = 0, Arm = 0.35, Both = 0.08, Lights = 0.03, Sway = 0.1 },
	Break = { Jump = 0, Bang = 0, Clap = 0, Arm = 0.05, Both = 0.02, Lights = 0.5, Sway = 1 },
	Finale = { Jump = 0.8, Bang = 0.1, Clap = 0, Arm = 0.5, Both = 0.35, Lights = 0.02, Sway = 0 },
	Outro = { Jump = 0.25, Bang = 0.2, Clap = 0, Arm = 0.35, Both = 0.5, Lights = 0.02, Sway = 0 },
}

function Crowd.Step(clock: number, eye: CFrame, now: Sheet.Now)
	refine(eye.Position)
	local mood = MOODS[now.Section.Kind]
	local clap = mood.Clap
	-- With the drums alone, before it all begins, everybody claps.
	if now.Section.Kind == "Intro" and now.Left < 4 then
		clap = 0.7
	elseif now.Section.Kind == "Build" and now.Left < 2 then
		clap = 0
	end
	material:SetMaterialParameter("Move", Rect.new(now.Beat, mood.Jump, mood.Bang, clap))
	local colour = Lights.Colour
	material:SetMaterialParameter("Stage", Rect.new(colour.R, colour.G, colour.B, math.max(Lights.Strength * 0.4, if now.Section.Kind == "Outro" then 0 else 0.3)))
	material:SetMaterialParameter("Fire", math.min(Pyro.Glow * 0.08, 1.4) + Pyro.Flash)
	local lights, sway = mood.Lights, mood.Sway
	if now.Section.Kind == "Outro" then
		-- As the stage goes dark the field lights up.
		local dark = math.clamp((5 - now.Left) / 3, 0, 1)
		lights, sway = lights + 0.55 * dark, dark
	end
	material:SetMaterialParameter("Arms", Rect.new(mood.Arm, mood.Both, lights, sway))
end

return Crowd
