--!strict
-- What dresses water: a fall with its foam and mist, and foam round stones.
--
-- The engine's own river runs to the edge and on from the foot. Between them it would be one even slab, so the
-- fall is three thin sheets one before the other, torn into threads. What is drawn on them moves evenly in the
-- seconds since the water left the edge, so it falls faster the deeper it is.

local Rocks = require(script.Parent.Rocks)
local Shapes = require(script.Parent.Shapes)
local Skins = require(script.Parent.Skins)

local Water = {}

local SHADER = "TuftNatureWater"
local SURFACE = [[
float WaterHash(vec2 p) {
	vec3 q = fract(vec3(p.x, p.y, p.x) * 0.1031);
	q += dot(q, vec3(q.y, q.z, q.x) + 33.33);
	return fract((q.x + q.y) * q.z);
}
float WaterNoise(vec2 p) {
	vec2 cell = floor(p), t = fract(p);
	t = t * t * (3.0 - 2.0 * t);
	return mix(mix(WaterHash(cell), WaterHash(cell + vec2(1.0, 0.0)), t.x),
		mix(WaterHash(cell + vec2(0.0, 1.0)), WaterHash(cell + vec2(1.0, 1.0)), t.x), t.y);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 own = i.Attributes[0];
	float white = 1.0;
	if (own.w > 0.5) {
		// A sheet: metres across, seconds since the edge, which sheet, and in the other row how near its side.
		float side = i.Attributes[1].x, whole = i.Attributes[1].y;
		float run = own.y - i.Time;
		float sway = 0.35 * WaterNoise(vec2(own.x * 1.3, run * 1.3));
		// Lobes that come over the edge in bursts, cords in them, and drops at their rims.
		float lobes = WaterNoise(vec2((own.x + sway) * 1.9 + own.z * 13.0, run * 4.2 + sway * 3.0));
		float cords = WaterNoise(vec2((own.x + sway * 0.7) * 6.0 + own.z * 31.0, run * 8.0));
		float threads = WaterNoise(vec2((own.x + sway * 0.4) * 17.0 + own.z * 7.0, run * 16.0));
		float drops = WaterNoise(vec2(own.x * 38.0 + own.z * 17.0, run * 46.0));
		float body = lobes * 0.34 + cords * 0.32 + threads * 0.22 + drops * 0.16;
		float torn = 0.27 + 0.05 * own.z + 0.2 * smoothstep(0.05, whole, own.y) + 0.36 * smoothstep(0.6, 1.0, side) + 0.4 * i.Attributes[1].z - 0.16 * i.Attributes[1].w;
		if (body < torn) discard;
		// Dark tongues of clear water stand in the white; they keep their place across and slowly wander.
		float clear = smoothstep(0.5, 0.78, WaterNoise(vec2(own.x * 2.7 + own.z * 5.0 + 0.4 * sin(i.Time * 0.23), run * 0.9)));
		white = smoothstep(torn - 0.05, torn + 0.26, body) * (0.3 + 0.7 * smoothstep(-0.2, 0.35, own.y)) * (0.6 + 0.6 * threads) * (1.0 - 0.6 * clear) + 0.25 * i.Attributes[1].w;
	} else {
		// Foam that lies on water: a place in metres and how far out it is, 0 at the stone and 1 at its end.
		vec2 at = own.xy - i.Attributes[1].xy * i.Time;
		float churn = WaterNoise(at * 5.0 + 0.6 * WaterNoise(at * 2.0 + i.Time * 0.5)) * 0.6 + WaterNoise(at * 14.0 - i.Time * 0.4) * 0.4;
		float torn = 0.2 + 0.75 * own.z + 0.08 * sin(i.Time * 1.7 + own.x * 1.3);
		if (churn < torn) discard;
		white = 0.45 + 0.55 * smoothstep(torn, torn + 0.2, churn);
	}
	o.Albedo = mix(vec3(0.085, 0.145, 0.175), vec3(0.72, 0.79, 0.84), clamp(white, 0.0, 1.0));
	o.Roughness = mix(0.12, 0.75, clamp(white, 0.0, 1.0));
	// Light goes through it.
	o.Emissive = o.Albedo * vec3(0.02, 0.035, 0.05);
}
]]

local material: Material? = nil
local function Wet(): Material
	local found = material
	if found == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = SHADER
		shader.Source = SURFACE
		shader.Parent = Skins.Store
		local new = Instance.new("Material")
		new.Name = SHADER
		new.Shader = SHADER
		new.Parent = Skins.Store
		material, found = new, new
	end
	return found :: Material
