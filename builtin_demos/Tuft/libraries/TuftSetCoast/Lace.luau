--!strict
-- The white of the sea: a net of strings and bubbles that lies on the water, close at the rock and where a crest breaks,
-- and thinner the longer it has drifted. The engine's own foam covers all of a shallow evenly, which from near is a
-- white sheet with a cut edge, so the sea of the coast has none of it.
--
-- The net is a see-through sheet a hand over the water. It rides on the engine's waves because its shader does the same
-- sums: a swell is a few waves that follow from the properties of its body and from the world's time.

local Pace = require(script.Parent.Parent.TuftShow.Pace)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Lace = {}

export type Swell = { Height: number, Count: number, Steepness: number, Length: number, Direction: number, Spread: number, Depth: number }
type Wave = { X: number, Z: number, Number: number, Rise: number, Turning: number, Start: number }

-- Where the engine starts each wave of a body whose seed is 1, in turns.
local STARTS = { 0.0412953, 0.8656755, 0.5625774, 0.2622158, 0.678561, 0.809854, 0.1161933, 0.3139952 }

-- The waves of a swell and how sharp their crests are, as `MakeWaves` in engine/water/Waves.cpp has them.
local function Waves(swell: Swell): ({ Wave }, number)
	local waves: { Wave } = {}
	local length, energy, slope = swell.Length, 0, 0
	for index = 0, swell.Count - 1 do
		local turn = math.rad(swell.Direction + ((0.5 + index * 0.61803399) % 1 * 2 - 1) * swell.Spread)
		local k = 2 * math.pi / length
		waves[index + 1] = {
			X = math.cos(turn), Z = math.sin(turn), Number = k, Rise = length,
			Turning = math.sqrt(9.81 * k * math.tanh(k * swell.Depth)), Start = STARTS[index + 1] * 2 * math.pi,
		}
		energy += 0.5 * length * length
		length *= 0.74
	end
	for _, wave in waves do
		wave.Rise = math.min(wave.Rise * swell.Height * 0.25 / math.sqrt(energy), 0.142 * math.pi / wave.Number)
		slope += wave.Rise * wave.Number
	end
	return waves, swell.Steepness * math.min(0.85 / slope, 1)
end

