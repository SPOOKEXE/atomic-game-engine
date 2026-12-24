--!strict
-- What each surface of the kit looks like. A recipe runs once, when a part first wears it.

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Paint = require(script.Parent.Paint)

type Sheet = Paint.Sheet
-- What a recipe paints: colour, a height in 0 to 1 with its depth in pixels, roughness,
-- metalness and how open to light a place is.
export type Painted = {
	Colour: string,
	Height: string,
	Depth: number,
	Roughness: string,
	-- At most a half, but for foil that only the sun lights. The engine's lamps give no highlight and light only the
	-- part that is not metal, and black sky gives a metal nothing to mirror: a true metal
	-- would be black in every room of the film.
	Metalness: string,
	Open: string?,
	-- Roughness that creases add from afar, where they are too small to see one by one but still
	-- spread the highlight.
	Wide: number?,
}
export type Recipe = {
	-- Metres one picture covers.
	Span: number,
	Size: number,
	Paint: (s: Sheet) -> Painted,
	-- What the shader does on top: Chip is how easily paint leaves an edge, Grime how much
	-- dirt lies on it, Bare the colour under the paint.
	Chip: number?,
	Grime: number?,
	Bare: Vector3?,
	-- The alpha of the colour cuts holes.
	Cut: boolean?,
	-- The picture has no pattern that must line up, so each piece takes a part of its own of it.
	Roams: boolean?,
}

-- An image Luau draws on with rectangles, at `size` pixels a side.
local function Canvas(name: string, size: number): EditableImage
	local image = Instance.new("EditableImage")
	image.Name = name
	image.ColorSpace = "linear"
	image.Parent = ReplicatedStorage
	assert(image:Resize(size, size), `{name}: the size was refused`)
	return image
end

-- Hull tiles in rows. Red is the seam, green a tone and blue a kind, each tile its own.
local function Tiles(name: string, size: number, rows: number, columns: number, longest: number, seam: number, seed: number): string
	local image = Canvas(name, size)
	local random = Random.new(seed)
	image:DrawRectangle(Vector2.zero, Vector2.new(size, size), Color3.new(1, 0.5, 0.5))
	local height, width = size / rows, size / columns
	for row = 0, rows - 1 do
		local shift = random:NextInteger(0, columns - 1)
		local column = 0
		while column < columns do
			local long = math.min(random:NextInteger(1, longest), columns - column)
			local cuts = if random:NextNumber() < 0.16 then 2 else 1
			for cut = 0, cuts - 1 do
				local colour = Color3.new(0, random:NextNumber(), random:NextNumber())
				local x = math.round((column + shift) * width)
				local y = math.round((row + cut / cuts) * height)
				local far = math.round((column + shift + long) * width) - seam
				local low = math.round((row + (cut + 1) / cuts) * height) - seam
				for _, wrap in { 0, size } do
					image:DrawRectangle(Vector2.new(x - wrap, y), Vector2.new(far - x, low - y), colour)
				end
			end
			column += long
		end
	end
	return image.ContentId
end

-- A small picture worked out pixel by pixel, for a mark that repeats many times.
local function Stamp(name: string, size: number, at: (x: number, y: number) -> (number, number, number)): string
	local image = Canvas(name, size)
	local pixels = buffer.create(size * size * 4)
	for y = 0, size - 1 do
		for x = 0, size - 1 do
			local r, g, b = at((x + 0.5) / size, (y + 0.5) / size)
			local offset = (y * size + x) * 4
			buffer.writeu8(pixels, offset, math.round(math.clamp(r, 0, 1) * 255))
			buffer.writeu8(pixels, offset + 1, math.round(math.clamp(g, 0, 1) * 255))
			buffer.writeu8(pixels, offset + 2, math.round(math.clamp(b, 0, 1) * 255))
			buffer.writeu8(pixels, offset + 3, 255)
		end
	end
	assert(image:FromBuffer(pixels), `{name}: the pixels were refused`)
	return image.ContentId
end

-- `stamp` repeated `count` times across and down.
local function Repeated(s: Sheet, stamp: string, count: number): string
	local across = Paint.Add(s, "gradient", nil, { width = s.Size, height = s.Size })
	local down = Paint.Add(s, "gradient", nil, {
		width = s.Size,
		height = s.Size,
		start_x = 0,
		start_y = 0,
		end_x = 0,
		end_y = 1,
	})
	local place = Paint.Pick(s, "0.r 1.r zero one", across, down)
	return Paint.Add(s, "lookup", { Paint.Source(s, stamp), place }, { scale_x = count, scale_y = count, wrap = "repeat" })
end

local function Channel(s: Sheet, image: string, channel: string): string
	return Paint.Pick(s, `0.{channel} 0.{channel} 0.{channel} one`, image)
end

