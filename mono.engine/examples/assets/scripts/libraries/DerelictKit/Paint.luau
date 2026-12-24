--!strict
-- A short way to write image graphs. The card draws every node, so a 2048 map costs
-- milliseconds where a Luau loop over its pixels costs seconds.
--
-- Values run from 0 to 1. Every pattern here wraps at the edges, so what is made of them tiles.

export type Params = { [string]: any }
export type Sheet = {
	Graph: any,
	Size: number,
	Count: number,
}

local Paint = {}

-- The names of each node kind's inputs, in order.
local PORTS: { [string]: { string } } = {}
for _, kind in NodeGraph.ImageKinds() do
	local ports = {}
	for _, input in kind.Inputs do
		table.insert(ports, input.Name)
	end
	PORTS[kind.Id] = ports
end

-- A square graph, `size` pixels a side. Its steps hold 16 bits, or slopes of soft heights show stairs.
function Paint.New(size: number): Sheet
	local graph = NodeGraph.Graph.newImage()
	graph:SetPrecision("wide")
	return { Graph = graph, Size = size, Count = 0 }
end

-- One node fed by `inputs`; answers its id.
function Paint.Add(s: Sheet, kind: string, inputs: { string }?, params: Params?): string
	s.Count += 1
	local id = `{kind}{s.Count}`
	s.Graph:AddNode(`image.{kind}`, params, nil, id)
	for index, input in inputs or {} do
		s.Graph:Link(input, "Image", id, PORTS[`image.{kind}`][index])
	end
	return id
end
local Add = Paint.Add

local function Make(s: Sheet, kind: string, at: string?, params: Params): string
	params.width = params.width or s.Size
	params.height = params.height or s.Size
	return Add(s, kind, if at ~= nil then { at } else nil, params)
end

-- An image of the world, such as an EditableImage, read as numbers.
function Paint.Source(s: Sheet, content: string): string
	return Add(s, "source", nil, { path = content, interpretation = "data" })
end

-- Smooth noise: `cells` across the picture. With `at`, its red and green are the place read.
function Paint.Noise(s: Sheet, cells: number, octaves: number, seed: number, gain: number?, at: string?): string
	return Make(s, "noise", at, {
		type = "gradient",
		scale = cells,
		octaves = octaves,
		seed = seed,
		gain = gain or 0.5,
		seamless = true,
	})
end

-- Cells: `feature` is f1, f2, f2_f1, edge or cell.
function Paint.Cells(s: Sheet, cells: number, feature: string, seed: number, random: number?): string
	return Make(s, "voronoi", nil, {
		scale = cells,
		feature = feature,
		seed = seed,
		randomness = random or 1,
		seamless = true,
	})
end

-- Bands: `count` across, turned by `degrees` (0 or 90 to tile). `profile` is sine, saw or triangle.
function Paint.Bands(s: Sheet, count: number, degrees: number, profile: string, phase: number?): string
	return Make(s, "wave", nil, {
		type = "bands",
		profile = profile,
		scale = count,
		degrees = degrees,
		phase = phase or 0,
	})
end

-- Places for Noise that make it `long` times longer down the picture than across.
-- Down and back up again, so it still tiles.
function Paint.Stretched(s: Sheet, long: number, sideways: boolean?): string
	local across = Make(s, "gradient", nil, if sideways then { start_x = 0, start_y = 0, end_x = 0, end_y = 1 } else {})
	local down = Paint.Levels(s, Paint.Bands(s, 1, if sideways then 0 else 90, "triangle"), 0, 1, 0, 1 / long)
	if sideways then
		return Paint.Pick(s, "0.r 1.r zero one", down, across)
	end
	return Paint.Pick(s, "0.r 1.r zero one", across, down)
end

function Paint.Pick(s: Sheet, picks: string, ...: string): string
	return Add(s, "channels", { ... }, { picks = picks })
end

-- Stretches low..high to outLow..outHigh. A low above high turns it round.
function Paint.Levels(s: Sheet, image: string, low: number, high: number, outLow: number?, outHigh: number?, gamma: number?): string
	return Add(s, "levels", { image }, {
		input_minimum = low,
		input_maximum = high,
		output_minimum = outLow or 0,
		output_maximum = outHigh or 1,
		gamma = gamma or 1,
	})