end

local GRAVITY = 9.8

-- One place on the way down: seconds since the edge, metres out and down, how many times the lip's width, how
-- wide a gap is torn in the middle, and how white the water is from what it hit.
type Step = { Since: number, Out: number, Down: number, Wide: number, Gap: number, Splash: number }

-- The way down: it leaves the edge level, falls freely, and on each ledge starts again, wider than before.
local function Course(drop: number, out: number, ledges: { number }, rows: number): { Step }
	local steps: { Step } = {}
	for row = 0, 3 do
		table.insert(steps, { Since = -0.2 + 0.05 * row, Out = -0.3 + 0.075 * row, Down = -0.03 * (3 - row) / 3, Wide = 1, Gap = 0, Splash = 0 })
	end
	local since, from, wide = 0, 0, 1
	for index = 1, #ledges + 1 do
		local to = (ledges[index] or 1) * drop
		local high = to - from
		local long = math.sqrt(2 * high / GRAVITY)
		local count = math.max(math.round(rows * high / drop), 6)
		-- What the ledge over this part did to it: spread it, and parted it round the stone.
		local before = wide
		wide = before * (if index == 1 then 1.06 else 1.3)
		for row = (if index == 1 then 0 else 1), count do
			local t = row / count
			local hit = if index > 1 then math.exp(-t * 5) else 0
			local near = if index <= #ledges then math.clamp((t - 0.93) / 0.07, 0, 1) else 0
			table.insert(steps, {
				Since = since + long * t,
				Out = out * ((index - 1 + t) / (#ledges + 1)),
				Down = from + high * t * t,
				Wide = before + (wide - before) * (1 - (1 - t) ^ 2),
				Gap = if index > 1 then math.exp(-((t - 0.22) / 0.3) ^ 2) else 0,
				Splash = math.max(hit, near),
			})
		end
		since += long
		from = to
	end
	return steps
end

-- The sheets, in a space whose +X goes across, +Y up and -Z the way the water runs; zero is the edge.
local function Sheets(name: string, seed: number, width: number, course: { Step }): Shapes.Shape
	local columns, rows = math.clamp(math.round(width * 6), 12, 40), #course - 1
	local whole = course[#course].Since
	local b = Shapes.New((columns + 1) * (rows + 1) * 3)
	for sheet = 0, 2 do
		local first = b.Count
		for row = 0, rows do
			local step = course[row + 1]
			local free = math.clamp(step.Since * 2.5, 0, 1)
			for column = 0, columns do
				local across = column / columns * 2 - 1
				local bulge = (0.25 * math.noise(across * width * 0.7 + sheet * 5, step.Since * 1.4, sheet) + 0.12 * sheet) * free + 0.16 * step.Splash
				-- Both rims wander, so the fall has no straight side.
				local rim = 1 + 0.24 * free * math.noise(step.Since * 3.1, seed * 1.7 + math.sign(across) * 4, sheet * 2.2) * math.abs(across)
				local x = across * width * 0.5 * step.Wide * rim * (1 - 0.07 * sheet)
				local middle = 0.35 * math.sin(seed * 2.1 + step.Wide * 5)
				local place = Vector3.new(x, 0.05 + 0.02 * sheet - step.Down - 0.07 * across * across, -(step.Out + bulge))
				Shapes.Point(b, place, Vector3.new(0, 0.25, -1).Unit, across, step.Since)
				Shapes.Row(b, 0, x, step.Since, sheet, 1)
				Shapes.Row(b, 1, math.abs(across), whole, step.Gap * math.exp(-((across - middle) / 0.26) ^ 2), step.Splash)
			end
		end
		for row = 0, rows - 1 do
			for column = 0, columns - 1 do
				local a = first + row * (columns + 1) + column
				local c = a + columns + 1
				-- Both ways round: a fall is seen from behind and beside as well.
				Shapes.Triangle(b, a, c, a + 1)
				Shapes.Triangle(b, a + 1, c, c + 1)
				Shapes.Triangle(b, a, a + 1, c)
				Shapes.Triangle(b, a + 1, c + 1, c)
			end
		end
	end
	return Shapes.Finish(b, name)
end

local falls = 0
local rings: { [string]: Shapes.Shape } = {}

-- Foam on still or running water, round a stone or under a fall. `at` is the middle of the stone at the height
-- of the water, `radius` the stone's, `flow` metres a second the water runs: the foam trails that way.
function Water.Foam(at: CFrame, radius: number, parent: Instance?, flow: Vector3?): MeshPart
	local run = at:VectorToObjectSpace(flow or Vector3.zero)
	run = Vector3.new(run.X, 0, run.Z)
	local speed = math.min(run.Magnitude, 3)
	local key = string.format("Foam%.1f:%.1f:%.1f", radius, run.X, run.Z)
	local shape = rings[key]
	if shape == nil then
		local way = if speed > 0.01 then run.Unit else Vector3.xAxis
		local b = Shapes.New(256)
		for ring = 0, 4 do
			for step = 0, 32 do
				local angle = (step % 32) / 32 * 2 * math.pi
				local out = Vector3.new(math.cos(angle), 0, math.sin(angle))
				local tail = math.max(out:Dot(way), 0) ^ 2 * speed * 0.9
				local wide = (0.16 + radius * 0.22) * (1 + 0.5 * math.noise(math.cos(angle) * 2, radius, math.sin(angle) * 2)) * (1 + tail)
				local place = out * (radius * 0.82 + (wide + radius * 0.18) * ring / 4) + Vector3.yAxis * 0.025
				Shapes.Point(b, place, Vector3.yAxis, place.X, place.Z)
				Shapes.Row(b, 0, place.X, place.Z, ring / 4, 0)
				Shapes.Row(b, 1, run.X * 0.6, run.Z * 0.6, 0, 0)
			end
		end
		for ring = 0, 3 do
			for step = 0, 31 do
				local a = ring * 33 + step
				local c = a + 33
				Shapes.Triangle(b, a, a + 1, c)
				Shapes.Triangle(b, a + 1, c + 1, c)
			end
		end
		shape = Shapes.Finish(b, key)
		rings[key] = shape
	end
	local part = Shapes.Part("Foam", shape, Wet(), at, parent)
	part.CastShadow = false
	return part
end

export type FallOptions = {
	-- Which way the water runs over the edge, flat. Left out, it is from the top to the foot.
	Way: Vector3?,
	-- Metres of river before the edge and after the foot.
	Before: number?,
	After: number?,
	Depth: number?,
	Mist: number?,
	-- How many ledges it strikes on its way; left out, one to about four metres of fall. At most 3.
	Ledges: number?,
	-- The kind of rock at the lip and on the ledges, as in `Rock`; false for none.
	Stone: (string | false)?,
	Color: Color3?,
}

local function Mist(name: string, at: CFrame, size: Vector3, parent: Instance, edit: (ParticleEmitter) -> ())
	local box = Instance.new("Part")
	box.Name = name
	box.Anchored = true
	box.CanCollide = false
	box.CanQuery = false
	box.CastShadow = false
	box.Transparency = 1
	box.Size = size
	box.CFrame = at
	box.Parent = parent
	local emitter = Instance.new("ParticleEmitter")
	emitter.Shape = Enum.ParticleEmitterShape.Box
	emitter.ShapeStyle = Enum.ParticleEmitterShapeStyle.Volume
	emitter.SoftParticles = true
	emitter.LightInfluence = 1
	edit(emitter)
	emitter.Parent = box
end

-- `top` is the middle of the edge the water leaves, `foot` where it lands, both in the world.
function Water.Waterfall(top: Vector3, foot: Vector3, width: number, parent: Instance?, options: FallOptions?): Model
	local wish: FallOptions = options or {}
	local flat = wish.Way or Vector3.new(foot.X - top.X, 0, foot.Z - top.Z)
	local way = if flat.Magnitude > 0.01 then flat.Unit else Vector3.zAxis
	local model = Instance.new("Model")
	model.Name = "Waterfall"
	local depth = wish.Depth or 0.5
	local function river(name: string, places: { { At: Vector3, Width: number, Speed: number } })
		local body = Instance.new("WaterBody")
		body.Name = name
		body.Shape = Enum.WaterShape.River
		body.Color = wish.Color or Color3.fromRGB(120, 160, 160)
		body.Foam = 1
		for index, place in places do
			local point = Instance.new("WaterPoint")
			point.Name = tostring(index)
			point.CFrame = CFrame.new(place.At)
			point.Width = place.Width
			point.Depth = depth
			point.Speed = place.Speed
			point.Parent = body
		end
		body.Parent = model
	end
	local before, after = wish.Before or 4, wish.After or 4
	if before > 0 then
		river("Above", { { At = top - way * before, Width = width * 1.05, Speed = 1.2 }, { At = top, Width = width, Speed = 2.5 } })
	end
	if after > 0 then
		river("Below", { { At = foot - way * 0.4, Width = width * 1.15, Speed = 2 }, { At = foot + way * after, Width = width * 1.5, Speed = 0.8 } })
	end
	falls += 1
	local ahead = math.max((foot - top):Dot(way), 0.25)
	local drop = math.max(top.Y - foot.Y, 0.5)
	local many = math.clamp(wish.Ledges or math.floor(drop / 3.6), 0, 3)
	-- The same fall comes out the same way every time.
	local seed = math.round(width * 10 + drop * 7) % 97 + 1
	local ledges: { number } = {}
	local start = if many > 0 then 0.28 else 0
	for index = 1, many do
		ledges[index] = start + (0.8 - start) * (index - 1) / many + 0.1 * Shapes.Chance(seed, index, 51)
	end
	-- The lip is a notch: narrower than the fall, with a stone on each side that hides where the river ends.
	local lip = width * (if many > 0 then 0.72 else 0.9)
	local course = Course(drop, ahead, ledges, math.clamp(math.round(drop * 3), 16, 60))
	local edge = CFrame.lookAlong(top, way)
	local sheets = Shapes.Part("Sheets", Sheets(`Fall{falls}`, seed, lip, course), Wet(), edge, model)
	sheets.CastShadow = false
	if wish.Stone ~= false then
		local kind = (wish.Stone or "Boulder") :: string
		for side = -1, 1, 2 do
			local size = math.clamp(width * 0.6, 0.6, 3) * (0.85 + 0.35 * Shapes.Chance(seed, side + 3, 52))
			Rocks.Rock(kind, seed + side + 2, size, edge * CFrame.new(side * (lip * 0.5 + size * 0.38), -size * 0.52, 0.2 * size), model)
		end
		for index, ledge in ledges do
			local wide = 1.06 * 1.3 ^ (index - 1)
			local out = ahead * index / (many + 1)
			for stone = 1, 3 do
				local size = math.clamp(width * 0.36, 0.45, 1.8) * (0.8 + 0.5 * Shapes.Chance(seed * 5 + index, stone, 53))
				local x = (stone - 2) * lip * wide * 0.4 + 0.2 * (Shapes.Chance(seed * 5 + index, stone, 54) - 0.5)
				-- Its top is where the water strikes.
				Rocks.Rock(kind, seed * 3 + index * 7 + stone, size, edge * CFrame.new(x, -ledge * drop - size * 0.62, -out + size * 0.42), model)
			end
		end
	end
	Water.Foam(CFrame.new(foot + Vector3.yAxis * 0.03), width * 0.5, model, way * 0.9)
	local tall = math.max(top.Y - foot.Y, 0.5)
	local amount = wish.Mist or 1
	if amount > 0 then
		local frame = CFrame.lookAt(foot, foot + way)
		Mist("Mist", frame * CFrame.new(0, tall * 0.06, -0.3), Vector3.new(width, tall * 0.12, 0.8), model, function(emitter)
			emitter.Rate = 9 * amount
			emitter.Lifetime = NumberRange.new(2.4, 4.2)
			emitter.Speed = NumberRange.new(0.2, 0.7)
			emitter.Acceleration = Vector3.new(0, 0.12, 0) + way * 0.2
			emitter.SpreadAngle = Vector2.new(60, 60)
			local wide = 0.6 + tall * 0.18
			emitter.Size = NumberSequence.new(wide * 0.6, wide * 1.9)
			emitter.Transparency = NumberSequence.new({
				NumberSequenceKeypoint.new(0, 1),
				NumberSequenceKeypoint.new(0.25, 0.8),
				NumberSequenceKeypoint.new(1, 1),
			})
			emitter.Color = ColorSequence.new(Color3.new(0.92, 0.96, 1))
			emitter.RotSpeed = NumberRange.new(-12, 12)
			emitter.Rotation = NumberRange.new(0, 360)
		end)
		Mist("Spray", frame * CFrame.new(0, 0.1, 0), Vector3.new(width, 0.2, 0.5), model, function(emitter)
			emitter.Rate = 60 * amount
			emitter.Lifetime = NumberRange.new(0.4, 0.8)
			emitter.Speed = NumberRange.new(1, 1.6 + tall * 0.12)
			emitter.Acceleration = Vector3.new(0, -9.8, 0)
			emitter.SpreadAngle = Vector2.new(35, 35)
			emitter.Size = NumberSequence.new(0.05, 0.12)
			emitter.Transparency = NumberSequence.new(0.35, 1)
			emitter.Color = ColorSequence.new(Color3.new(1, 1, 1))
		end)
	end
	model.Parent = parent :: Instance
	return model
end

return Water