-- Scratches that all surfaces share: straight drawn lines, since lines of noise wander like
-- worms. Red runs mostly across, green mostly down, blue every way and short.
local scratchSheet = ""
local function ScratchSheet(): string
	if scratchSheet ~= "" then
		return scratchSheet
	end
	local size = 1024
	local image = Canvas("DerelictScratches", size)
	image:DrawRectangle(Vector2.zero, Vector2.new(size, size), Color3.new(0, 0, 0))
	local random = Random.new(77)
	local function draw(count: number, longest: number, angle: number, spread: number, ink: (number) -> Color3)
		for _ = 1, count do
			-- They come in handfuls that share a direction, as from one thing dragged past.
			local x, y = random:NextNumber(0, size), random:NextNumber(0, size)
			local way = angle + random:NextNumber(-spread, spread)
			for _ = 1, random:NextInteger(1, 5) do
				local turn = way + random:NextNumber(-0.05, 0.05)
				local long = random:NextNumber(0.1, 1) ^ 2 * longest
				local from = Vector2.new(x + random:NextNumber(-22, 22), y + random:NextNumber(-22, 22))
				local on = Vector2.new(math.cos(turn), math.sin(turn)) * long
				local colour = ink(random:NextNumber(0.25, 1))
				for shiftX = -size, size, size do
					for shiftY = -size, size, size do
						local a = from + Vector2.new(shiftX, shiftY)
						local z = a + on
						if math.max(a.X, z.X) > 0 and math.min(a.X, z.X) < size and math.max(a.Y, z.Y) > 0 and math.min(a.Y, z.Y) < size then
							image:DrawLine(a, z, colour)
						end
					end
				end
			end
		end
	end
	draw(90, 420, 0, 0.35, function(k: number): Color3
		return Color3.new(k, 0, 0)
	end)
	draw(90, 420, math.pi / 2, 0.35, function(k: number): Color3
		return Color3.new(0, k, 0)
	end)
	draw(160, 90, 0, math.pi, function(k: number): Color3
		return Color3.new(0, 0, k)
	end)
	scratchSheet = image.ContentId
	return scratchSheet
end

-- Scratches, white on black, one `way` of the shared sheet (r across, g down, b short and
-- every way). `amount` from 0 to 1 is how much of the surface has them.
local function Scratches(s: Sheet, seed: number, amount: number, way: string): string
	local lines = Channel(s, Paint.Source(s, ScratchSheet()), way)
	return Paint.Mul(s, lines, Paint.Levels(s, Paint.Noise(s, 5, 4, seed, 0.6), 0.68 - amount * 0.4, 0.78 - amount * 0.4))
end

local RECIPES: { [string]: Recipe } = {}

-- White ceramic tiles: 2048 pixels on 16 metres.
RECIPES.Hull = {
	Span = 16,
	Size = 2048,
	Chip = 0.35,
	Grime = 0.8,
	Bare = Vector3.new(0.09, 0.085, 0.08),
	Paint = function(s: Sheet): Painted
		local layout = Paint.Source(s, Tiles("HullTiles", 2048, 16, 16, 3, 2, 7))
		local seam = Paint.Pick(s, "0.r 0.r 0.r one", layout)
		local tone = Paint.Pick(s, "0.g 0.g 0.g one", layout)
		local kind = Paint.Pick(s, "0.b 0.b 0.b one", layout)
		local soft = Paint.Blur(s, seam, 2)
		local near = Paint.Levels(s, Paint.Blur(s, seam, 12), 0, 0.09)
		local broad = Paint.Noise(s, 5, 6, 11, 0.55)
		local fine = Paint.Noise(s, 90, 4, 12)
		local grain = Paint.Noise(s, 420, 2, 13)

		-- Rust sits in some seams, breaks up at its edge and runs from there.
		local places = Paint.Levels(s, Paint.Noise(s, 6, 4, 14, 0.6), 0.53, 0.66)
		local bitten = Paint.Levels(s, Paint.Mul(s, near, Paint.Levels(s, Paint.Noise(s, 75, 5, 15, 0.7), 0.34, 0.72)), 0.28, 0.6)
		local rust = Paint.Mul(s, bitten, places)
		-- A few whole tiles are gone.
		local lost = Paint.Levels(s, kind, 0.984, 0.986)
		lost = Paint.Mul(s, lost, Paint.Not(s, seam))
		local threads = Paint.Noise(s, 110, 4, 16, 0.6, Paint.Stretched(s, 9))
		local drip = Paint.Mul(
			s,
			Paint.Run(s, Paint.Max(s, rust, Paint.Mul(s, seam, Paint.Levels(s, broad, 0.45, 0.75, 0, 0.7))), 70),
			Paint.Levels(s, threads, 0.42, 0.7)
		)

		local colour = Paint.Ramp(s, tone, "0:cdc9c0ff 0.35:d8d4cbff 0.8:dedbd3ff 1:e4e1daff")
		colour = Paint.Mix(s, colour, Paint.Solid(s, 150, 148, 146), Paint.Mul(s, Paint.Levels(s, kind, 0.93, 0.94), Paint.Levels(s, kind, 0.984, 0.98)), 0.4)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 146, 134, 116), Paint.Levels(s, broad, 0.45, 0.85), 0.4)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 98, 86, 72), Paint.Mul(s, near, Paint.Levels(s, fine, 0.3, 0.7)), 0.55)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 84, 52, 38), drip, 0.7)
		local rusty = Paint.Ramp(s, fine, "0:1d0d09ff 0.4:3f1a11ff 0.7:5a2818ff 1:74402aff")
		colour = Paint.Mix(s, colour, rusty, rust, 0.95)
		colour = Paint.Mix(s, colour, Paint.Ramp(s, fine, "0:1a1714ff 1:4a403aff"), lost, 0.95)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 44, 38, 33), Paint.Mul(s, Paint.Levels(s, soft, 0.15, 0.7), Paint.Levels(s, fine, 0.3, 0.6, 0.45, 1)), 0.9)

		-- Tiles do not sit level: each stands a little proud or low.
		local height = Paint.Levels(s, soft, 0, 0.8, 0.72, 0)
		height = Paint.Math(s, "add", height, Paint.Mul(s, tone, Paint.Not(s, soft), 0.12))
		height = Paint.Math(s, "add", height, Paint.Mul(s, fine, 0.05))
		height = Paint.Math(s, "add", height, Paint.Mul(s, grain, 0.02))
		height = Paint.Math(s, "subtract", height, Paint.Mul(s, lost, 0.4))
		height = Paint.Math(s, "subtract", height, Paint.Mul(s, rust, fine, 0.2))

		local rough = Paint.Levels(s, tone, 0, 1, 0.42, 0.62)
		rough = Paint.Math(s, "add", rough, Paint.Levels(s, broad, 0.35, 0.75, -0.06, 0.16))
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.88), Paint.Max(s, rust, lost, Paint.Mul(s, drip, 0.7)))
		return {
			Colour = colour,
			Height = height,
			Depth = 3.5,
			Roughness = rough,
			Metalness = Paint.Mul(s, lost, 0.35),
			Open = Paint.Levels(s, Paint.Blur(s, seam, 9), 0, 0.5, 1, 0.45),
		}
	end,
}


