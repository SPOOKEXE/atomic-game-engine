--!strict
-- The Image Composer taken as far as it goes: eight image graphs, every flat node
-- kind, and one picture. No texture is loaded and no shader is written here; the nebula,
-- the planet, the fractal, the black hole, the rocks and the camera are all nodes.
--
--   nebula   a sky, smeared along its own flow field            painted once
--   giant    a gas planet's surface, carried down its wind      painted once
--   julia    a galaxy: z * z + c, one lookup node a step        live
--   lens     sky and galaxy as the hole bends them, the jets    live
--   hole     the disc, seen over, under and through the hole    live
--   world    the planet, its rings and its weather              live
--   belt     a thousand rocks circling the planet               live
--   finish   all of it in one frame, then the camera            live
--
-- A graph reads another through `imagegraph-instance://key#output`. The planet
-- turns once in three minutes and the belt goes round it in twelve.
--
-- The engine keeps at most 1 GiB of graph images. Within it a live graph redraws only
-- the nodes a moving input reaches; a graph that does not fit is drawn in slices over
-- many frames and keeps nothing but its output. So the two plates are large and still,
-- and the live canvases below add up to just under the limit at DETAIL 1.
local DETAIL = 1 -- scales the live canvases; lower it for a small GPU

-- Building graphs --------------------------------------------------------------

type Params = { [string]: any }
type Sheet = {
	Graph: any,
	Key: string,
	Width: number,
	Height: number,
	Count: number,
	-- Every node in the order it was added, and the nodes each one reads.
	Order: { string },
	Inputs: { [string]: { string } },
}

-- The input names of every node kind, in order.
local PORTS: { [string]: { string } } = {}
for _, kind in NodeGraph.ImageKinds() do
	local ports = {}
	for _, input in kind.Inputs do
		table.insert(ports, input.Name)
	end
	PORTS[kind.Id] = ports
end

local function NewSheet(key: string, width: number, height: number, precision: "byte" | "wide"): Sheet
	local graph = NodeGraph.Graph.newImage()
	graph:SetPrecision(precision)
	return { Graph = graph, Key = key, Width = width, Height = height, Count = 0, Order = {}, Inputs = {} }
end

-- Adds one node fed by `inputs` and returns its id.
local function Add(s: Sheet, kind: string, inputs: { string }?, params: Params?): string
	s.Count += 1
	local id = `{kind}{s.Count}`
	table.insert(s.Order, id)
	s.Inputs[id] = inputs or {}
	s.Graph:AddNode(`image.{kind}`, params, nil, id)
	for index, input in inputs or {} do
		s.Graph:Link(input, "Image", id, PORTS[`image.{kind}`][index])
	end
	return id
end

-- A generator fills its own canvas, the sheet's unless params say otherwise.
local function Make(s: Sheet, kind: string, vector: string?, params: Params): string
	params.width = params.width or s.Width
	params.height = params.height or s.Height
	return Add(s, kind, if vector ~= nil then { vector } else nil, params)
end

local function Bind(s: Sheet, node: string, property: string, input: string, default: number)
	s.Graph:SetParameter(input, default)
	s.Graph:Bind(node, property, input)
end

local function Grey(s: Sheet, value: number, width: number?, height: number?): string
	local base = Make(s, "solid", nil, { width = width, height = height })
	return Add(s, "levels", { base }, { output_minimum = value, output_maximum = value })
end

local function Pick(s: Sheet, picks: string, ...: string): string
	return Add(s, "channels", { ... }, { picks = picks })
end

local function Math(s: Sheet, operation: string, a: string, b: string | number, channels: string?): string
	local params: Params = { operation = operation, channels = channels or "rgb" }
	if type(b) == "number" then
		params.value = `{b} {b} {b} 1`
		return Add(s, "math", { a }, params)
	end
	return Add(s, "math", { a, b :: string }, params)
end

local function Blend(s: Sheet, back: string, front: string, mode: string?, opacity: number?, mask: string?): string
	return Add(s, "blend", { back, front, mask :: string }, { mode = mode or "normal", opacity = opacity or 1 })
end

local function Levels(
	s: Sheet,
	image: string,
	inLow: number,
	inHigh: number,
	outLow: number?,
	outHigh: number?,
	gamma: number?
): string
	return Add(s, "levels", { image }, {
		input_minimum = inLow,
		input_maximum = inHigh,
		output_minimum = outLow or 0,
		output_maximum = outHigh or 1,
		gamma = gamma or 1,
	})
end

local function Ramp(s: Sheet, image: string, stops: string, interpolation: string?): string
	return Add(s, "ramp", { image }, { stops = stops, interpolation = interpolation or "linear", factor = "red" })
end