local SOURCE = [[
#pragma parameter vec4 first = 0, 0, 0, 0 // the phases of the waves now, at the zero of the sheet
#pragma parameter vec4 second = 0, 0, 0, 0
#pragma parameter float clock = 0 // seconds
// The engine takes this function alone into the vertex stage, so all it needs stands in it.
void Vertex(inout VertexInput v) {
	const int WAVES = @COUNT;
	const vec4 SHAPE[WAVES] = vec4[WAVES](@SHAPES); // the way it runs, radians a metre, metres of rise
	const float TURNING[WAVES] = float[WAVES](@TURNINGS); // radians a second
	const float SHARP = @SHARP;
	vec2 rest = v.UV;
	float broken = 0.0, high = -10.0;
	// Now, and at four moments before: foam stays with the water it was made on, and the wave runs on from under it.
	for (int back = 0; back < 5; ++back) {
		float ago = 0.42 * float(back);
		vec3 offset = vec3(0.0);
		float xx = 0.0, xy = 0.0, xz = 0.0, zz = 0.0, zy = 0.0;
		for (int k = 0; k < WAVES; ++k) {
			vec4 wave = SHAPE[k];
			float angle = wave.z * dot(wave.xy, rest) + (k < 4 ? first[k] : second[k - 4]) + TURNING[k] * ago;
			float up = cos(angle), side = sin(angle);
			float reach = wave.w * SHARP;
			offset += vec3(-wave.x * reach * side, wave.w * up, -wave.y * reach * side);
			float squeeze = reach * wave.z * up, slope = wave.w * wave.z * side;
			xx -= squeeze * wave.x * wave.x;
			xz -= squeeze * wave.x * wave.y;
			zz -= squeeze * wave.y * wave.y;
			xy -= slope * wave.x;
			zy -= slope * wave.y;
		}
		vec3 normal = vec3(xz * zy - (1.0 + zz) * xy, (1.0 + zz) * (1.0 + xx) - xz * xz, xz * xy - zy * (1.0 + xx));
		// The surface is squeezed together where a wave is about to break.
		float breaks = smoothstep(0.3, 0.6, 1.0 - normal.y);
		broken = max(broken, back == 0 ? breaks : breaks * (0.72 - 0.14 * float(back)));
		high = max(high, offset.y - 0.12 * float(back));
		if (back == 0) {
			v.Position += offset + vec3(0.0, v.Attribute[0].y, 0.0);
			v.Normal = normalize(normal);
		}
	}
	v.Attribute[0] = vec4(v.Attribute[0].x, high, broken * @CREST * v.Attribute[0].z, 0.0);
}

const float REACH = @REACH;
float Dot(vec2 p) {
	vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
	q += dot(q, vec3(q.y, q.z, q.x) + 33.33);
	return fract((q.x + q.y) * q.z);
}
float Grain(vec2 p) {
	vec2 cell = floor(p), t = fract(p);
	t = t * t * (3.0 - 2.0 * t);
	return mix(mix(Dot(cell), Dot(cell + vec2(1.0, 0.0)), t.x), mix(Dot(cell + vec2(0.0, 1.0)), Dot(cell + vec2(1.0, 1.0)), t.x), t.y);
}
// How far a place is from the strings between bubbles one wide: 0 on a string, about 1 in the middle of a hole. The
// bubbles push each other about.
float Hole(vec2 p, float salt) {
	vec2 cell = floor(p), part = p - cell;
	float near = 8.0, next = 8.0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			vec2 beside = vec2(x, y);
			float own = Dot(cell + beside + salt), more = Dot(cell + beside + salt + 71.0);
			vec2 middle = 0.5 + 0.38 * vec2(sin(6.283 * own + clock * (0.3 + 0.5 * more)), cos(6.283 * more + clock * (0.3 + 0.5 * own)));
			float away = length(beside + middle - part);
			next = min(next, max(near, away));
			near = min(near, away);
		}
	return next - near;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 place = i.MeshUV;
	float shore = i.Attributes[0].x, high = i.Attributes[0].y, crest = i.Attributes[0].z;
	float broad = Grain(place * 0.31 + vec2(clock * 0.04, 3.0)), middling = Grain(place * 0.93 + 17.0);
	// How far from the rock the last wave has thrown it: in tongues, and further the higher it stood.
	float reach = REACH * (0.15 + 1.7 * broad) * (0.75 + 0.5 * middling) * clamp(0.75 + high * 0.55, 0.45, 1.5);
	float near = clamp(1.0 - shore / reach, 0.0, 1.0);
	float cover = max(near * near * 0.55 + near * 0.5, crest * (0.55 + 0.75 * middling));
	// Shreds of earlier waves drift off beyond that.
	float shreds = smoothstep(0.42, 0.75, Grain(place * 0.24 + vec2(90.0, clock * 0.05)) * 0.7 + middling * 0.3);
	cover = max(cover, shreds * 0.46 * smoothstep(REACH * 3.4, REACH * 0.8, shore));
	if (cover < 0.02) discard;
	cover = min(cover, 1.0);

	float pixel = max(length(dFdx(place)), length(dFdy(place)));
	vec2 bent = place + 0.62 * (vec2(Grain(place * 1.4 + 5.0), Grain(place * 1.4 + 31.0)) - 0.5) + 0.2 * (vec2(Grain(place * 5.3 + 9.0), Grain(place * 5.3 + 47.0)) - 0.5);
	float uneven = Grain(place * 3.1 + 23.0), fine = Grain(place * 13.0 + vec2(0.0, clock * 0.3));
	// The strings of the large holes last longest. Those of the small ones fill these holes only where there is much foam.
	float soft = 0.05 + 0.9 * pixel, softer = 0.09 + 2.4 * pixel;
	float wide = cover * cover * 0.85 * (0.35 + 1.2 * uneven), thin = max(cover - 0.22, 0.0) * (0.35 + 1.1 * fine);
	float large = 1.0 - smoothstep(wide * 0.35 - soft, wide + soft, Hole(bent / 0.95, 0.0));
	float small = 1.0 - smoothstep(thin * 0.3 - softer, thin + softer, Hole(bent / 0.33 + 7.0, 13.0));
	// Far out they are torn: only pieces of them are left.
	large *= smoothstep(0.62 - 0.75 * cover, 0.95 - 0.75 * cover, uneven * 0.65 + Grain(place * 1.3 + 61.0) * 0.45);
	float net = max(large * smoothstep(0.02, 0.45, cover), small * smoothstep(0.2, 0.75, cover));
	net *= mix(0.6 + 0.55 * fine, 1.0, cover * cover);
	// Too far off for strings it is as white as it is on the whole.
	net = clamp(mix(net, cover * cover * 0.8, smoothstep(0.1, 0.4, pixel)), 0.0, 1.0);

	// Thick foam stands up in lumps, and the low sun lies on one side of them.
	float step_ = 0.09;
	float here = Grain(place * 2.3) + 0.5 * Grain(place * 6.1), beside = Grain((place + vec2(step_, 0.0)) * 2.3) + 0.5 * Grain((place + vec2(step_, 0.0)) * 6.1);
	float below = Grain((place + vec2(0.0, step_)) * 2.3) + 0.5 * Grain((place + vec2(0.0, step_)) * 6.1);
	vec3 lumps = vec3(here - beside, 0.0, here - below) / step_ * 0.32 * cover;
	o.Normal = normalize(i.Normal + lumps * (1.0 - smoothstep(0.03, 0.15, pixel)));
	// Air in the water makes it milky under the net and round it.
	float milk = 0.42 * smoothstep(0.05, 0.9, cover) * (0.7 + 0.6 * broad);
	float all = net * 0.94 + milk * (1.0 - net * 0.94);
	vec3 white = vec3(0.62, 0.655, 0.645) * (0.62 + 0.38 * net * (0.55 + 0.45 * here));
	o.Albedo = mix(vec3(0.2, 0.41, 0.37), white, net * 0.94 / max(all, 0.001));
	o.Roughness = 0.85;
	o.Specular = 0.15;
	o.Alpha = clamp(all, 0.0, 1.0);
}
]]