-- Metal under paint: `new` is a colour ramp of the paint by a slow noise, `loss` how much
-- of it has gone. 1024 pixels on 2 metres.
local function PaintedMetal(new: string, loss: number, seed: number, gloss: number, rusty: number): (s: Sheet) -> Painted
	return function(s: Sheet): Painted
		local broad = Paint.Noise(s, 3, 6, seed, 0.55)
		local fine = Paint.Noise(s, 70, 4, seed + 1, 0.6)
		local grain = Paint.Noise(s, 300, 2, seed + 2)
		-- Chips are few, broad and in clusters: many small dark ones on bright paint look like
		-- camouflage from a few metres.
		local field = Paint.Math(
			s,
			"add",
			Paint.Mul(s, Paint.Noise(s, 13, 6, seed + 3, 0.55), 0.6),
			Paint.Mul(s, Paint.Noise(s, 4, 3, seed + 4), 0.4)
		)
		local edge = 0.67 - loss * 0.2
		local chip = Paint.Levels(s, field, edge, edge + 0.012)
		local lip = Paint.Levels(s, field, edge - 0.008, edge)
		local scratch = Paint.Max(s, Scratches(s, seed + 5, loss * 1.6, "g"), Scratches(s, seed + 7, loss * 1.8, "b"))
		local gone = Paint.Max(s, chip, Paint.Mul(s, scratch, 0.75))
		local run = Paint.Mul(
			s,
			Paint.Run(s, chip, 60),
			Paint.Levels(s, Paint.Noise(s, 90, 4, seed + 9, 0.6, Paint.Stretched(s, 8)), 0.4, 0.72)
		)

		local colour = Paint.Ramp(s, broad, new, "smooth")
		colour = Paint.Mix(s, colour, Paint.Solid(s, 60, 50, 40), Paint.Levels(s, fine, 0.45, 0.95), 0.2)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 84, 62, 44), run, 0.06 + rusty * 0.4)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 34, 30, 28), Paint.Math(s, "subtract", lip, chip), 0.12)
		local under = Paint.Ramp(s, fine, "0:5a5753ff 0.5:7c7975ff 1:98958fff")
		local rust = Paint.Mul(s, chip, Paint.Levels(s, Paint.Noise(s, 40, 5, seed + 11, 0.65), 0.66 - rusty * 0.2, 0.78 - rusty * 0.2))
		colour = Paint.Mix(s, colour, under, gone)
		colour = Paint.Mix(s, colour, Paint.Ramp(s, fine, "0:54301cff 0.5:7a4526ff 1:9c6238ff"), rust)

		local height = Paint.Levels(s, chip, 0, 1, 0.6, 0.2)
		height = Paint.Math(s, "add", height, Paint.Mul(s, lip, 0.05))
		height = Paint.Math(s, "subtract", height, Paint.Mul(s, scratch, 0.12))
		height = Paint.Math(s, "add", height, Paint.Mul(s, grain, 0.05))
		height = Paint.Math(s, "add", height, Paint.Mul(s, rust, fine, 0.25))
		height = Paint.Math(s, "add", height, Paint.Mul(s, broad, 0.25))

		local rough = Paint.Levels(s, broad, 0.3, 0.7, gloss - 0.07, gloss + 0.12)
		rough = Paint.Math(s, "add", rough, Paint.Levels(s, fine, 0.3, 0.8, -0.03, 0.12))
		rough = Paint.Mix(s, rough, Paint.Levels(s, fine, 0.2, 0.8, 0.28, 0.5), gone)
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.9), Paint.Max(s, rust, Paint.Mul(s, run, 0.5)))
		return {
			Colour = colour,
			Height = height,
			Depth = 3,
			Roughness = rough,
			Metalness = Paint.Mul(s, gone, Paint.Not(s, rust), 0.45),
		}
	end
end

local STEEL = Vector3.new(0.6, 0.585, 0.56)