end

-- multiply, add, subtract, minimum, maximum, divide or power, with an image or a number.
function Paint.Math(s: Sheet, operation: string, a: string, b: string | number): string
	if type(b) == "number" then
		return Add(s, "math", { a }, { operation = operation, channels = "rgb", value = `{b} {b} {b} 1` })
	end
	return Add(s, "math", { a, b :: string }, { operation = operation, channels = "rgb" })
end

function Paint.Mul(s: Sheet, first: string, ...: string | number): string
	local result = first
	for _, factor in { ... } :: { string | number } do
		result = Paint.Math(s, "multiply", result, factor)
	end
	return result
end

function Paint.Max(s: Sheet, first: string, ...: string): string
	local result = first
	for _, other in { ... } :: { string } do
		result = Paint.Math(s, "maximum", result, other)
	end
	return result
end

function Paint.Not(s: Sheet, image: string): string
	return Add(s, "invert", { image })
end

-- `front` over `back` where `mask` is white.
function Paint.Mix(s: Sheet, back: string, front: string, mask: string, opacity: number?, mode: string?): string
	return Add(s, "blend", { back, front, mask }, { mode = mode or "normal", opacity = opacity or 1 })
end

function Paint.Blend(s: Sheet, back: string, front: string, mode: string, opacity: number?): string
	return Add(s, "blend", { back, front }, { mode = mode, opacity = opacity or 1 })
end

-- One colour, in the sRGB numbers of a paint chart.
function Paint.Solid(s: Sheet, r: number, g: number, b: number): string
	return Make(s, "solid", nil, { colour = { X = r / 255, Y = g / 255, Z = b / 255, W = 1 } })
end

function Paint.Grey(s: Sheet, value: number): string
	return Paint.Levels(s, Make(s, "solid", nil, {}), 0, 1, value, value)
end

-- Colours for a value: "0:rrggbbff 0.5:rrggbbff 1:rrggbbff".
function Paint.Ramp(s: Sheet, image: string, stops: string, interpolation: string?): string
	return Add(s, "ramp", { image }, { stops = stops, interpolation = interpolation or "linear", factor = "red" })
end

function Paint.Blur(s: Sheet, image: string, radius: number): string
	return Add(s, "blur", { image }, { radius = radius, seamless = true })
end

-- Moves pixels by a picture of noise, up to `pixels` each way.
function Paint.Warp(s: Sheet, image: string, by: string, pixels: number): string
	return Add(s, "warp", { image, by }, { strength = pixels, seamless = true })
end

-- Two noises in red and green, for Warp.
function Paint.Shake(s: Sheet, cells: number, octaves: number, seed: number): string
	return Paint.Pick(
		s,
		"0.r 1.r zero one",
		Paint.Noise(s, cells, octaves, seed),
		Paint.Noise(s, cells, octaves, seed + 1)
	)
end

-- What runs down from the white parts of `image`: `doublings` steps, each twice as long as the last.
function Paint.Run(s: Sheet, image: string, stride: number, doublings: number, keep: number): string
	local down = Make(s, "solid", nil, { colour = { X = 0.5, Y = 0, Z = 0, W = 1 } })
	local result = image
	for _ = 1, doublings do
		local moved = Add(s, "warp", { result, down }, { strength = stride * 2, seamless = true })
		result = Paint.Math(s, "maximum", result, Paint.Math(s, "multiply", moved, keep))
		stride *= 2
	end
	return result
end

-- The surface of a height: `depth` is how many pixels 0 to 1 stands for.
function Paint.Normal(s: Sheet, height: string, depth: number): string
	return Add(s, "normal", { height }, { strength = depth, height = "red", seamless = true })
end

function Paint.NormalBlend(s: Sheet, base: string, detail: string, strength: number?): string
	return Add(s, "normal_blend", { base, detail }, { strength = strength or 1 })
end

-- A copy with `levels` halvings, each kind of map averaged as it needs.
function Paint.Reduce(s: Sheet, image: string, levels: number, map: string): string
	return Add(s, "reduce", { image }, { levels = levels, map = map })
end

return Paint