-- Places every node one column before the first node that reads it, level with
-- its readers, so the graph reads left to right in the Image Composer.
local function Arrange(s: Sheet, pitchX: number, pitchY: number): { [string]: Vector2 }
	local back: { [string]: number } = {}
	local readers: { [string]: { string } } = {}
	local columns: { { string } } = {}
	for index = #s.Order, 1, -1 do
		local id = s.Order[index]
		local column = back[id] or 1
		columns[column] = columns[column] or {}
		table.insert(columns[column], id)
		for _, input in s.Inputs[id] do
			back[input] = math.max(back[input] or 1, column + 1)
			readers[input] = readers[input] or {}
			table.insert(readers[input], id)
		end
	end
	local rows: { [string]: number } = {}
	local places: { [string]: Vector2 } = {}
	for column, ids in columns do
		local wanted: { [string]: number } = {}
		for order, id in ids do
			local total = 0
			for _, reader in readers[id] or {} do
				total += rows[reader]
			end
			wanted[id] = if readers[id] ~= nil then total / #readers[id] - order * 1e-4 else 0
		end
		table.sort(ids, function(a, b)
			return wanted[a] < wanted[b]
		end)
		local mean = 0
		for _, id in ids do
			mean += wanted[id] / #ids
		end
		for row, id in ids do
			rows[id] = math.floor(mean - (#ids - 1) / 2 + row - 1 + 0.5)
			places[id] = Vector2.new((#columns - column) * pitchX, rows[id] * pitchY)
			s.Graph:MoveNode(id, places[id])
		end
	end
	return places
end

-- The sky ---------------------------------------------------------------------

local function Noise(s: Sheet, scale: number, octaves: number, seed: number, extra: Params?): string
	local params: Params =
		{ type = "gradient", scale = scale, octaves = octaves, seed = seed, gain = 0.5, seamless = true }
	for key, value in extra or {} do
		params[key] = value
	end
	return Make(s, "noise", nil, params)
end

-- Follows `flow` for 2^doublings steps. Each round adds the field sampled at its
-- own far end, so the path doubles for two nodes; `streaks` smears along it for
-- two more. Returns the smeared image, the path field and its length in pixels.
local function Stream(
	s: Sheet,
	flow: string,
	streaks: string,
	stride: number,
	doublings: number
): (string, string, number)
	for _ = 1, doublings do
		streaks = Blend(s, streaks, Add(s, "warp", { streaks, flow }, { strength = stride, seamless = true }), nil, 0.5)
		flow = Blend(s, flow, Add(s, "warp", { flow, flow }, { strength = stride, seamless = true }), nil, 0.5)
		stride *= 2
	end
	return streaks, flow, stride
end

-- A divergence-free flow: the slope of a potential, turned a quarter.
local function Curl(s: Sheet, potential: string, strength: number): string
	return Pick(s, "0.g 0.r zero one", Add(s, "normal", { potential }, { strength = strength, seamless = true }))
end

local function Nebula(width: number, height: number): Sheet
	local s = NewSheet("nebula", width, height, "wide")

	-- Two flows: broad veils, and the fine curls that ride on them.
	local veilGrain = Levels(s, Noise(s, 300, 2, 31), 0.2, 0.8)
	local veil, broad, broadStride = Stream(s, Curl(s, Noise(s, 2, 3, 11), 160), veilGrain, 2, 7)
	local curlGrain = Levels(s, Noise(s, 160, 3, 33), 0.2, 0.8)
	local curl, fine, fineStride = Stream(s, Curl(s, Noise(s, 5, 4, 12), 90), curlGrain, 2, 6)
	veil = Levels(s, veil, 0.38, 0.62)
	curl = Levels(s, curl, 0.36, 0.64)

	local function cloud(scale: number, octaves: number, seed: number, low: number, high: number): string
		local density = Levels(s, Noise(s, scale, octaves, seed, { gain = 0.55 }), low, high)
		local carried = Add(s, "warp", { density, fine }, { strength = fineStride, seamless = true })
		return Add(s, "warp", { carried, broad }, { strength = broadStride * 0.5, seamless = true })
	end
	local function tint(body: string, stops: string): string
		return Ramp(s, body, stops, "smooth")
	end

	-- Blue haze behind, rose filaments, a thin teal shell, then dust in front.
	local haze = Math(s, "multiply", cloud(2, 8, 21, 0.32, 0.74), Levels(s, veil, 0, 1, 0.92, 1))
	local rose = Math(s, "multiply", cloud(3, 8, 22, 0.42, 0.72), Levels(s, curl, 0, 1, 0.72, 1))
	local shell = cloud(3, 5, 23, 0.36, 0.64)
	shell = Math(
		s,
		"multiply",
		Levels(s, Blend(s, shell, Grey(s, 0.5), "difference"), 0.22, 0, 0, 1, 0.5),
		Levels(s, veil, 0, 1, 0.6, 1)
	)
	local dust = Math(s, "multiply", cloud(4, 8, 24, 0.44, 0.68), Levels(s, curl, 0, 1, 0.85, 1))

	local sky = tint(haze, "0:010207ff 0.25:050a1eff 0.5:0c1f4cff 0.72:1c3f8cff 0.88:3f74c8ff 1:a5d4ffff")
	sky = Blend(s, sky, tint(shell, "0:000000ff 0.4:02181cff 0.7:0b5558ff 1:5fe0c8ff"), "screen", 0.5)
	sky = Blend(
		s,
		sky,
		tint(rose, "0:000000ff 0.3:1a0420ff 0.55:6a1650ff 0.75:d83f6cff 0.9:ff9a80ff 1:fff0d8ff"),
		"screen",
		0.85
	)
	local glow = Add(s, "blur", { sky }, { radius = 48, seamless = true })
	sky = Blend(s, sky, Levels(s, glow, 0, 0.8), "screen", 0.35)
	sky = Blend(
		s,
		sky,
		Make(s, "solid", nil, { colour = { X = 0.012, Y = 0.008, Z = 0.02, W = 1 } }),
		"normal",
		0.8,
		dust
	)

	-- Stars: one per cell, its size and colour from the cell's own random value.
	local function stars(scale: number, seed: number, size: number, keep: number): string
		local distance = Make(s, "voronoi", nil, { scale = scale, seed = seed, feature = "f1", seamless = true })
		local cell = Make(s, "voronoi", nil, { scale = scale, seed = seed, feature = "cell", seamless = true })
		local disc = Levels(s, distance, size, 0, 0, 1, 0.8)
		local lit = Math(s, "multiply", disc, Levels(s, cell, keep, 1, 0.03, 1, 0.34))
		return Math(s, "multiply", Ramp(s, cell, "0:ffb07aff 0.6:ffd9b0ff 0.8:ffffffff 0.92:c8dcffff 1:8fb8ffff"), lit)
	end
	local field = Blend(s, stars(150, 41, 0.17, 0.3), stars(80, 42, 0.12, 0.45), "screen")
	field = Blend(s, field, Math(s, "multiply", stars(230, 45, 0.3, 0.2), Levels(s, haze, 0.2, 0.8)), "screen")
	-- The few bright ones get a halo and four spikes: blurs along one axis, made
	-- by blurring a copy squeezed flat on that axis.
	local bright = stars(22, 43, 0.05, 0.6)
	local halo = Levels(s, Add(s, "blur", { bright }, { radius = 14, seamless = true }), 0, 0.12)
	local function spike(w: number, h: number): string
		local flat = Add(
			s,
			"resize",
			{ Add(s, "blur", { Levels(s, bright, 0.25, 1) }, { radius = 3, seamless = true }) },
			{ width = w, height = h, filter = "bilinear" }
		)
		local long = Add(s, "blur", { flat }, { radius = 7, seamless = true })
		return Levels(
			s,
			Add(s, "resize", { long }, { width = width, height = height, filter = "bilinear" }),
			0.004,
			0.16
		)
	end
	field = Blend(s, field, bright, "screen")
	field = Blend(s, field, halo, "screen", 0.55)
	field = Blend(s, field, spike(width // 8, height), "screen", 0.8)
	field = Blend(s, field, spike(width, height // 8), "screen", 0.8)
	local clear = Add(s, "invert", { dust })
	sky = Blend(s, sky, Math(s, "multiply", field, Levels(s, clear, 0, 1, 0.25, 1)), "screen")

	s.Graph:SetOutput("image", sky, { Space = "srgb" })
	s.Graph:SetOutput("flow", broad, { Space = "linear" })
	return s
end

-- The surface of the giant ----------------------------------------------------

local function Giant(width: number, height: number): Sheet
	local s = NewSheet("giant", width, height, "wide")
	-- The stream function: zonal jets, turbulence, one great storm and a string of
	-- small ones. Its curl is the wind.
	local latitude = Make(s, "gradient", nil, { start_x = 0, start_y = 0, end_x = 0, end_y = 1 })
	local jets = Make(s, "wave", nil, { type = "bands", profile = "sine", scale = 6.5, degrees = 90, phase = 0.2 })
	local eddies = Noise(s, 7, 5, 61, { gain = 0.55 })
	local fineEddies = Noise(s, 22, 4, 62)
	local function storm(x: number, y: number, radius: number): string
		local squash = Pick(
			s,
			"0.r 1.r zero one",
			Make(s, "gradient", nil, { start_x = 0, start_y = 0, end_x = 1, end_y = 0 }),
			Make(s, "gradient", nil, { start_x = 0, start_y = y - 0.5 / 1.1, end_x = 0, end_y = y + 0.5 / 1.1 })
		)
		local far = Make(
			s,
			"gradient",
			squash,
			{ type = "radial", start_x = x, start_y = 0.5, end_x = x + radius, end_y = 0.5 }
		)
		return Ramp(s, far, "0:ffffffff 0.35:e8e8e8ff 0.7:707070ff 1:000000ff", "smooth")
	end
	local great = storm(0.36, 0.64, 0.085)
	local second = storm(0.72, 0.33, 0.045)
	local third = storm(0.83, 0.69, 0.035)
	local spots = Levels(
		s,
		Make(s, "voronoi", nil, { scale = 16, seed = 63, feature = "f1", randomness = 0.9, seamless = true }),
		0.34,
		0.02,
		0,
		1,
		0.8
	)
	local rows = Ramp(
		s,
		latitude,
		"0:000000ff 0.12:ffffffff 0.2:000000ff 0.44:000000ff 0.5:404040ff 0.56:000000ff 0.76:000000ff 0.84:ffffffff 0.95:303030ff 1:000000ff",
		"smooth"
	)
	spots = Math(s, "multiply", spots, rows)

	local calm = Add(s, "invert", { Math(s, "maximum", great, second) })
	local potential = Blend(s, jets, eddies, nil, 0.34, calm)
	potential = Blend(s, potential, fineEddies, nil, 0.1)
	potential = Blend(s, potential, spots, "add", 0.12)
	potential = Blend(s, potential, great, "screen", 0.95)
	potential = Blend(s, potential, second, "screen", 0.8)
	potential = Blend(s, potential, third, "screen", 0.7)
	potential = Add(s, "blur", { potential }, { radius = 3, seamless = true })
	local grain = Levels(s, Noise(s, 150, 2, 64), 0.25, 0.75)
	local fibre, wind, stride = Stream(s, Curl(s, potential, 240), grain, 2, 7)
	fibre = Levels(s, fibre, 0.4, 0.6)

	-- Band colours, ragged by noise, then carried down the wind.
	local ragged = Blend(s, latitude, Noise(s, 9, 6, 65, { gain = 0.6 }), nil, 0.1)
	local bands = Ramp(
		s,
		ragged,
		"0:16384aff 0.12:2c6a78ff 0.2:8fc4bcff 0.27:e9e3cbff 0.33:3f8590ff 0.4:d9cfb0ff 0.46:f6eedcff 0.52:c88f5eff 0.57:f1dcb8ff 0.63:57969aff 0.69:ded2b0ff 0.75:2f6f80ff 0.82:a8cfc4ff 0.9:2a5c70ff 1:102c3eff",
		"smooth"
	)
	local red = Make(s, "solid", nil, { colour = { X = 0.72, Y = 0.25, Z = 0.13, W = 1 } })
	bands = Blend(s, bands, red, nil, 0.85, Levels(s, great, 0.2, 0.8))
	bands = Blend(
		s,
		bands,
		Make(s, "solid", nil, { colour = { X = 0.98, Y = 0.95, Z = 0.88, W = 1 } }),
		nil,
		0.9,
		Levels(s, Math(s, "maximum", second, third), 0.3, 0.9)
	)
	local mixing = Noise(s, 14, 6, 66, { gain = 0.6 })
	bands = Blend(s, bands, Levels(s, mixing, 0.3, 0.7), "soft_light", 0.7)
	local carried = Add(s, "warp", { bands, wind }, { strength = stride, seamless = true })
	local carriedHalf = Add(s, "warp", { bands, wind }, { strength = stride * 0.45, seamless = true })
	local skin = Blend(s, carried, carriedHalf, nil, 0.35)
	skin = Blend(s, skin, fibre, "soft_light", 0.42)
	local relief = Add(
		s,
		"normal",
		{ Blend(s, fibre, Noise(s, 30, 5, 67), nil, 0.5) },
		{ strength = 9, seamless = true }
	)
	s.Graph:SetOutput("image", skin, { Space = "srgb" })
	s.Graph:SetOutput("relief", relief, { Space = "linear" })
	return s
end

-- The fractal galaxy ----------------------------------------------------------

-- The fractal galaxy: z = z*z + c, one lookup per step. `step` holds f(z) for every
-- z, so looking it up at a picture of z advances every pixel by one step.
local JULIA_STEPS = 44
local function Julia(size: number): Sheet
	local s = NewSheet("julia", size, size, "wide")
	local map = 512
	-- z in [-2, 2] is stored as 0.5 + z / 4. Mixing v and 1 - v by u multiplies two
	-- signed values: 0.5 + 2 * (u - 0.5) * (v - 0.5).
	local function axis(x: number, y: number): string
		local length2 = x * x + y * y
		local ax, ay = x / length2, y / length2
		return Make(
			s,
			"gradient",
			nil,
			{
				width = map,
				height = map,
				start_x = 0.5 - ax / 2,
				start_y = 0.5 - ay / 2,
				end_x = 0.5 + ax / 2,
				end_y = 0.5 + ay / 2,
			}
		)
	end
	local function product(u: string, v: string): string
		return Blend(s, Add(s, "invert", { v }), v, nil, 1, u)
	end
	local x, y = axis(1, 0), axis(0, 1)
	local imaginary = product(x, y) -- 0.5 + w / 16
	local real = Levels(s, product(axis(1, 1), axis(1, -1)), 0, 1, 0.25, 0.75) -- to the same scale
	-- Blue counts the step, weighted towards small z: the orbit's glow.
	local near = Levels(
		s,
		Make(
			s,
			"gradient",
			nil,
			{ width = map, height = map, type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 }
		),
		1,
		0,
		0,
		1 / JULIA_STEPS,
		0.6
	)
	local squared = Pick(s, "0.r 1.r 2.r one", real, imaginary, near)
	local moved = Add(s, "math", { squared }, { operation = "add", value = "0.1 0.1 0 0", channels = "rg" })
	s.Graph:SetParameter("c", "0.1 0.1 0 0")
	s.Graph:Bind(moved, "value", "c")
	local step = Add(s, "levels", { moved }, { input_minimum = 0.475, input_maximum = 0.725, channels = "rg" })

	local span = 0.4
	local z = Pick(
		s,
		"0.r 1.r zero one",
		Make(s, "gradient", nil, { start_x = 0.5 - 0.25 / span, start_y = 0, end_x = 0.5 + 0.25 / span, end_y = 0 }),
		Make(s, "gradient", nil, { start_x = 0, start_y = 0.5 - 0.25 / span, end_x = 0, end_y = 0.5 + 0.25 / span })
	)
	-- A picture the orbit is trapped by: a bar along each axis and a ring. The
	-- brightest crossing any step makes is kept, which draws the stalks.
	local function bar(x1: number, y1: number, x2: number, y2: number): string
		local across =
			Make(s, "gradient", nil, { width = map, height = map, start_x = x1, start_y = y1, end_x = x2, end_y = y2 })
		return Ramp(
			s,
			across,
			"0:000000ff 0.4:060606ff 0.47:303030ff 0.495:b0b0b0ff 0.5:ffffffff 0.505:b0b0b0ff 0.53:303030ff 0.6:060606ff 1:000000ff",
			"smooth"
		)
	end
	local ring = Ramp(
		s,
		Make(
			s,
			"gradient",
			nil,
			{ width = map, height = map, type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 }
		),
		"0:ffffffff 0.015:a0a0a0ff 0.05:303030ff 0.14:080808ff 0.3:000000ff 1:000000ff",
		"smooth"
	)
	local trap = Pick(s, "0.r 1.r 2.r one", bar(0, 0, 1, 0), bar(0, 0, 0, 1), ring)

	local sum: string? = nil
	local stalks: string? = nil
	for index = 1, JULIA_STEPS do
		z = Add(s, "lookup", { step, z }, { filter = "bilinear", wrap = "clamp" })
		sum = if sum == nil then z else Math(s, "add", z, sum :: string, "b")
		if index >= 2 and index <= 16 then
			local caught = Add(s, "lookup", { trap, z }, { filter = "bilinear", wrap = "clamp" })
			stalks = if stalks == nil then caught else Math(s, "maximum", stalks :: string, caught)
		end
	end

	local depth = Pick(s, "0.b 0.b 0.b one", sum :: string)
	local body = Ramp(
		s,
		depth,
		"0:000000ff 0.02:03030cff 0.06:0d0a30ff 0.12:22206cff 0.2:3a3fa8ff 0.32:6a4cc0ff 0.45:b0508eff 0.58:5a2a58ff 0.7:1c1030ff 1:080510ff",
		"smooth"
	)
	local lit = Levels(s, depth, 0.02, 0.3)
	local gold = Ramp(
		s,
		Pick(s, "0.r 0.r 0.r one", stalks :: string),
		"0:000000ff 0.5:100406ff 0.75:6a2410ff 0.92:f08a38ff 1:fff0d0ff",
		"smooth"
	)
	local cyan = Ramp(
		s,
		Pick(s, "0.g 0.g 0.g one", stalks :: string),
		"0:000000ff 0.5:010810ff 0.75:0a3c5cff 0.92:38b0e0ff 1:e8ffffff",
		"smooth"
	)
	local seed = Ramp(
		s,
		Pick(s, "0.b 0.b 0.b one", stalks :: string),
		"0:000000ff 0.4:0c0412ff 0.75:602050ff 1:ffe8ffff",
		"smooth"
	)
	local picture = Math(s, "multiply", body, 0.75)
	picture = Blend(s, picture, Math(s, "multiply", gold, lit), "screen")
	picture = Blend(s, picture, Math(s, "multiply", cyan, lit), "screen", 0.9)
	picture = Blend(s, picture, Math(s, "multiply", seed, lit), "screen", 0.9)
	picture = Blend(s, picture, Add(s, "blur", { picture }, { radius = 20 }), "screen", 0.6)
	local half = size / 2
	picture = Pick(s, "0.r 0.g 0.b one", picture)
	picture = Add(
		s,
		"transform",
		{ picture },
		{ width = size, height = size, pivot_x = half, pivot_y = half, filter = "bilinear" }
	)
	Bind(s, picture, "degrees", "roll", 0)
	s.Graph:SetOutput("image", picture, { Space = "srgb" })
	return s
end

-- The black hole --------------------------------------------------------------

-- Reads one axis of a vector image: 0.5 plus the offset from the centre along
-- (x, y), times the length of (x, y).
local function Axis(s: Sheet, vector: string?, x: number, y: number, size: Params?): string
	local square = x * x + y * y
	local ax, ay = x / square, y / square
	local params: Params =
		{ start_x = 0.5 - ax / 2, start_y = 0.5 - ay / 2, end_x = 0.5 + ax / 2, end_y = 0.5 + ay / 2 }
	for key, value in size or {} do
		params[key] = value
	end
	return Make(s, "gradient", vector, params)
end

-- Turns a centred vector image into red = angle (one turn over 0..1) and
-- green = distance from the centre, 0.5 reaching 1. There is no arctangent
-- node: |y| / (|x| + |y|) is close to one, a ramp bends it true, and two
-- masks unfold the four quadrants.
local function Polar(s: Sheet, vector: string, half: string): string
	local folded = Blend(s, vector, half, "difference")
	local sum = Make(s, "gradient", folded, { start_x = 0, start_y = 0, end_x = 1, end_y = 1 })
	local rise = Make(s, "gradient", folded, { start_x = 0, start_y = 0, end_x = 0, end_y = 2 })
	local stops = {}
	for index = 0, 15 do
		local t = index / 15
		local level = math.floor(math.atan2(t, 1 - t) / (math.pi / 2) * 255 + 0.5)
		table.insert(stops, string.format("%.6f:%02x%02x%02xff", t, level, level, level))
	end
	local quarter = Ramp(s, Math(s, "divide", rise, sum), table.concat(stops, " "))
	local right = Make(s, "gradient", vector, { start_x = 0.49999, start_y = 0, end_x = 0.50001, end_y = 0 })
	local upper = Make(s, "gradient", vector, { start_x = 0, start_y = 0.49999, end_x = 0, end_y = 0.50001 })
	local eighth = Levels(s, quarter, 0, 1, 0, 0.5)
	local side = Blend(s, Add(s, "invert", { eighth }), eighth, nil, 1, right)
	local turn = Levels(s, side, 0, 1, 0, 0.5)
	local angle = Blend(s, Add(s, "invert", { turn }), turn, nil, 1, upper)
	local distance =
		Make(s, "gradient", vector, { type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 })
	return Pick(s, "0.r 1.r zero one", angle, distance)
end

local SHADOW, EINSTEIN, DISC_IN, DISC_OUT, TILT = 0.122, 0.150, 0.150, 0.46, 0.17

-- The hole and its disc, on a canvas of their own: level, and later turned into place.
local function Hole(width: number, height: number): Sheet
	local s = NewSheet("hole", width, height, "wide")
	local half = Grey(s, 0.5)
	local aspect = height / width
	local position = Pick(
		s,
		"0.r 1.r zero one",
		Axis(s, nil, 1, 0),
		Make(s, "gradient", nil, { start_x = 0, start_y = 0.5 - 0.5 / aspect, end_x = 0, end_y = 0.5 + 0.5 / aspect })
	)
	local radius =
		Make(s, "gradient", position, { type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 })

	-- Light passing at r comes from r - e^2 / r, e being the Einstein radius. So the
	-- position is pulled through the centre by e^2 / r^2: a mix with its own mirror.
	local pull = Math(s, "power", Math(s, "divide", Grey(s, EINSTEIN / math.sqrt(2) / 0.5), radius), 2)
	local mirror = Add(s, "invert", { position })
	local full = Blend(s, position, mirror, nil, 1, pull)
	-- Gas behind the hole is bent in full, gas in front not at all, gas beside it
	-- by half. `slope` is the sine of the angle above or below the disc.
	local height1 = Pick(s, "0.g 0.g 0.g one", Blend(s, position, half, "difference"))
	local slope = Math(s, "divide", height1, Levels(s, radius, 0, 1, 0, 0.5))
	local above = Make(s, "gradient", position, { start_x = 0, start_y = 0.50001, end_x = 0, end_y = 0.49999 })
	local share =
		Blend(s, Math(s, "power", Levels(s, slope, 1, 0, 0, 0.8909), 6), Levels(s, slope, 0, 1, 0.5, 1), nil, 1, above)
	local bent = Blend(s, position, mirror, nil, 1, Math(s, "multiply", pull, share))
	-- Close to the shadow the far side shows again, upside down, wherever the
	-- front of the disc does not cover it.
	local flat = Pick(s, "0.r 1.r zero one", Axis(s, position, 1, 0), Axis(s, position, 0, 1 / TILT))
	local clear = Make(s, "gradient", flat, { type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 })
	local inner = Math(
		s,
		"multiply",
		Levels(s, radius, 0.2861, 0.2860),
		Math(s, "maximum", above, Levels(s, clear, 0.84, 0.8401))
	)
	bent = Blend(s, bent, full, nil, 1, inner)

	-- Streaks of the disc: angle across, distance down. Both axes tile.
	local function streaks(scale: number, octaves: number, seed: number, low: number, high: number): string
		local grain = Noise(s, scale, octaves, seed, { width = 1024, height = 512, gain = 0.62 })
		return Levels(s, grain, low, high)
	end
	local bold, thin, wisps = streaks(3, 7, 81, 0.3, 0.72), streaks(5, 6, 82, 0.28, 0.72), streaks(8, 5, 83, 0.3, 0.7)

	local speeds = { { "spin1", 1 }, { "spin2", 2 }, { "spin3", 3 } }
	for _, speed in speeds do
		s.Graph:SetParameter(speed[1] :: string, 0)
	end

	-- The disc seen on the plane `vector` reads, as colour with its density in alpha.
	local function disc(vector: string): string
		local plane = Pick(s, "0.r 1.r zero one", Axis(s, vector, 1, 0), Axis(s, vector, 0, 1 / TILT))
		local polar = Polar(s, plane, half)
		local out = Add(
			s,
			"levels",
			{ polar },
			{ input_minimum = DISC_IN / 0.5, input_maximum = DISC_OUT / 0.5, channels = "g" }
		)
		local across = Pick(s, "0.g 0.g 0.g one", out)
		-- Wind the streaks into a spiral: the angle gains with distance. Red holds
		-- half a turn so the sum stays in range; the lookups scale it back.
		local wound = Add(s, "levels", { out }, { output_maximum = 0.5, channels = "r" })
		wound = Math(s, "add", wound, Levels(s, across, 0, 1, 0, 0.45, 1.6), "r")
		local function layer(image: string, input: string, turns: number, rows: number): string
			local node = Add(s, "lookup", { image, wound }, { wrap = "repeat", scale_x = turns, scale_y = rows })
			s.Graph:Bind(node, "offset_x", input)
			return node
		end
		-- Inner gas laps outer gas: three belts at their own speeds, mixed by distance.
		local inner, middle, outer = layer(bold, "spin1", 2, 2), layer(thin, "spin2", 2, 1), layer(bold, "spin3", 2, 1)
		local gas = Blend(
			s,
			inner,
			middle,
			nil,
			1,
			Ramp(s, across, "0:000000ff 0.16:202020ff 0.34:ffffffff 1:ffffffff", "smooth")
		)
		gas =
			Blend(s, gas, outer, nil, 1, Ramp(s, across, "0:000000ff 0.42:000000ff 0.75:ffffffff 1:ffffffff", "smooth"))
		gas = Blend(s, gas, layer(wisps, "spin2", 4, 3), "overlay", 0.5)
		gas = Math(s, "multiply", gas, Levels(s, layer(thin, "spin1", 2, 6), 0, 1, 0.65, 1))

		local profile = Ramp(
			s,
			across,
			"0:000000ff 0.03:404040ff 0.075:ffffffff 0.3:c8c8c8ff 0.6:808080ff 0.85:303030ff 1:000000ff",
			"smooth"
		)
		local density = Math(s, "multiply", Levels(s, gas, 0.02, 0.9, 0.3, 1), profile)
		-- Gas on the left comes at the viewer: brighter and bluer.
		local beam = Ramp(
			s,
			Axis(s, plane, 1, 0),
			"0:ffffffff 0.25:f4f4f4ff 0.42:b8b8b8ff 0.6:707070ff 0.8:484848ff 1:303030ff",
			"smooth"
		)
		local heat = Math(s, "multiply", density, beam)
		local warmth =
			Blend(s, heat, Ramp(s, across, "0:ffffffff 0.2:c0c0c0ff 0.55:606060ff 1:202020ff", "smooth"), nil, 0.35)
		warmth = Math(s, "multiply", warmth, Levels(s, density, 0, 0.5))
		local colour = Ramp(
			s,
			warmth,
			"0:000000ff 0.1:2a0602ff 0.2:7a1c04ff 0.32:d2500cff 0.44:ff8f2aff 0.57:ffc46eff 0.7:ffe9c4ff 0.84:fffaf4ff 1:e8f2ffff",
			"smooth"
		)
		return Pick(s, "0.r 0.g 0.b 1.r", colour, Levels(s, warmth, 0, 0.5, 0, 1, 1.4))
	end

	local empty = Make(s, "solid", nil, { colour = { X = 0, Y = 0, Z = 0, W = 0 } })
	local function only(image: string, mask: string): string
		return Blend(s, empty, image, nil, 1, mask)
	end
	-- Soft edges: gas thins out where its image ends, so no stair steps show.
	local rim = Math(s, "maximum", Levels(s, radius, 0.2861, 0.272), Levels(s, radius, 0.2861, 0.2862))
	local gas = disc(bent)
	local far = Math(s, "maximum", above, inner)
	local picture = only(gas, Math(s, "multiply", far, rim))
	local black = Make(s, "solid", nil, { colour = { X = 0, Y = 0, Z = 0, W = 1 } })
	local edge = Levels(s, radius, (SHADOW + 0.0015) / 0.5, (SHADOW - 0.0015) / 0.5)
	picture = Blend(s, picture, black, nil, 1, edge)
	-- The photon ring: light that went round the hole, thin as a wire.
	local at = SHADOW / 0.5
	local ring = Ramp(
		s,
		radius,
		string.format(
			"0:000000ff %.4f:000000ff %.4f:602000ff %.4f:fff0d8ff %.4f:ffb868ff %.4f:401404ff %.4f:000000ff 1:000000ff",
			at - 0.012,
			at - 0.004,
			at + 0.001,
			at + 0.006,
			at + 0.018,
			at + 0.045
		),
		"smooth"
	)
	local ringLight =
		Math(s, "multiply", ring, Ramp(s, Axis(s, position, 1, 0), "0:ffffffff 0.4:f0f0f0ff 0.6:909090ff 1:505050ff"))
	picture = Blend(s, picture, Pick(s, "0.r 0.g 0.b 0.r", ringLight), "screen")
	picture = Blend(s, picture, only(gas, Add(s, "invert", { far })))

	-- The masks are hard, so their stairs are smoothed here, before the frame enlarges them.
	picture = Add(s, "blur", { picture }, { radius = 1.8 })
	s.Graph:SetOutput("image", picture, { Space = "srgb", Format = "rgba8" })
	return s
end

-- The planet ------------------------------------------------------------------

type Corner = { number } -- u, v, then attribute 0 (four) and attribute 1 (four)

-- An EditableMesh whose UVs are places in the picture. The mesh nodes of a graph
-- draw it there, so its attributes become images.
local function PictureMesh(name: string, corners: { Corner }, indices: { number }): EditableMesh
	local stride = 52
	local vertices = buffer.create(#corners * stride)
	for index, corner in corners do
		local at = (index - 1) * stride
		buffer.writef32(vertices, at, corner[1] * 16)
		buffer.writef32(vertices, at + 4, corner[2] * 9)
		for field = 1, 10 do
			buffer.writef32(vertices, at + 8 + field * 4, corner[field] or 0)
		end
	end
	local order = buffer.create(#indices * 4)
	for index, value in indices do
		buffer.writeu32(order, (index - 1) * 4, value)
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = workspace
	local layout = {
		VertexCount = #corners,
		IndexFormat = "u32",
		Stride = stride,
		Position = 0,
		UV = 12,
		Attribute0 = 20,
		Attribute1 = 36,
	}
	assert(mesh:SetGeometryFromBuffer(layout :: any, vertices, order), `{name}: the geometry was refused`)
	return mesh
end

-- The near half of a globe filling the unit square. Attribute 0 is longitude and
-- latitude, 0..1 over the half that shows; attribute 1 is the normal.
local function GlobeMesh(): EditableMesh
	local rings, sides = 48, 128
	local corners: { Corner }, indices: { number } = {}, {}
	for ring = 0, rings do
		local tilt = ring / rings * math.pi / 2
		for side = 0, sides do
			local turn = side / sides * math.pi * 2
			local x, y, z = math.sin(tilt) * math.cos(turn), math.sin(tilt) * math.sin(turn), math.cos(tilt)
			local longitude = if ring == rings then (if x >= 0 then 1 else 0) else math.atan2(x, z) / math.pi + 0.5
			table.insert(corners, {
				0.5 + x / 2,
				0.5 + y / 2,
				longitude,
				math.asin(math.clamp(y, -1, 1)) / math.pi + 0.5,
				0,
				1,
				0.5 + x / 2,
				0.5 + y / 2,
				z,
				1,
			})
		end
	end
	for ring = 0, rings - 1 do
		for side = 0, sides - 1 do
			local a = ring * (sides + 1) + side
			local b = a + sides + 1
			for _, index in { a, b, b + 1, a, b + 1, a + 1 } do
				table.insert(indices, index)
			end
		end
	end
	return PictureMesh("GlobeMesh", corners, indices)
end

-- The ringed giant, level, on a square canvas: the globe takes a third of the width.
local TILT_WORLD = 0.17 -- how far the plane of the rings opens towards the camera
local GLOBE = 0.40 -- globe diameter over canvas width
local function World(size: number, height: number, globe: EditableMesh, surface: string, relief: string): Sheet
	local s = NewSheet("world", size, height, "wide")
	local ball = math.floor(size * GLOBE + 0.5)
	local half = Grey(s, 0.5)
	local place = Make(
		s,
		"mesh_attribute",
		nil,
		{ width = ball, height = ball, mesh = globe.ContentId, attribute = 0, components = "xyz", padding = 3 }
	)
	local normal = Make(
		s,
		"mesh_attribute",
		nil,
		{ width = ball, height = ball, mesh = globe.ContentId, attribute = 1, components = "xyz", padding = 3 }
	)
	local skin = Add(s, "source", nil, { path = surface, interpretation = "data" })
	local bumps = Add(s, "source", nil, { path = relief, interpretation = "data" })

	-- Half the globe shows, so half the map's width: the offset turns the planet.
	local function wrapped(image: string): string
		local node = Add(s, "lookup", { image, place }, { wrap = "repeat", scale_x = 0.5, scale_y = 1 })
		s.Graph:Bind(node, "offset_x", "turn")
		return node
	end
	s.Graph:SetParameter("turn", 0)
	local colour = wrapped(skin)
	local bumped = Blend(s, normal, wrapped(bumps), nil, 0.16)
	-- Sunlight: the hole is up and to the right, a little behind the planet.
	local facing = Axis(s, bumped, 0.80, -0.52, { width = ball, height = ball })
	local depth = Pick(s, "0.b 0.b 0.b one", normal)
	local day = Levels(s, Blend(s, facing, depth, nil, 0.12), 0.47, 0.9, 0, 1, 1.1)
	local sunlight =
		Ramp(s, day, "0:000000ff 0.06:1c0705ff 0.16:6a2a18ff 0.34:c8875cff 0.6:ffe0b8ff 1:fffaf0ff", "smooth")
	local lit = Math(s, "multiply", colour, sunlight)
	-- Air: a thin bright rim on the day side, a faint blue one all round.
	local grazing = Levels(s, depth, 0.55, 0, 0, 1, 0.5)
	local air = Ramp(s, grazing, "0:000000ff 0.4:082028ff 0.75:2a7c98ff 1:b8f4ffff", "smooth")
	lit = Blend(s, lit, Math(s, "multiply", air, Levels(s, day, 0, 0.6)), "screen", 0.9)
	lit = Blend(s, lit, Math(s, "multiply", air, Grey(s, 0.1, ball, ball)), "screen")
	-- Storms flash on the night side: a few cells of a voronoi, reseeded by the clock.
	local flashes = Make(s, "voronoi", place, { width = ball, height = ball, scale = 13, feature = "f1" })
	local chosen = Make(s, "voronoi", place, { width = ball, height = ball, scale = 13, feature = "cell" })
	Bind(s, flashes, "seed", "storm", 1)
	s.Graph:Bind(chosen, "seed", "storm")
	local flash = Math(s, "multiply", Levels(s, flashes, 0.5, 0, 0, 1, 0.35), Levels(s, chosen, 0.965, 0.97))
	flash = Math(s, "multiply", Math(s, "multiply", flash, Levels(s, day, 0.04, 0)), colour)
	lit = Blend(
		s,
		lit,
		Math(
			s,
			"multiply",
			flash,
			Make(s, "solid", nil, { width = ball, height = ball, colour = { X = 0.7, Y = 0.8, Z = 1, W = 1 } })
		),
		"screen"
	)
	local body = Pick(s, "0.r 0.g 0.b 1.a", lit, normal)

	-- The rings lie in a plane seen edge on: squash the canvas and read distances.
	local flat = height / size
	local tilt = TILT_WORLD
	local across = Axis(s, nil, 1, 0)
	local plane = Pick(s, "0.r 1.r zero one", across, Axis(s, nil, 0, flat / tilt))
	local reach = Make(s, "gradient", plane, { type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 })
	local groove = Pick(s, "0.r zero zero one", reach)
	local coarse =
		Levels(s, Make(s, "noise", groove, { type = "value", scale = 26, octaves = 3, seed = 91 }), 0.25, 0.75)
	local fine = Levels(
		s,
		Make(s, "noise", groove, { type = "value", scale = 130, octaves = 4, seed = 92, gain = 0.7 }),
		0.2,
		0.8
	)
	local bandsOf = Ramp(
		s,
		reach,
		"0:000000ff 0.47:000000ff 0.49:303030ff 0.56:606060ff 0.6:f0f0f0ff 0.74:ffffffff 0.755:101010ff 0.775:101010ff 0.785:d0d0d0ff 0.92:a0a0a0ff 0.955:303030ff 0.965:808080ff 0.975:000000ff 1:000000ff"
	)
	local opacity = Math(s, "multiply", bandsOf, Levels(s, Blend(s, coarse, fine, nil, 0.5), 0.1, 0.9, 0.35, 1))
	local ice = Ramp(
		s,
		Blend(s, coarse, fine, nil, 0.35),
		"0:5a4438ff 0.3:a08468ff 0.55:d8c4a4ff 0.8:f4ead8ff 1:c8d8e4ff",
		"smooth"
	)
	-- The planet's shadow falls across the rings away from the light.
	local beside = Blend(s, Axis(s, plane, 0.5446, 0.8387), half, "difference")
	local past = Axis(s, plane, -0.8387, 0.5446)
	local shade =
		Math(s, "multiply", Levels(s, beside, GLOBE / 2 + 0.012, GLOBE / 2 - 0.02), Levels(s, past, 0.5, 0.53))
	local ringLight = Blend(s, ice, Grey(s, 0.02), nil, 1, shade)
	local rings = Pick(s, "0.r 0.g 0.b 1.r", ringLight, opacity)

	local function canvas(image: string): string
		return Add(
			s,
			"crop",
			{ image },
			{ x = -(size - ball) // 2, y = -(height - ball) // 2, width = size, height = height }
		)
	end
	local clear = Make(s, "solid", nil, { colour = { X = 0, Y = 0, Z = 0, W = 0 } })
	local front = Make(s, "gradient", nil, { start_x = 0, start_y = 0.4995, end_x = 0, end_y = 0.5005 })
	-- A halo of air outside the globe, brightest towards the light.
	local centre = Pick(s, "0.r 1.r zero one", across, Axis(s, nil, 0, flat))
	local limb = Make(s, "gradient", centre, { type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 })
	local rim = GLOBE
	local halo = Ramp(
		s,
		limb,
		string.format(
			"0:000000ff %.4f:000000ff %.4f:b0b0b0ff %.4f:383838ff %.4f:000000ff 1:000000ff",
			rim - 0.01,
			rim,
			rim + 0.02,
			rim + 0.07
		),
		"smooth"
	)
	halo = Math(s, "multiply", halo, Levels(s, Axis(s, centre, 0.8387, -0.5446), 0.5, 0.68))
	local sky =
		Pick(s, "0.r 0.g 0.b 1.r", Make(s, "solid", nil, { colour = { X = 0.45, Y = 0.85, Z = 1, W = 1 } }), halo)

	local picture = Blend(s, clear, rings, nil, 1, Add(s, "invert", { front }))
	picture = Blend(s, picture, sky, "screen")
	-- The front of the rings also shades the globe beneath it.
	local globeImage = canvas(body)
	local cast = Add(s, "crop", { opacity }, { x = 0, y = -math.floor(height * 0.035), width = size, height = height })
	globeImage = Blend(s, globeImage, Math(s, "multiply", globeImage, 0.28), nil, 0.9, cast)
	picture = Blend(s, picture, globeImage, nil, 1, Levels(s, limb, rim + 0.5 / size, rim - 2.5 / size))
	picture = Blend(s, picture, rings, nil, 1, front)
	s.Graph:SetOutput("image", picture, { Space = "srgb" })
	return s
end

-- Bent light, and the jets ----------------------------------------------------

local LENS_SPAN, GALAXY_WIDTH = 0.7, 0.30
-- Where the hole stands in the frame: its centre, the width of its canvas, its tilt.
local HOLE_X, HOLE_Y, HOLE_WIDTH, HOLE_ROLL = 0.605, 0.405, 0.74, -13

-- Strands wound round the jets and the loops of the magnetic field, as capsules
-- on a flat picture mesh. The kind is the channel: 0 and 1 the strands, 2 the loops.
local function FieldLines(aspect: number): string
	local rows = {}
	local roll = math.rad(HOLE_ROLL)
	local function place(across: number, along: number): (number, number)
		-- Picture coordinates in mesh units: 16 wide, 9 tall.
		local x = across * math.cos(roll) + along * math.sin(roll)
		local y = across * math.sin(roll) - along * math.cos(roll)
		return (HOLE_X + x) * 16, (HOLE_Y + y * aspect) * 9
	end
	local function trace(
		kind: number,
		radius: number,
		strength: number,
		steps: number,
		point: (t: number) -> (number, number, number)
	)
		local ax, ay, _ = point(0)
		for step = 1, steps do
			local bx, by, fade = point(step / steps)
			local x1, y1 = place(ax, ay)
			local x2, y2 = place(bx, by)
			table.insert(
				rows,
				string.format(
					"%.3f %.3f 0 %.3f %.3f 0 %.3f %.2f %d",
					x1,
					y1,
					x2,
					y2,
					radius * (0.35 + fade),
					strength * math.clamp(fade, 0, 1),
					kind
				)
			)
			ax, ay = bx, by
		end
	end
	for _, side in { 1, -1 } do
		for strand = 0, 5 do
			trace(strand % 2, 0.10, 1, 56, function(t)
				local along = 0.085 + t * 0.62
				local width = 0.010 + t * 0.062
				local turn = t * 13 + strand * math.pi / 3
				local depth = 0.6 + 0.4 * math.sin(turn)
				return math.cos(turn) * width, along * side, depth * (1 - t * 0.75)
			end)
		end
		for loop = 1, 6 do
			for _, hand in { 1, -1 } do
				trace(2, 0.06, 0.8, 26, function(t)
					local size = 0.13 + loop * 0.055
					local angle = t * math.pi * 0.5
					local r = size * math.cos(angle) ^ 2
					return hand * (r * math.cos(angle) + 0.004),
						side * (r * math.sin(angle) * 1.1 + 0.03),
						math.sin(t * math.pi) ^ 2 * (1 - loop * 0.11)
				end)
			end
		end
	end
	return table.concat(rows, ";")
end

-- The sky as the hole bends it, and the jets.
local function Lens(width: number, height: number, sheet: EditableMesh, sky: string, galaxy: string): Sheet
	local s = NewSheet("lens", width, height, "wide")
	local aspect = height / width
	-- Positions around the hole, LENS_SPAN units to the picture's width, so no corner clamps.
	local K = LENS_SPAN
	local function centred(at: number, scale: number): (number, number)
		return at - 0.5 / scale, at + 0.5 / scale
	end
	local left, right = centred(HOLE_X, K)
	local top, bottom = centred(HOLE_Y, K * aspect)
	local position = Pick(
		s,
		"0.r 1.r zero one",
		Make(s, "gradient", nil, { start_x = left, start_y = 0, end_x = right, end_y = 0 }),
		Make(s, "gradient", nil, { start_x = 0, start_y = top, end_x = 0, end_y = bottom })
	)
	local radius =
		Make(s, "gradient", position, { type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1, end_y = 0.5 })
	local einstein = EINSTEIN * HOLE_WIDTH * K
	local pull = Math(s, "power", Math(s, "divide", Grey(s, einstein / math.sqrt(2) / 0.5), radius), 2)
	local bent = Blend(s, position, Add(s, "invert", { position }), nil, 1, pull)

	local plate = Add(s, "source", nil, { path = sky, interpretation = "data" })
	local zoom = 0.8
	local picture = Add(
		s,
		"lookup",
		{ plate, bent },
		{ wrap = "repeat", scale_x = zoom / K, scale_y = zoom / (K * aspect) }
	)
	Bind(s, picture, "offset_x", "sky_x", 0)
	Bind(s, picture, "offset_y", "sky_y", 0)
	local spiral = Add(s, "source", nil, { path = galaxy, interpretation = "data" })
	local span = GALAXY_WIDTH * K
	local island = Add(s, "lookup", { spiral, bent }, { wrap = "transparent", scale_x = 1 / span, scale_y = 1 / span })
	Bind(s, island, "offset_x", "galaxy_x", 0)
	Bind(s, island, "offset_y", "galaxy_y", 0)
	picture = Blend(s, Math(s, "multiply", picture, 0.8), island, "screen", 0.95)
	-- Light piles up at the Einstein ring.
	local gain = Ramp(
		s,
		radius,
		string.format(
			"0:000000ff %.4f:000000ff %.4f:505050ff %.4f:202020ff %.4f:000000ff 1:000000ff",
			einstein * 2 * 0.8,
			einstein * 2,
			einstein * 2 * 1.2,
			einstein * 2 * 1.9
		),
		"smooth"
	)
	picture = Blend(s, picture, Math(s, "multiply", picture, gain), "add")

	-- Jets, at half size: they are soft.
	local w, h = width // 2, height // 2
	local roll = math.rad(HOLE_ROLL)
	local small = Add(s, "resize", { position }, { width = w, height = h, filter = "bilinear" })
	local half = Grey(s, 0.5, w, h)
	local along = Axis(s, small, math.sin(roll), -math.cos(roll), { width = w, height = h })
	local across = Axis(s, small, math.cos(roll), math.sin(roll), { width = w, height = h })
	local out = Math(s, "multiply", Blend(s, along, half, "difference"), 2)
	local off = Math(s, "multiply", Blend(s, across, half, "difference"), 2)
	local cone = Math(s, "divide", off, Levels(s, out, 0, 1, 0.03, 0.2))
	local body = Ramp(s, cone, "0:ffffffff 0.12:d0d0d0ff 0.35:606060ff 0.7:141414ff 1:000000ff", "smooth")
	local fade = Ramp(s, out, "0:000000ff 0.1:000000ff 0.16:ffffffff 0.35:b0b0b0ff 0.7:383838ff 1:000000ff", "smooth")
	local grain = Levels(s, Noise(s, 6, 6, 101, { width = 512, height = 512, gain = 0.6 }), 0.28, 0.72)
	local flowing = Pick(s, "0.r 1.r zero one", cone, out)
	local function stream(scaleX: number, scaleY: number, input: string): string
		local node = Add(s, "lookup", { grain, flowing }, { wrap = "repeat", scale_x = scaleX, scale_y = scaleY })
		s.Graph:Bind(node, "offset_y", input)
		return node
	end
	s.Graph:SetParameter("jet1", 0)
	s.Graph:SetParameter("jet2", 0)
	local churn = Blend(s, stream(0.35, 0.9, "jet1"), stream(0.7, 1.6, "jet2"), "overlay", 0.8)
	local jet = Math(s, "multiply", Math(s, "multiply", body, fade), Levels(s, churn, 0, 1, 0.25, 1))
	-- Knots of light run out along the strands.
	local lines = Make(
		s,
		"mesh_capsules",
		nil,
		{
			width = width,
			height = height,
			mesh = sheet.ContentId,
			capsules = FieldLines(width / height),
			channels = true,
			cell = 0.25,
		}
	)
	-- Its alpha is the unused fourth channel; without it nothing would survive a filter.
	local thread = Add(
		s,
		"resize",
		{ Pick(s, "0.r 0.g 0.b one", lines) },
		{ width = w, height = h, filter = "bilinear" }
	)
	local pulse =
		Make(s, "wave", Pick(s, "0.r zero zero one", out), { width = w, height = h, profile = "saw", scale = 7 })
	Bind(s, pulse, "phase", "pulse", 0)
	local pulses = Levels(s, pulse, 0.2, 1, 0.45, 1, 0.5)
	local function strand(channel: string): string
		return Pick(s, `0.{channel} 0.{channel} 0.{channel} one`, thread)
	end
	local strands = Math(s, "multiply", Math(s, "maximum", strand("r"), strand("g")), pulses)
	local aura = Add(s, "blur", { strands }, { radius = 7 })
	local glow = Blend(s, Math(s, "multiply", jet, 0.8), strands, "screen", 0.8)
	glow = Blend(s, glow, Levels(s, aura, 0, 0.6), "screen", 0.7)
	local jetColour =
		Ramp(s, glow, "0:000000ff 0.2:060c30ff 0.45:1c44b0ff 0.7:5aa8ffff 0.88:c8ecffff 1:ffffffff", "smooth")
	local loops =
		Ramp(s, Math(s, "multiply", strand("b"), Levels(s, churn, 0, 1, 0.5, 1)), "0:000000ff 0.4:142860ff 1:70a0ffff")
	local lights = Blend(s, jetColour, loops, "screen", 0.8)
	picture = Blend(
		s,
		picture,
		Add(s, "resize", { lights }, { width = width, height = height, filter = "bilinear" }),
		"screen"
	)
	s.Graph:SetOutput("image", picture, { Space = "srgb" })
	return s
end

-- A sheet covering the picture, for the capsules to lie on.
local function FlatMesh(): EditableMesh
	local function corner(u: number, v: number): Corner
		return { u, v, 0, 0, 0, 0, 0, 0, 0, 0 }
	end
	return PictureMesh(
		"FieldMesh",
		{ corner(0, 0), corner(0.99999, 0), corner(0.99999, 1), corner(0, 1) },
		{ 0, 1, 2, 0, 2, 3 }
	)
end

-- The asteroid belt -----------------------------------------------------------

-- Where the planet stands in the frame, and the plane its rings and belt share.
local WORLD_X, WORLD_Y, WORLD_WIDTH, WORLD_ROLL = 0.215, 0.60, 0.66, 9
local DAY, BELT_YEAR = 180, 720 -- seconds for one turn of the planet, and of the belt
local EYE = 1.02 -- distance from the camera to the planet, in frame widths

type Shape = { Points: { number }, Faces: { number } } -- six numbers a point: place, normal
type Rock = {
	Angle: number,
	Radius: number,
	Height: number,
	Size: number,
	Shape: number,
	Axis: Vector3,
	Spin: number,
	Phase: number,
	Depth: number,
}
type Belt = { Mesh: EditableMesh, Step: (time: number, frames: number) -> boolean }

-- One rock, coarse to fine: an icosahedron split up to three times, each point
-- pushed in or out by noise.
local function RockShapes(seed: number): { Shape }
	local golden = (1 + math.sqrt(5)) / 2
	local points: { Vector3 } = {}
	for _, p in
		{
			{ -1, golden, 0 },
			{ 1, golden, 0 },
			{ -1, -golden, 0 },
			{ 1, -golden, 0 },
			{ 0, -1, golden },
			{ 0, 1, golden },
			{ 0, -1, -golden },
			{ 0, 1, -golden },
			{ golden, 0, -1 },
			{ golden, 0, 1 },
			{ -golden, 0, -1 },
			{ -golden, 0, 1 },
		}
	do
		table.insert(points, Vector3.new(p[1], p[2], p[3]).Unit)
	end
	local faces: { number } = {
		1,
		12,
		6,
		1,
		6,
		2,
		1,
		2,
		8,
		1,
		8,
		11,
		1,
		11,
		12,
		2,
		6,
		10,
		6,
		12,
		5,
		12,
		11,
		3,
		11,
		8,
		7,
		8,
		2,
		9,
		4,
		10,
		5,
		4,
		5,
		3,
		4,
		3,
		7,
		4,
		7,
		9,
		4,
		9,
		10,
		5,
		10,
		6,
		3,
		5,
		12,
		7,
		3,
		11,
		9,
		7,
		8,
		10,
		9,
		2,
	}
	local stretch = Vector3.new(1, 0.6 + 0.3 * math.noise(seed * 3.7, 0.5) ^ 2, 0.78)
	local shapes: { Shape } = {}
	for level = 1, 4 do
		if level > 1 then
			local middles: { [number]: number } = {}
			local function middle(a: number, b: number): number
				local key = math.min(a, b) * 65536 + math.max(a, b)
				if middles[key] == nil then
					table.insert(points, ((points[a] + points[b]) / 2).Unit)
					middles[key] = #points
				end
				return middles[key]
			end
			local split: { number } = {}
			for at = 1, #faces, 3 do
				local a, b, c = faces[at], faces[at + 1], faces[at + 2]
				local ab, bc, ca = middle(a, b), middle(b, c), middle(c, a)
				for _, corner in { a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca } do
					table.insert(split, corner)
				end
			end
			faces = split
		end
		local placed: { Vector3 }, normals: { Vector3 } = {}, {}
		for index, point in points do
			local bump = 1
				+ 0.55 * math.noise(point.X * 1.3 + seed, point.Y * 1.3, point.Z * 1.3)
				+ 0.26 * math.noise(point.X * 3.1 + seed, point.Y * 3.1, point.Z * 3.1)
				+ 0.12 * math.noise(point.X * 7.3 + seed, point.Y * 7.3, point.Z * 7.3)
			placed[index] = point * stretch * bump
			normals[index] = Vector3.zero
		end
		for at = 1, #faces, 3 do
			local a, b, c = placed[faces[at]], placed[faces[at + 1]], placed[faces[at + 2]]
			local normal = (b - a):Cross(c - a)
			for corner = at, at + 2 do
				normals[faces[corner]] += normal
			end
		end
		local flat: { number } = {}
		for index, point in placed do
			local normal = normals[index].Unit
			for _, value in { point.X, point.Y, point.Z, normal.X, normal.Y, normal.Z } do
				table.insert(flat, value)
			end
		end
		table.insert(shapes, { Points = flat, Faces = faces })
	end
	return shapes
end

-- The belt: a few hundred rocks circling the planet just outside its rings, seen in
-- perspective, so the near ones are large and the far ones pass behind the globe.
-- The mesh nodes have no depth test, so rocks are drawn far to near. Attribute 0 is
-- light, side (1 is nearer than the planet) and depth; attribute 1 is where on the
-- rock a point is, for its grain, and how far it faces up.
local function NewBelt(aspect: number, count: number): Belt
	local STRIDE, VERTICES, INDICES = 52, 24000, 120000
	local mesh = Instance.new("EditableMesh")
	mesh.Name = "BeltMesh"
	mesh.Parent = workspace
	local shapes = {}
	for index = 1, 9 do
		shapes[index] = RockShapes(index * 17.3)
	end
	local random = Random.new(11)
	local rocks: { Rock } = {}
	for index = 1, count do
		local giant = index <= 9
		table.insert(rocks, {
			Angle = if giant then index / 9 * math.pi * 2 + 0.35 else random:NextNumber() * math.pi * 2,
			Radius = 0.50 + (random:NextNumber() + random:NextNumber() - 1) * (if giant then 0.06 else 0.105),
			Height = (random:NextNumber() + random:NextNumber() + random:NextNumber() - 1.5) * 0.028,
			Size = if giant then 0.013 + 0.011 * random:NextNumber() else 0.0011 + 0.0095 * random:NextNumber() ^ 5,
			Shape = random:NextInteger(1, #shapes),
			Axis = Vector3.new(random:NextNumber() - 0.5, random:NextNumber() - 0.5, random:NextNumber() - 0.5).Unit,
			Spin = math.pi * 2 / (random:NextNumber() * 70 + 25),
			Phase = random:NextNumber() * 6,
			Depth = 0,
		})
	end

	local lean, roll = math.asin(TILT_WORLD), math.rad(WORLD_ROLL)
	local sinLean, cosLean, sinRoll, cosRoll = math.sin(lean), math.cos(lean), math.sin(roll), math.cos(roll)
	local globe = WORLD_WIDTH * GLOBE / 2
	local hole = Vector3.new(HOLE_X - WORLD_X, (HOLE_Y - WORLD_Y) * aspect, 0.16)
	local vertices, order = buffer.create(VERTICES * STRIDE), buffer.create(INDICES * 4)
	local moment, vertexCount, indexCount, reached = 0, 0, 0, 0
	local places: { [Rock]: Vector3 } = {}

	local function draw(index: number)
		local rock = rocks[index]
		local place = places[rock]
		local near = EYE / (EYE - place.Z)
		local size = rock.Size * near
		local x, y = WORLD_X + place.X * near, WORLD_Y + place.Y * near / aspect
		if x < -size * 2 or x > 1 + size * 2 or y < -size * 3 or y > 1 + size * 3 then
			return
		end
		local level = if size < 0.0035 then 1 elseif size < 0.009 then 2 elseif size < 0.022 then 3 else 4
		local shape = shapes[rock.Shape][level]
		local points, faces = shape.Points, shape.Faces
		if vertexCount + #points // 6 > VERTICES or indexCount + #faces > INDICES then
			return
		end
		local _, _, _, a, b, c, d, e, f, g, h, i = CFrame.fromAxisAngle(rock.Axis, rock.Phase + moment * rock.Spin)
			:GetComponents()
		local light = (hole - place).Unit
		-- The planet's shadow: behind it as the light falls, and no further out than its edge.
		local along = place:Dot(hole.Unit)
		local aside = (place - hole.Unit * along).Magnitude
		local sun = if along < 0 then math.clamp((aside - globe) / 0.02, 0.04, 1) else 1
		local lightX, lightY, lightZ = light.X, light.Y, light.Z
		local side = if place.Z > 0 then 1 else 0
		local depth = math.clamp(0.5 + place.Z * 0.7, 0, 1)
		local grainX, grainY = index * 0.37 % 1, index * 0.61 % 1
		local facing = table.create(#points // 6, 0)
		local base = vertexCount
		for point = 0, #points // 6 - 1 do
			local from = point * 6
			local px, py, pz = points[from + 1], points[from + 2], points[from + 3]
			local nx, ny, nz = points[from + 4], points[from + 5], points[from + 6]
			local normalX, normalY, normalZ =
				a * nx + b * ny + c * nz, d * nx + e * ny + f * nz, g * nx + h * ny + i * nz
			facing[point + 1] = normalZ
			local at = (base + point) * STRIDE
			buffer.writef32(vertices, at, px)
			buffer.writef32(vertices, at + 4, py)
			buffer.writef32(vertices, at + 8, pz)
			buffer.writef32(vertices, at + 12, x + (a * px + b * py + c * pz) * size)
			buffer.writef32(vertices, at + 16, y + (d * px + e * py + f * pz) * size / aspect)
			buffer.writef32(
				vertices,
				at + 20,
				math.max(0, normalX * lightX + normalY * lightY + normalZ * lightZ) * sun
			)
			buffer.writef32(vertices, at + 24, side)
			buffer.writef32(vertices, at + 28, depth)
			buffer.writef32(vertices, at + 32, 1)
			buffer.writef32(vertices, at + 36, 0.35 + (grainX + px) * 0.2)
			buffer.writef32(vertices, at + 40, 0.35 + (grainY + py + pz * 0.3) * 0.2)
			buffer.writef32(vertices, at + 44, 0.5 - normalY / 2)
			buffer.writef32(vertices, at + 48, 1)
		end
		for at = 1, #faces, 3 do
			local one, two, three = faces[at], faces[at + 1], faces[at + 2]
			if facing[one] + facing[two] + facing[three] > 0 then
				buffer.writeu32(order, indexCount * 4, base + one - 1)
				buffer.writeu32(order, indexCount * 4 + 4, base + two - 1)
				buffer.writeu32(order, indexCount * 4 + 8, base + three - 1)
				indexCount += 3
			end
		end
		vertexCount += #points // 6
	end

	-- Draws the belt as it stands at `time`, a share of the rocks a call, and hands the
	-- mesh over on the last of `frames` calls. True when it did.
	local function step(time: number, frames: number): boolean
		if reached == 0 then
			moment, vertexCount, indexCount = time, 0, 0
			for _, rock in rocks do
				local angle = rock.Angle + time / BELT_YEAR * math.pi * 2
				local x, z = math.sin(angle) * rock.Radius, math.cos(angle) * rock.Radius
				local y = z * sinLean - rock.Height * cosLean
				local depth = z * cosLean + rock.Height * sinLean
				rock.Depth = depth
				places[rock] = Vector3.new(x * cosRoll - y * sinRoll, x * sinRoll + y * cosRoll, depth)
			end
			table.sort(rocks, function(one: Rock, two: Rock): boolean
				return one.Depth < two.Depth
			end)
		end
		local last = math.min(#rocks, reached + math.ceil(#rocks / frames))
		for index = reached + 1, last do
			draw(index)
		end
		reached = last
		if reached < #rocks then
			return false
		end
		reached = 0
		local layout = {
			VertexCount = vertexCount,
			IndexFormat = "u32",
			Stride = STRIDE,
			Position = 0,
			UV = 12,
			Attribute0 = 20,
			Attribute1 = 36,
		}
		local points, corners = buffer.create(vertexCount * STRIDE), buffer.create(indexCount * 4)
		buffer.copy(points, 0, vertices, 0, vertexCount * STRIDE)
		buffer.copy(corners, 0, order, 0, indexCount * 4)
		assert(mesh:SetGeometryFromBuffer(layout :: any, points, corners), "BeltMesh: the geometry was refused")
		return true
	end
	return { Mesh = mesh, Step = step }
end

-- Paints the belt: two outputs, the rocks behind the planet and those before it.
local function Belts(width: number, height: number, mesh: EditableMesh): Sheet
	local s = NewSheet("belt", width, height, "wide")
	local function attribute(channel: number): string
		return Make(
			s,
			"mesh_attribute",
			nil,
			{ mesh = mesh.ContentId, attribute = channel, components = "xyz", padding = 0 }
		)
	end
	local state, at = attribute(0), attribute(1)
	local light = Pick(s, "0.r 0.r 0.r one", state)
	local side = Pick(s, "0.g 0.g 0.g one", state)
	local depth = Pick(s, "0.b 0.b 0.b one", state)
	local up = Pick(s, "0.b 0.b 0.b one", at)
	local grain = Make(s, "noise", at, { type = "gradient", scale = 26, octaves = 5, seed = 111, gain = 0.6 })
	local pits = Make(s, "voronoi", at, { scale = 30, seed = 112, feature = "f1" })
	local rough = Blend(s, grain, Levels(s, pits, 0, 0.6), "multiply", 0.6)
	local tilt = Axis(s, Add(s, "normal", { rough }, { strength = 4 }), 0.5, -0.8)
	local lit = Math(s, "multiply", Levels(s, light, 0.02, 0.8, 0, 1, 1.2), Levels(s, tilt, 0.25, 0.7, 0.25, 1))
	local glow = Ramp(s, lit, "0:000000ff 0.12:2a1008ff 0.35:a04a1cff 0.65:ffb062ff 1:fff2dcff", "smooth")
	local stone = Ramp(s, rough, "0:1a1614ff 0.5:6a5c54ff 1:d8ccc0ff")
	local body = Math(s, "multiply", stone, glow)
	-- The nebula above fills in what the hole does not light.
	local fill = Math(s, "multiply", Ramp(s, up, "0:181428ff 0.5:3a3c68ff 1:8c94d8ff", "smooth"), rough)
	body = Math(s, "add", body, Math(s, "multiply", fill, Grey(s, 1)))
	-- Dust between the eye and the far side.
	body = Blend(
		s,
		body,
		Make(s, "solid", nil, { colour = { X = 0.20, Y = 0.11, Z = 0.17, W = 1 } }),
		nil,
		0.6,
		Levels(s, depth, 0.5, 0.15)
	)
	local near = Pick(s, "0.r 0.g 0.b 1.a", body, state)
	local clear = Make(s, "solid", nil, { colour = { X = 0, Y = 0, Z = 0, W = 0 } })
	s.Graph:SetOutput("near", Blend(s, clear, near, nil, 1, Levels(s, side, 0.49, 0.51)), { Space = "srgb" })
	s.Graph:SetOutput("far", Blend(s, clear, near, nil, 1, Levels(s, side, 0.51, 0.49)), { Space = "srgb" })
	return s
end

-- A picture another graph made, and its size.
type Layer = { Uri: string, Width: number, Height: number }

-- Everything in one frame, and the camera it is seen through.
local function Finish(
	width: number,
	height: number,
	hole: Layer,
	world: Layer,
	near: Layer,
	far: Layer,
	lens: Layer
): Sheet
	local s = NewSheet("finish", width, height, "byte")
	local function source(uri: string): string
		return Add(s, "source", nil, { path = uri, interpretation = "data" })
	end
	-- Sets a canvas into the frame: its centre at (x, y), so many frame widths wide.
	local function set(image: string, w: number, h: number, x: number, y: number, span: number, degrees: number): string
		local scale = span * width / w
		return Add(
			s,
			"transform",
			{ image },
			{
				width = width,
				height = height,
				filter = "bilinear",
				pivot_x = w / 2,
				pivot_y = h / 2,
				scale_x = scale,
				scale_y = scale,
				degrees = degrees,
				translate_x = x * width - w / 2,
				translate_y = y * height - h / 2,
			}
		)
	end
	local solid = function(r: number, g: number, b: number, w: number?, h: number?): string
		return Make(s, "solid", nil, { width = w, height = h, colour = { X = r, Y = g, Z = b, W = 1 } })
	end

	local frame = Add(s, "resize", { source(lens.Uri) }, { width = width, height = height, filter = "bilinear" })
	frame = Blend(s, frame, set(source(hole.Uri), hole.Width, hole.Height, HOLE_X, HOLE_Y, HOLE_WIDTH, HOLE_ROLL))
	frame = Blend(s, frame, set(source(far.Uri), far.Width, far.Height, 0.5, 0.5, 1, 0))
	frame =
		Blend(s, frame, set(source(world.Uri), world.Width, world.Height, WORLD_X, WORLD_Y, WORLD_WIDTH, WORLD_ROLL))
	frame = Blend(s, frame, set(source(near.Uri), near.Width, near.Height, 0.5, 0.5, 1, 0))

	-- Bloom: what is bright, at five sizes, each half the last.
	local bright = Levels(s, frame, 0.45, 1, 0, 1, 0.8)
	local spread: string? = nil
	local pyramid = {}
	local level = bright
	for index = 1, 6 do
		local w, h = math.max(8, width // 2 ^ index), math.max(4, height // 2 ^ index)
		level = Add(
			s,
			"blur",
			{ Add(s, "resize", { level }, { width = w, height = h, filter = "bilinear" }) },
			{ radius = 5 }
		)
		pyramid[index] = { level, w, h }
	end
	for index = 6, 1, -1 do
		local entry = pyramid[index]
		local image = entry[1] :: string
		if spread ~= nil then
			local grown = Add(
				s,
				"resize",
				{ spread :: string },
				{ width = entry[2], height = entry[3], filter = "bilinear" }
			)
			image = Blend(s, image, grown, nil, 0.58)
		end
		spread = image
	end
	local bloom = Add(s, "resize", { spread :: string }, { width = width, height = height, filter = "bilinear" })

	-- Anamorphic streak: squeeze the picture flat sideways, blur, stretch it back.
	local quarterW, quarterH = width // 4, height // 4
	local hot = Levels(s, pyramid[1][1] :: string, 0.55, 1)
	local squeezed = Add(
		s,
		"blur",
		{ Add(s, "resize", { hot }, { width = width // 32, height = quarterH, filter = "bilinear" }) },
		{ radius = 12 }
	)
	local thin = Add(s, "resize", { squeezed }, { width = quarterW, height = quarterH, filter = "bilinear" })
	local streak = Math(s, "multiply", Levels(s, thin, 0.01, 0.4), solid(0.35, 0.55, 1, quarterW, quarterH))

	-- Lens ghosts: small copies of the hot parts, each with its tint.
	local ghosts = streak
	local hotSmall = Add(s, "resize", { hot }, { width = quarterW, height = quarterH, filter = "bilinear" })
	hotSmall = Add(s, "blur", { hotSmall }, { radius = 4 })
	-- Light that bounces once inside a lens lands across the middle, turned over.
	local turned = Add(s, "flip", { hotSmall }, { horizontal = true, vertical = true })
	for index, ghost in
		{
			{ 0.45, 0.5, 0.25, 0.1 },
			{ 0.8, 0.1, 0.35, 0.3 },
			{ 1.3, 0.15, 0.2, 0.5 },
			{ 0.35, 0.4, 0.15, 0.4 },
			{ 0.22, 0.3, 0.5, 0.35 },
		}
	do
		local copy = Add(
			s,
			"transform",
			{ if index == 4 then hotSmall else turned },
			{
				width = quarterW,
				height = quarterH,
				filter = "bilinear",
				pivot_x = quarterW / 2,
				pivot_y = quarterH / 2,
				scale_x = ghost[1],
				scale_y = ghost[1],
			}
		)
		ghosts = Blend(
			s,
			ghosts,
			Math(s, "multiply", copy, solid(ghost[2], ghost[3], ghost[4], quarterW, quarterH)),
			"screen",
			if index == 3 then 0.25 else 0.4
		)
	end
	local flare = Add(s, "resize", { ghosts }, { width = width, height = height, filter = "bilinear" })

	frame = Blend(s, frame, bloom, "screen", 0.62)
	frame = Blend(s, frame, flare, "screen", 0.45)

	-- Colour fringes: red a little larger and blue a little smaller than green.
	local function fringe(scale: number): string
		return Add(
			s,
			"transform",
			{ frame },
			{
				width = width,
				height = height,
				filter = "bilinear",
				pivot_x = width / 2,
				pivot_y = height / 2,
				scale_x = scale,
				scale_y = scale,
			}
		)
	end
	frame = Pick(s, "0.r 1.g 2.b one", fringe(1.0022), frame, fringe(1.0044))

	-- Sharpen, grade, darken the corners, add grain.
	local soft = Add(s, "blur", { frame }, { radius = 2 })
	frame = Math(s, "add", frame, Math(s, "multiply", Math(s, "subtract", frame, soft), 0.5))
	local tone = Add(
		s,
		"ramp",
		{ frame },
		{ factor = "luminance", interpolation = "smooth", stops = "0:3a4a70ff 0.35:7a7488ff 0.7:98846cff 1:a8906cff" }
	)
	frame = Blend(s, frame, tone, "soft_light", 0.5)
	frame = Levels(s, frame, 0.012, 0.97, 0, 1, 1.04)
	local corners = Make(s, "gradient", nil, { type = "radial", start_x = 0.5, start_y = 0.5, end_x = 1.22, end_y = 0.5 })
	frame = Math(s, "multiply", frame, Add(s, "invert", { Math(s, "power", corners, 2.6) }))
	local grain = Make(s, "noise", nil, { type = "value", scale = 620, octaves = 1 })
	Bind(s, grain, "seed", "grain", 0)
	frame = Blend(s, frame, grain, "overlay", 0.07)
	s.Graph:SetOutput("image", frame, { Space = "srgb" })
	return s
end

-- The scene ------------------------------------------------------------------

-- Every graph lives in one folder. `Speed` on it runs the clock faster or slower:
-- at 60 the planet turns once in three seconds and the belt in twelve.
local scene = Instance.new("Folder")
scene.Name = "ImageComposer"
scene:SetAttribute("Speed", 1)
scene.Parent = workspace

local total = 0
local function Commit(s: Sheet): ImageGraph
	Arrange(s, 250, 340)
	local graph = Instance.new("ImageGraph")
	graph.Name = s.Key
	graph.InstanceKey = s.Key
	graph:SetAttribute("Order", #scene:GetChildren() + 1)
	graph:SetAttribute("Nodes", s.Count)
	graph:SetAttribute("Width", s.Width)
	graph:SetAttribute("Height", s.Height)
	graph.Parent = scene
	s.Graph:CommitTo(graph)
	total += s.Count
	return graph
end
local function Placed(graph: ImageGraph, s: Sheet, output: string): Layer
	return { Uri = graph:GetImage(output), Width = s.Width, Height = s.Height }
end
-- Live canvases scale with DETAIL; both sides stay even.
local function Size(pixels: number): number
	return math.floor(pixels * DETAIL / 2 + 0.5) * 2
end

local WIDTH, HEIGHT = Size(1280), Size(720)
local ASPECT = HEIGHT / WIDTH

-- Painted once, in slices: each is far larger than the engine keeps resident.
local nebula = Commit(Nebula(2048, 1152))
local giant = Commit(Giant(2048, 1024))

-- Live: drawn again whenever an input moves.
local julia = Commit(Julia(Size(280)))
local lensSheet = Lens(Size(1120), Size(630), FlatMesh(), nebula:GetImage("image"), julia:GetImage("image"))
local lens = Commit(lensSheet)
local holeSheet = Hole(Size(832), Size(338))
local hole = Commit(holeSheet)
local worldSheet = World(Size(800), Size(400), GlobeMesh(), giant:GetImage("image"), giant:GetImage("relief"))
local planet = Commit(worldSheet)
local rocks = NewBelt(ASPECT, 1000)
rocks.Step(0, 1)
local beltSheet = Belts(Size(896), Size(504), rocks.Mesh)
local belt = Commit(beltSheet)
local finish = Commit(
	Finish(
		WIDTH,
		HEIGHT,
		Placed(hole, holeSheet, "image"),
		Placed(planet, worldSheet, "image"),
		Placed(belt, beltSheet, "near"),
		Placed(belt, beltSheet, "far"),
		Placed(lens, lensSheet, "image")
	)
)
scene:SetAttribute("Nodes", total)
scene:SetAttribute("Picture", finish:GetImage("image"))

-- Motion ---------------------------------------------------------------------

-- The galaxy's middle, in the frame: it drifts behind the hole, where its light
-- is drawn out into arcs and then a ring.
local function PlaceGalaxy(x: number, y: number)
	local scale = 0.5 / (LENS_SPAN * GALAXY_WIDTH)
	lens:SetInput("galaxy_x", 0.5 - (x - HOLE_X) / GALAXY_WIDTH - scale)
	lens:SetInput("galaxy_y", 0.5 - (y - HOLE_Y) * ASPECT / GALAXY_WIDTH - scale)
end

-- Sets every input for the moment `time`, in seconds.
local function Pose(time: number)
	-- Gas close to the hole laps the gas outside it.
	hole:SetInput("spin1", time * 0.030 % 1)
	hole:SetInput("spin2", time * 0.016 % 1)
	hole:SetInput("spin3", time * 0.008 % 1)
	planet:SetInput("turn", -time / DAY % 1)
	planet:SetInput("storm", math.floor(time * 5) % 1000)
	-- The constant of z * z + c wanders along the edge of the Mandelbrot set.
	local wander = time * 0.05
	local real, imaginary = -0.75 + 0.03 * math.cos(wander), 0.19 + 0.05 * math.sin(wander * 1.3)
	julia:SetInput("c", string.format("%.6f %.6f 0 0", 0.1 + real / 16, 0.1 + imaginary / 16))
	julia:SetInput("roll", time * 1.5 % 360)
	lens:SetInput("sky_x", (0.1 + time * 0.0006) % 1)
	lens:SetInput("sky_y", 0.1)
	lens:SetInput("jet1", -time * 0.21 % 1)
	lens:SetInput("jet2", -time * 0.37 % 1)
	lens:SetInput("pulse", -time * 0.5 % 1)
	-- Six minutes there and back, behind the hole halfway.
	local drift = 0.5 - 0.5 * math.cos(time / 360 * math.pi * 2)
	PlaceGalaxy(0.30 + 0.62 * drift, 0.20 + 0.42 * drift)
	finish:SetInput("grain", math.floor(time * 24) % 997)
end
Pose(0)

-- The belt is drawn over three beats and then left alone for five. Its two mesh
-- images are painted on the CPU, one after the other, and a mesh that changed
-- again before both were done would never be shown.
local DRAWN, RESTED = 3, 5
local clock, rested = 0, 0
game:GetService("RunService").Heartbeat:Connect(function(delta: number)
	local speed = scene:GetAttribute("Speed")
	clock += delta * (if typeof(speed) == "number" then speed else 1)
	scene:SetAttribute("Time", clock)
	Pose(clock)
	rested += 1
	if rested > RESTED and rocks.Step(clock, DRAWN) then
		rested = 0
	end
end)