-- Yellow safety paint on steel, for rails and lift points.
RECIPES.Yellow = {
	Roams = true,
	Span = 2,
	Size = 1024,
	Chip = 0.62,
	Grime = 0.55,
	Bare = STEEL,
	Paint = PaintedMetal("0.25:c98a12ff 0.5:dc9d17ff 0.8:e6ac28ff", 0.2, 101, 0.33, 0.3),
}
-- Orange-yellow of the big outside panels, faded by the sun.
RECIPES.Orange = {
	Roams = true,
	Span = 4,
	Size = 1024,
	Chip = 0.5,
	Grime = 0.7,
	Bare = STEEL,
	Paint = PaintedMetal("0.25:ad5e14ff 0.5:c16f1aff 0.8:cb7f30ff", 0.2, 131, 0.5, 0.5),
}
-- Sage green enamel of lockers and door posts.
RECIPES.Sage = {
	Roams = true,
	Span = 2,
	Size = 1024,
	Chip = 0.45,
	Grime = 0.5,
	Bare = STEEL,
	Paint = PaintedMetal("0.25:63796aff 0.5:718877ff 0.8:7d9482ff", 0.08, 161, 0.3, 0.25),
}
-- Off-white enamel of inside panels.
RECIPES.White = {
	Roams = true,
	Span = 2,
	Size = 1024,
	Chip = 0.42,
	Grime = 0.5,
	Bare = STEEL,
	Paint = PaintedMetal("0.25:b3ada0ff 0.5:c4bfb3ff 0.8:cfcac0ff", 0.05, 191, 0.31, 0.2),
}
-- Red enamel of valves, handles and warning stripes.
RECIPES.Red = {
	Roams = true,
	Span = 2,
	Size = 1024,
	Chip = 0.55,
	Grime = 0.5,
	Bare = STEEL,
	Paint = PaintedMetal("0.25:7f1a12ff 0.5:96241aff 0.8:a6352aff", 0.16, 221, 0.27, 0.15),
}
-- Black paint and hard plastic of boxes, bezels and frames.
RECIPES.Black = {
	Roams = true,
	Span = 2,
	Size = 1024,
	Chip = 0.45,
	Grime = 0.45,
	Bare = STEEL,
	Paint = PaintedMetal("0.25:1b1b1cff 0.5:232324ff 0.8:2c2b2aff", 0.03, 251, 0.6, 0.15),
}

-- Bare structural metal, dark with oil and age.
RECIPES.Metal = {
	Roams = true,
	Span = 3,
	Size = 1024,
	Chip = 0.4,
	Grime = 0.6,
	Bare = Vector3.new(0.52, 0.505, 0.485),
	Paint = function(s: Sheet): Painted
		local broad = Paint.Noise(s, 4, 7, 301, 0.58)
		local fine = Paint.Noise(s, 60, 5, 302, 0.62)
		local brushed = Paint.Noise(s, 200, 3, 303, 0.6, Paint.Stretched(s, 14, true))
		local scratch = Paint.Max(s, Scratches(s, 304, 0.45, "r"), Scratches(s, 306, 0.6, "b"))
		-- Old oil, and places where hands and boots have rubbed it away.
		local oil = Paint.Levels(s, Paint.Noise(s, 7, 6, 308, 0.6), 0.5, 0.62)
		local rust = Paint.Mul(s, Paint.Levels(s, broad, 0.58, 0.72), Paint.Levels(s, fine, 0.42, 0.66))
		local colour = Paint.Ramp(s, broad, "0.2:54524fff 0.5:686662ff 0.8:7d7a75ff", "smooth")
		colour = Paint.Blend(s, colour, Paint.Levels(s, brushed, 0.25, 0.75, 0.38, 0.62), "overlay", 0.5)
		colour = Paint.Mix(s, colour, Paint.Ramp(s, fine, "0:2b1a12ff 0.5:4b2c1bff 1:6b4227ff"), rust, 0.7)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 150, 148, 145), scratch, 0.6)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 34, 31, 29), oil, 0.5)
		local height = Paint.Levels(s, fine, 0, 1, 0.4, 0.55)
		height = Paint.Math(s, "add", height, Paint.Mul(s, brushed, 0.03))
		height = Paint.Math(s, "subtract", height, Paint.Mul(s, scratch, 0.2))
		local rough = Paint.Levels(s, broad, 0.3, 0.7, 0.34, 0.6)
		rough = Paint.Math(s, "add", rough, Paint.Levels(s, brushed, 0.2, 0.8, -0.05, 0.1))
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.28), oil, 0.45)
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.85), rust, 0.8)
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.3), scratch, 0.6)
		return {
			Colour = colour,
			Height = height,
			Depth = 2.4,
			Roughness = rough,
			Metalness = Paint.Levels(s, rust, 0, 1, 0.4, 0.1),
		}
	end,
}

-- Aluminium with a brushed grain along U.
RECIPES.Aluminium = {
	Roams = true,
	Span = 1.5,
	Size = 1024,
	Chip = 0.3,
	Grime = 0.35,
	Bare = Vector3.new(0.75, 0.74, 0.72),
	Paint = function(s: Sheet): Painted
		local broad = Paint.Noise(s, 4, 6, 331, 0.55)
		local brushed = Paint.Noise(s, 260, 4, 332, 0.7, Paint.Stretched(s, 40, true))
		local scratch = Scratches(s, 334, 0.4, "r")
		local smear = Paint.Levels(s, Paint.Noise(s, 9, 5, 336, 0.6), 0.45, 0.7)
		local colour = Paint.Ramp(s, brushed, "0.25:858482ff 0.5:969593ff 0.75:a8a7a4ff")
		colour = Paint.Mix(s, colour, Paint.Solid(s, 128, 123, 114), smear, 0.2)
		local height = Paint.Levels(s, brushed, 0.2, 0.8, 0.4, 0.5)
		height = Paint.Math(s, "subtract", height, Paint.Mul(s, scratch, 0.15))
		local rough = Paint.Levels(s, brushed, 0.25, 0.75, 0.3, 0.42)
		rough = Paint.Math(s, "add", rough, Paint.Levels(s, broad, 0.35, 0.7, -0.03, 0.06))
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.5), smear, 0.4)
		return { Colour = colour, Height = height, Depth = 1.6, Roughness = rough, Metalness = Paint.Levels(s, smear, 0, 1, 0.5, 0.4) }
	end,
}