-- What stands in the water, as heights in cells of half a metre.
local CELL = 0.5

export type Plan = {
	Name: string,
	Swell: Swell,
	-- The lines of the net's grid, in metres of the set.
	Columns: { number },
	Rows: { number },
	-- All the rock there is, as points in the set.
	Rock: { { Vector3 } },
	-- Metres from the rock that foam of a usual wave reaches, and how white crests get.
	Reach: number,
	Crest: number,
	-- Metres the net lies over the water at a place, more where the eye is far off.
	Lift: (x: number, z: number) -> number,
}
type Net = { Part: MeshPart, Waves: { Wave }, Zero: Vector3 }

-- Metres from each corner of the grid to the nearest rock that comes to the surface.
local function Shore(plan: Plan): (x: number, z: number) -> number
	local lowX, lowZ = plan.Columns[1], plan.Rows[1]
	local wide = math.ceil((plan.Columns[#plan.Columns] - lowX) / CELL) + 1
	local deep = math.ceil((plan.Rows[#plan.Rows] - lowZ) / CELL) + 1
	local far = table.create(wide * deep, 1000)
	for _, rock in plan.Rock do
		for index, point in rock do
			if index % 512 == 0 then
				Pace.Work(256)
			end
			if point.Y > -0.35 and point.Y < 3 then
				local column, row = math.round((point.X - lowX) / CELL), math.round((point.Z - lowZ) / CELL)
				if column >= 0 and row >= 0 and column < wide and row < deep then
					far[row * wide + column + 1] = 0
				end
			end
		end
	end
	-- Forth and back over the cells, each a step further than the least of its neighbours.
	local straight, aslant = CELL, CELL * math.sqrt(2)
	local function sweep(from: number, to: number, way: number, left: number, right: number)
		for row = from, to, way do
			Pace.Work(wide)
			local behind = row - way
			for column = left, right, way do
				local index = row * wide + column + 1
				local least = far[index]
				if column ~= left then
					least = math.min(least, far[index - way] + straight)
				end
				if row ~= from then
					local over = behind * wide + column + 1
					least = math.min(least, far[over] + straight)
					if column > 0 then
						least = math.min(least, far[over - 1] + aslant)
					end
					if column < wide - 1 then
						least = math.min(least, far[over + 1] + aslant)
					end
				end
				far[index] = least
			end
		end
	end
	sweep(0, deep - 1, 1, 0, wide - 1)
	sweep(deep - 1, 0, -1, wide - 1, 0)
	return function(x: number, z: number): number
		local column, row = math.clamp((x - lowX) / CELL, 0, wide - 1.001), math.clamp((z - lowZ) / CELL, 0, deep - 1.001)
		local c, r = math.floor(column), math.floor(row)
		local across, down = column - c, row - r
		local index = r * wide + c + 1
		local above = far[index] + (far[index + 1] - far[index]) * across
		local under = far[index + wide] + (far[index + wide + 1] - far[index + wide]) * across
		return above + (under - above) * down
	end
end

local function numbers(list: { number }): string
	local said = {}
	for index, value in list do
		said[index] = string.format("%.7f", value)
	end
	return table.concat(said, ", ")
end

local nets: { Net } = {}

-- Lays a net on the sea of a shot. `at` is where the set's zero is.
function Lace.Lay(plan: Plan, at: CFrame, parent: Instance): MeshPart
	local waves, sharp = Waves(plan.Swell)
	local shapes, turnings = {}, {}
	for index, wave in waves do
		shapes[index] = `vec4({numbers({ wave.X, wave.Z, wave.Number, wave.Rise })})`
		turnings[index] = wave.Turning
	end
	local said: { [string]: string } = {
		COUNT = tostring(#waves), SHAPES = table.concat(shapes, ", "), TURNINGS = numbers(turnings),
		SHARP = numbers({ sharp }), REACH = numbers({ plan.Reach }), CREST = numbers({ plan.Crest }),
	}
	local shader = Instance.new("ShaderScript")
	shader.Name = plan.Name
	shader.Source = string.gsub(SOURCE, "@(%u+)", said)
	shader.Parent = Skins.Store
	local wear = Instance.new("Material")
	wear.Name = plan.Name
	wear.Shader = plan.Name
	wear.Parent = Skins.Store

	local shore = Shore(plan)
	local columns, rows = #plan.Columns, #plan.Rows
	local b = Shapes.New(columns * rows)
	local reaches: { number } = table.create(columns * rows, 0)
	for column, x in plan.Columns do
		Pace.Work(rows * 2)
		for row, z in plan.Rows do
			local far = shore(x, z)
			reaches[(column - 1) * rows + row] = far
			-- Nothing breaks at the rim of the sheet.
			local rim = math.min(column - 1, columns - column, row - 1, rows - row) / 4
			Shapes.Point(b, Vector3.new(x, 0, z), Vector3.yAxis, x, z)
			Shapes.Row(b, 0, far, plan.Lift(x, z), math.min(rim, 1), 0)
		end
	end
	-- Where no crest breaks white, the sheet ends with the foam of the shore.
	local last = if plan.Crest > 0 then math.huge else plan.Reach * 4
	for column = 0, columns - 2 do
		for row = 0, rows - 2 do
			local a = column * rows + row
			local c = a + rows
			if math.min(reaches[a + 1], reaches[a + 2], reaches[c + 1], reaches[c + 2]) < last then
				Shapes.Triangle(b, a, a + 1, c)
				Shapes.Triangle(b, a + 1, c + 1, c)
			end
		end
	end
	local part = Shapes.Part(plan.Name, Shapes.Finish(b, plan.Name), wear, at, parent)
	-- With any transparency the sheet blends with the water under it.
	part.Transparency = 0.02
	part.CastShadow = false
	table.insert(nets, { Part = part, Waves = waves, Zero = at.Position })
	return part
end

-- Moves the nets on to the world's time, by which the engine moves its waves.
function Lace.Step()
	local now = time()
	for _, net in nets do
		local phases = table.create(8, 0)
		for index, wave in net.Waves do
			phases[index] = (wave.Number * (wave.X * net.Zero.X + wave.Z * net.Zero.Z) - wave.Turning * now + wave.Start) % (2 * math.pi)
		end
		net.Part:SetMaterialParameter("first", Rect.new(phases[1], phases[2], phases[3], phases[4]))
		net.Part:SetMaterialParameter("second", Rect.new(phases[5], phases[6], phases[7], phases[8]))
		net.Part:SetMaterialParameter("clock", now % 1000)
	end
end

return Lace