-- Copper of cooling lines, going brown and green.
RECIPES.Copper = {
	Roams = true,
	Span = 1,
	Size = 512,
	Chip = 0.2,
	Grime = 0.4,
	Bare = Vector3.new(0.8, 0.42, 0.26),
	Paint = function(s: Sheet): Painted
		local broad = Paint.Noise(s, 5, 6, 351, 0.6)
		local fine = Paint.Noise(s, 50, 4, 352, 0.6)
		local colour = Paint.Ramp(s, broad, "0.2:7c452bff 0.5:a8623eff 0.8:c67f55ff", "smooth")
		colour = Paint.Mix(s, colour, Paint.Solid(s, 66, 96, 82), Paint.Levels(s, fine, 0.66, 0.78), 0.5)
		return {
			Colour = colour,
			Height = Paint.Levels(s, fine, 0, 1, 0.4, 0.5),
			Depth = 1.5,
			Roughness = Paint.Levels(s, broad, 0.3, 0.75, 0.42, 0.28),
			Metalness = Paint.Grey(s, 0.5),
		}
	end,
}

RECIPES.Rubber = {
	Roams = true,
	Span = 1,
	Size = 512,
	Chip = 0.15,
	Grime = 0.6,
	Bare = Vector3.new(0.09, 0.088, 0.085),
	Paint = function(s: Sheet): Painted
		local broad = Paint.Noise(s, 5, 6, 361, 0.6)
		local grain = Paint.Noise(s, 140, 3, 362, 0.6)
		local dust = Paint.Mul(s, Paint.Levels(s, broad, 0.45, 0.75), Paint.Levels(s, grain, 0.35, 0.7))
		return {
			Colour = Paint.Mix(s, Paint.Solid(s, 27, 26, 26), Paint.Solid(s, 92, 86, 78), dust, 0.45),
			Height = Paint.Levels(s, grain, 0, 1, 0.3, 0.6),
			Depth = 2,
			Roughness = Paint.Levels(s, dust, 0, 1, 0.78, 0.95),
			Metalness = Paint.Grey(s, 0),
		}
	end,
}

-- Ribs across U, 5 cm from one to the next: for hoses and bellows.
RECIPES.Hose = {
	Span = 0.4,
	Size = 512,
	Chip = 0.1,
	Grime = 0.5,
	Bare = Vector3.new(0.12, 0.12, 0.12),
	Paint = function(s: Sheet): Painted
		local ribs = Paint.Bands(s, 8, 0, "sine")
		local round = Paint.Levels(s, ribs, 0, 1, 0, 1, 1.8)
		local grain = Paint.Noise(s, 60, 4, 372, 0.6)
		local dust = Paint.Mul(s, Paint.Not(s, round), Paint.Levels(s, Paint.Noise(s, 6, 5, 371, 0.6), 0.3, 0.7))
		return {
			Colour = Paint.Mix(s, Paint.Solid(s, 34, 34, 35), Paint.Solid(s, 98, 90, 80), dust, 0.5),
			Height = Paint.Math(s, "add", Paint.Mul(s, round, 0.9), Paint.Mul(s, grain, 0.04)),
			Depth = 22,
			Roughness = Paint.Levels(s, Paint.Math(s, "add", dust, Paint.Mul(s, grain, 0.4)), 0, 1, 0.62, 0.9),
			Metalness = Paint.Grey(s, 0),
			Open = Paint.Levels(s, round, 0, 0.7, 0.35, 1),
		}
	end,
}

-- Gold foil in hard creases, for tanks. `ramp` is its colour from dull to bright, `crease` how dark the folds are.
local function Crinkled(ramp: string, fold: { number }, crease: number, metal: number, wide: number?): Recipe
	return {
		Span = 4,
		Size = 1024,
		Chip = 0,
		Grime = 0.25,
		Paint = function(s: Sheet): Painted
			local shake = Paint.Shake(s, 9, 4, 385)
			-- Cones of cells make flat faces with sharp folds between them.
			local large = Paint.Warp(s, Paint.Cells(s, 7, "f1", 381), shake, 60)
			local middle = Paint.Warp(s, Paint.Cells(s, 17, "f1", 382), shake, 40)
			local small = Paint.Warp(s, Paint.Cells(s, 41, "f2_f1", 383), shake, 24)
			local height = Paint.Math(s, "add", Paint.Mul(s, large, 0.5), Paint.Mul(s, middle, 0.3))
			height = Paint.Math(s, "add", height, Paint.Mul(s, small, 0.08))
			local line = Paint.Levels(s, small, 0.12, 0)
			local broad = Paint.Noise(s, 4, 5, 384)
			local colour = Paint.Ramp(s, broad, ramp, "smooth")
			colour = Paint.Mix(s, colour, Paint.Solid(s, fold[1], fold[2], fold[3]), line, crease)
			return {
				Colour = colour,
				Height = height,
				Depth = 60,
				Roughness = Paint.Math(s, "add", Paint.Levels(s, broad, 0.3, 0.7, 0.16, 0.3), Paint.Mul(s, line, 0.2)),
				Metalness = Paint.Grey(s, metal),
				Open = Paint.Levels(s, large, 0, 0.4, 0.6, 1),
				Wide = wide,
			}
		end,
	}
end

-- For rooms: half scatters, so lamps show it.
RECIPES.Foil = Crinkled("0.2:c98a35ff 0.5:e0a94eff 0.8:efc276ff", { 120, 74, 28 }, 0.4, 0.65)

-- The same in sunlight. The sun does give a highlight, and half a metal would be olive there:
-- what gold mirrors is taken out of what it scatters, which leaves green.
RECIPES.FoilSun = Crinkled("0.2:cb8429ff 0.5:e39f42ff 0.8:f4b95eff", { 84, 42, 10 }, 0.7, 0.97, 0.25)

-- Cells of 0.25 m with silver lines, blue-black.
RECIPES.Solar = {
	Span = 2,
	Size = 1024,
	Chip = 0,
	Grime = 0.35,
	Paint = function(s: Sheet): Painted
		local layout = Repeated(
			s,
			Stamp("SolarCell", 128, function(x: number, y: number): (number, number, number)
				local side = math.min(x, 1 - x, y, 1 - y)
				local corner = math.min(x, 1 - x) + math.min(y, 1 - y)
				local gap = if side < 0.018 or corner < 0.11 then 1 else 0
				local bus = if math.abs(x - 0.33) < 0.012 or math.abs(x - 0.67) < 0.012 then 1 else 0
				local finger = if (y * 32) % 1 < 0.22 then 1 else 0
				return gap, bus, finger
			end),
			8
		)
		local gap, bus, finger = Channel(s, layout, "r"), Channel(s, layout, "g"), Channel(s, layout, "b")
		local tone = Paint.Cells(s, 8, "cell", 391, 0)
		local dust = Paint.Levels(s, Paint.Noise(s, 5, 6, 392, 0.6), 0.45, 0.8)
		local crystal = Paint.Cells(s, 44, "cell", 393)
		local colour = Paint.Ramp(s, tone, "0:0a0c13ff 0.5:0c1019ff 1:111623ff")
		colour = Paint.Blend(s, colour, Paint.Levels(s, crystal, 0, 1, 0.35, 0.65), "overlay", 0.5)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 74, 80, 96), finger, 0.14)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 150, 152, 156), bus, 0.85)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 92, 90, 86), gap, 0.9)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 110, 102, 92), dust, 0.12)
		return {
			Colour = colour,
			Height = Paint.Levels(s, Paint.Max(s, gap, bus), 0, 1, 0.5, 0.35),
			Depth = 1.2,
			Roughness = Paint.Math(s, "add", Paint.Levels(s, dust, 0, 1, 0.12, 0.34), Paint.Mul(s, Paint.Max(s, gap, bus), 0.25)),
			Metalness = Paint.Mul(s, bus, 0.5),
		}
	end,
}

-- White padding with diamond stitches 0.25 m apart.
RECIPES.Quilt = {
	Span = 2,
	Size = 1024,
	Chip = 0,
	Grime = 0.7,
	Paint = function(s: Sheet): Painted
		local diagonal = 5 * math.sqrt(2)
		local one = Paint.Add(s, "wave", nil, { width = s.Size, height = s.Size, scale = diagonal, degrees = 45, profile = "triangle" })
		local two = Paint.Add(s, "wave", nil, { width = s.Size, height = s.Size, scale = diagonal, degrees = 135, profile = "triangle" })
		local valley = Paint.Math(s, "minimum", one, two)
		-- Round over the middle of each side, so the pads have no creases of their own.
		local function round(side: string): string
			local rest = Paint.Not(s, side)
			return Paint.Not(s, Paint.Mul(s, rest, rest))
		end
		local pillow = Paint.Mul(s, round(one), round(two))
		local thread = Paint.Mul(s, Paint.Levels(s, valley, 0.05, 0.02), Paint.Levels(s, Paint.Noise(s, 120, 2, 401), 0.4, 0.5))
		local wrinkle = Paint.Warp(s, Paint.Noise(s, 14, 4, 402, 0.55), Paint.Shake(s, 8, 3, 403), 50)
		local weave = Paint.Math(s, "maximum", Paint.Bands(s, 256, 0, "sine"), Paint.Bands(s, 256, 90, "sine"))
		local dirt = Paint.Levels(s, Paint.Noise(s, 5, 7, 405, 0.6), 0.42, 0.75)
		local colour = Paint.Ramp(s, wrinkle, "0.2:b3ada0ff 0.5:c5c0b4ff 0.8:d2cdc3ff")
		colour = Paint.Mix(s, colour, Paint.Solid(s, 120, 106, 86), dirt, 0.45)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 74, 68, 60), Paint.Levels(s, valley, 0.12, 0), 0.6)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 40, 38, 36), thread, 0.6)
		local height = Paint.Mul(s, pillow, 0.7)
		height = Paint.Math(s, "add", height, Paint.Mul(s, wrinkle, 0.22))
		height = Paint.Math(s, "add", height, Paint.Mul(s, weave, 0.003))
		return {
			Colour = colour,
			Height = height,
			Depth = 24,
			Roughness = Paint.Levels(s, dirt, 0, 1, 0.84, 0.95),
			Metalness = Paint.Grey(s, 0),
			Open = Paint.Levels(s, pillow, 0, 0.6, 0.5, 1),
		}
	end,
}

-- Cloth of suits, bags and straps.
RECIPES.Cloth = {
	Span = 1,
	Size = 1024,
	Chip = 0,
	Grime = 0.45,
	Paint = function(s: Sheet): Painted
		local weave = Paint.Math(
			s,
			"add",
			Paint.Mul(s, Paint.Bands(s, 256, 0, "sine"), Paint.Bands(s, 128, 90, "sine")),
			Paint.Mul(s, Paint.Bands(s, 256, 90, "sine"), Paint.Bands(s, 128, 0, "sine", 0.5), 0.8)
		)
		local wrinkle = Paint.Warp(s, Paint.Noise(s, 6, 4, 412, 0.5), Paint.Shake(s, 5, 3, 413), 90)
		local dirt = Paint.Levels(s, Paint.Noise(s, 6, 7, 415, 0.6), 0.45, 0.8)
		local colour = Paint.Ramp(s, wrinkle, "0.2:b9b3a6ff 0.5:c8c3b8ff 0.8:d3cfc6ff")
		colour = Paint.Blend(s, colour, Paint.Levels(s, weave, 0, 1, 0.35, 0.65), "overlay", 0.5)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 116, 102, 84), dirt, 0.4)
		return {
			Colour = colour,
			Height = Paint.Math(s, "add", Paint.Mul(s, wrinkle, 0.6), Paint.Mul(s, weave, 0.016)),
			Depth = 30,
			Roughness = Paint.Levels(s, dirt, 0, 1, 0.88, 0.97),
			Metalness = Paint.Grey(s, 0),
		}
	end,
}

-- Steel floor with raised bars, worn bright on top.
RECIPES.DiamondPlate = {
	Span = 1.2,
	Size = 1024,
	Chip = 0.5,
	Grime = 0.7,
	Bare = Vector3.new(0.56, 0.55, 0.53),
	Paint = function(s: Sheet): Painted
		local function bar(x: number, y: number, cx: number, cy: number, turn: number): number
			local dx, dy = (x - cx + 0.5) % 1 - 0.5, (y - cy + 0.5) % 1 - 0.5
			local a, b = (dx + dy * turn) * 0.7071, (dy - dx * turn) * 0.7071
			local far = math.sqrt(math.max(math.abs(a) - 0.14, 0) ^ 2 + (b * 1.3) ^ 2)
			return math.clamp((0.085 - far) / 0.05, 0, 1)
		end
		local lugs = Channel(
			s,
			Repeated(
				s,
				Stamp("DiamondLugs", 128, function(x: number, y: number): (number, number, number)
					local up = math.max(
						bar(x, y, 0.25, 0.25, 1),
						bar(x, y, 0.75, 0.75, 1),
						bar(x, y, 0.75, 0.25, -1),
						bar(x, y, 0.25, 0.75, -1)
					)
					return up, up, up
				end),
				12
			),
			"r"
		)
		local broad = Paint.Noise(s, 4, 7, 421, 0.6)
		local fine = Paint.Noise(s, 70, 4, 422, 0.6)
		local scratch = Scratches(s, 423, 0.7, "b")
		local dirt = Paint.Mul(s, Paint.Levels(s, lugs, 0.7, 0), Paint.Levels(s, broad, 0.35, 0.62))
		local shine = Paint.Mul(s, Paint.Levels(s, lugs, 0.6, 1), Paint.Levels(s, broad, 0.62, 0.42))
		local colour = Paint.Ramp(s, fine, "0:474441ff 0.5:565350ff 1:686461ff")
		colour = Paint.Mix(s, colour, Paint.Solid(s, 30, 26, 22), dirt, 0.8)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 148, 145, 140), Paint.Max(s, shine, scratch), 0.6)
		local rough = Paint.Levels(s, fine, 0.2, 0.8, 0.4, 0.55)
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.88), dirt)
		rough = Paint.Mix(s, rough, Paint.Grey(s, 0.27), shine, 0.8)
		return {
			Colour = colour,
			Height = Paint.Math(s, "add", Paint.Mul(s, lugs, 0.6), Paint.Mul(s, fine, 0.06)),
			Depth = 7,
			Roughness = rough,
			Metalness = Paint.Levels(s, dirt, 0, 1, 0.4, 0.1),
			Open = Paint.Levels(s, Paint.Blur(s, lugs, 5), 0, 0.5, 0.75, 1),
		}
	end,
}

-- Open floor grating: bearing bars every 5 cm, with holes to see through.
RECIPES.Grating = {
	Span = 0.8,
	Size = 512,
	Chip = 0.4,
	Grime = 0.5,
	Bare = Vector3.new(0.56, 0.55, 0.53),
	Cut = true,
	Paint = function(s: Sheet): Painted
		local layout = Repeated(
			s,
			Stamp("GratingCell", 64, function(x: number, y: number): (number, number, number)
				-- Two bearing bars and one cross bar in 10 cm.
				local bar = math.abs((x * 2) % 1 - 0.5)
				local cross = math.abs(y - 0.5)
				local solid = if bar < 0.13 or cross < 0.055 then 1 else 0
				local round = math.max(1 - bar / 0.13, (1 - cross / 0.055) * 0.6)
				return solid, math.sqrt(math.clamp(round, 0, 1)), 0
			end),
			8
		)
		local solid, round = Channel(s, layout, "r"), Channel(s, layout, "g")
		local broad = Paint.Noise(s, 4, 6, 431, 0.6)
		local colour = Paint.Ramp(s, broad, "0.2:55514eff 0.5:6e6a65ff 0.8:827d76ff", "smooth")
		return {
			Colour = Paint.Pick(s, "0.r 0.g 0.b 1.r", colour, solid),
			Height = Paint.Mul(s, round, 0.8),
			Depth = 5,
			Roughness = Paint.Levels(s, broad, 0.3, 0.7, 0.35, 0.65),
			Metalness = Paint.Grey(s, 0.4),
		}
	end,
}

-- Frost grown over dark metal, for the cryo bay.
RECIPES.Frost = {
	Roams = true,
	Span = 2,
	Size = 1024,
	Chip = 0,
	Grime = 0.1,
	Paint = function(s: Sheet): Painted
		local broad = Paint.Warp(s, Paint.Noise(s, 4, 6, 441, 0.55), Paint.Shake(s, 12, 4, 442), 40)
		local grain = Paint.Noise(s, 200, 2, 446, 0.6)
		local lumps = Paint.Noise(s, 46, 4, 444, 0.55)
		-- The grain eats into the rim of each patch, as crystals that grow outwards do.
		local growth = Paint.Math(s, "add", Paint.Mul(s, broad, 0.75), Paint.Mul(s, lumps, 0.2))
		growth = Paint.Math(s, "add", growth, Paint.Mul(s, grain, 0.16))
		local thick = Paint.Levels(s, growth, 0.46, 0.68)
		local ice = Paint.Math(s, "add", Paint.Mul(s, thick, 0.6), Paint.Mul(s, grain, lumps, 1.2))
		local metal = Paint.Ramp(s, broad, "0.2:2b3035ff 0.8:434a51ff")
		local white = Paint.Ramp(s, ice, "0.1:8fa4b4ff 0.5:b8c7d2ff 1:e4ecf2ff")
		local height = Paint.Math(s, "add", Paint.Mul(s, thick, 0.4), Paint.Mul(s, thick, lumps, 0.45))
		height = Paint.Math(s, "add", height, Paint.Mul(s, thick, grain, 0.14))
		return {
			Colour = Paint.Mix(s, metal, white, thick, 0.95),
			Height = height,
			Depth = 7,
			Roughness = Paint.Math(s, "add", Paint.Levels(s, thick, 0, 1, 0.24, 0.6), Paint.Levels(s, grain, 0.3, 0.7, -0.08, 0.1)),
			Metalness = Paint.Levels(s, thick, 0, 0.4, 0.4, 0),
		}
	end,
}

-- Metal that was torn or burnt: blue and brown from heat, soot over it.
RECIPES.Burnt = {
	Roams = true,
	Span = 2,
	Size = 1024,
	Chip = 0.7,
	Grime = 0.5,
	Bare = Vector3.new(0.5, 0.45, 0.4),
	Paint = function(s: Sheet): Painted
		local broad = Paint.Noise(s, 4, 6, 451, 0.6)
		local fine = Paint.Noise(s, 55, 5, 452, 0.65)
		local heat = Paint.Warp(s, Paint.Noise(s, 3, 3, 453), Paint.Shake(s, 9, 4, 454), 60)
		local colour = Paint.Ramp(s, heat, "0.25:5c5550ff 0.38:6c5d48ff 0.46:604a3dff 0.52:474049ff 0.58:464d56ff 0.7:4d4a48ff", "smooth")
		local soot = Paint.Levels(s, Paint.Math(s, "add", Paint.Mul(s, broad, 0.7), Paint.Mul(s, fine, 0.3)), 0.42, 0.62)
		local flake = Paint.Mul(s, Paint.Levels(s, fine, 0.56, 0.6), soot)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 24, 21, 19), soot, 0.88)
		colour = Paint.Mix(s, colour, Paint.Solid(s, 70, 40, 24), flake, 0.6)
		return {
			Colour = colour,
			Height = Paint.Math(s, "add", Paint.Mul(s, fine, 0.4), Paint.Mul(s, broad, 0.5)),
			Depth = 5,
			Roughness = Paint.Math(s, "add", Paint.Levels(s, soot, 0, 1, 0.36, 0.9), Paint.Levels(s, fine, 0.3, 0.7, -0.08, 0.08)),
			Metalness = Paint.Levels(s, soot, 0, 1, 0.45, 0.1),
		}
	end,
}

-- Yellow and black stripes, worn by boots.
RECIPES.Hazard = {
	Span = 1.2,
	Size = 1024,
	Chip = 0.55,
	Grime = 0.7,
	Bare = STEEL,
	Paint = function(s: Sheet): Painted
		local paint = PaintedMetal("0.25:cc8d12ff 0.5:dd9f18ff 0.8:e8ae2aff", 0.26, 471, 0.45, 0.2)(s)
		local stripes = Paint.Levels(
			s,
			Paint.Add(s, "wave", nil, { width = s.Size, height = s.Size, scale = 4 * math.sqrt(2), degrees = 45, profile = "triangle" }),
			0.49,
			0.51
		)
		local black = Paint.Mul(s, stripes, Paint.Not(s, paint.Metalness))
		paint.Colour = Paint.Mix(s, paint.Colour, Paint.Solid(s, 24, 23, 22), black, 0.93)
		return paint
	end,
}

return RECIPES
