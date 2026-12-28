--!strict
-- Everything of paper in the passage, drawn once on one picture: the child's drawing that the
-- astronaut catches, its back, a plan of the ring, a duty list and some notes.
local Marks = require(script.Parent.Parent.DerelictKit.Marks)
local Forms = require(script.Parent.Forms)

type Cut = Forms.Cut

local SIDE = 1024
-- Pieces of the picture in pixels: left, top, width, height.
local PLACES: { [string]: { number } } = {
	Photo = { 0, 0, 576, 400 },
	PhotoBack = { 0, 404, 576, 400 },
	Plan = { 580, 0, 444, 600 },
	Roster = { 580, 604, 260, 416 },
	NoteA = { 0, 808, 280, 212 },
	NoteB = { 284, 808, 292, 212 },
	Tape = { 844, 604, 180, 60 },
	Tag = { 844, 668, 180, 110 },
	Blank = { 844, 782, 180, 238 },
}

local Papers = { Cuts = {} :: { [string]: Cut }, Wide = {} :: { [string]: number } }
for name, place in PLACES do
	Papers.Cuts[name] = { X = place[1] / SIDE, Y = place[2] / SIDE, W = place[3] / SIDE, H = place[4] / SIDE }
	Papers.Wide[name] = place[3] / place[4]
end

local INK = Color3.fromRGB(46, 44, 48)
local made: Material? = nil

-- The material that shows the picture; it is drawn on the first call.
function Papers.Material(): Material
	if made ~= nil then
		return made
	end
	local image = Instance.new("EditableImage")
	image.Name = "DerelictPapers"
	image.ColorSpace = "srgb"
	image.Parent = game:GetService("ReplicatedStorage")
	assert(image:Resize(SIDE, SIDE), "the papers' picture was refused")
	local dice = Random.new(61)

	-- Paper with a slow stain, darker to its edges, before anything is drawn on it.
	local pixels = buffer.create(SIDE * SIDE * 4)
	local tones: { [string]: { number } } = {
		Photo = { 238, 232, 214 }, PhotoBack = { 226, 218, 196 }, Plan = { 214, 204, 176 }, Roster = { 220, 212, 188 },
		NoteA = { 222, 206, 150 }, NoteB = { 212, 206, 190 }, Tape = { 196, 172, 128 }, Tag = { 228, 226, 216 }, Blank = { 224, 219, 204 },
	}
	for name, place in PLACES do
		local tone = tones[name]
		for y = 0, place[4] - 1, 2 do
			for x = 0, place[3] - 1, 2 do
				local edge = math.min(x, y, place[3] - 1 - x, place[4] - 1 - y)
				local stain = math.noise((x + place[1]) / 90, (y + place[2]) / 90, 3.7) * 0.09 + math.noise((x + place[1]) / 7, (y + place[2]) / 7, 1.3) * 0.045
				local shade = 1 + stain - 0.12 * math.exp(-edge / 9)
				local r, g, b = tone[1] * shade, tone[2] * shade * (1 - math.max(-stain, 0) * 0.3), tone[3] * shade * (1 - math.max(-stain, 0) * 0.8)
				local colour = bit32.bor(
					math.clamp(math.floor(r), 0, 255),
					bit32.lshift(math.clamp(math.floor(g), 0, 255), 8),
					bit32.lshift(math.clamp(math.floor(b), 0, 255), 16),
					0xFF000000
				)
				for dy = 0, 1 do
					for dx = 0, 1 do
						buffer.writeu32(pixels, ((place[2] + y + dy) * SIDE + place[1] + x + dx) * 4, colour)
					end
				end
			end
		end
	end
	assert(image:FromBuffer(pixels), "the papers' pixels were refused")

	-- A line of wax: specks along the way that miss the hollows of the paper.
	local function crayon(place: { number }, points: { Vector2 }, colour: Color3, wide: number)
		local corner = Vector2.new(place[1], place[2])
		for index = 1, #points - 1 do
			local a, b = points[index], points[index + 1]
			local steps = math.max(1, math.ceil((b - a).Magnitude / (wide * 0.3)))
			for step = 0, steps do
				local wobble = Vector2.new(dice:NextNumber(-1, 1), dice:NextNumber(-1, 1)) * wide * 0.24
				local at = corner + a:Lerp(b, step / steps) + wobble
				image:DrawCircle(at, wide * dice:NextNumber(0.24, 0.5), colour, dice:NextNumber(0.1, 0.6))
			end
		end
	end
	-- Fills with strokes to and fro, as a child does, a little over the edge.
	local function scribble(place: { number }, x0: number, y0: number, x1: number, y1: number, colour: Color3, wide: number)
		local line: { Vector2 } = {}
		local x, up = x0, false
		while x < x1 do
			local over = dice:NextNumber(-3, 5)
			table.insert(line, Vector2.new(x, if up then y0 - over else y1 + over))
			x += wide * dice:NextNumber(0.42, 0.72)
			up = not up
		end
		crayon(place, line, colour, wide)
	end
	local function ring(place: { number }, centre: Vector2, radius: number, colour: Color3, wide: number)
		local line: { Vector2 } = {}
		for step = 0, 18 do
			local angle = step / 17 * math.pi * 2
			local r = radius * (1 + 0.05 * math.sin(angle * 3 + centre.X))
			table.insert(line, centre + Vector2.new(math.cos(angle), math.sin(angle)) * r)
		end
		crayon(place, line, colour, wide)
	end
	local function write(place: { number }, x: number, y: number, text: string, height: number, colour: Color3, hand: number?)
		local strokes = Marks.Strokes(text, height)
		local shake = hand or 0
		for _, stroke in strokes do
			for index = 1, #stroke - 1 do
				local function at(point: Vector2): Vector2
					return Vector2.new(
						place[1] + x + point.X + dice:NextNumber(-shake, shake),
						place[2] + y - point.Y + dice:NextNumber(-shake, shake)
					)
				end
				local a, b = at(stroke[index]), at(stroke[index + 1])
				for thick = 0, math.max(math.floor(height / 9), 2) do
					image:DrawLine(a + Vector2.new(thick, 0), b + Vector2.new(thick, 0), colour, 0.15)
					image:DrawLine(a + Vector2.new(0, thick), b + Vector2.new(0, thick), colour, 0.15)
				end
			end
		end
	end

	-- A line with a width. The picture has no smaller copies of itself, so on a sheet across the
	-- corridor anything thinner than some four pixels is lost.
	local function rule(a: Vector2, b: Vector2, colour: Color3, wide: number)
		local side = Vector2.new(a.Y - b.Y, b.X - a.X)
		side = if side.Magnitude > 0 then side.Unit else Vector2.xAxis
		for step = 0, wide * 2 do
			local shift = side * (step / 2 - wide / 2)
			image:DrawLine(a + shift, b + shift, colour, 0.1)
		end
	end

	-- The drawing: grass, a sun in the corner, a house with smoke, and three people.
	local v = Vector2.new
	local photo = PLACES.Photo
	scribble(photo, 30, 308, 548, 366, Color3.fromRGB(74, 142, 62), 11)
	scribble(photo, 28, 30, 300, 58, Color3.fromRGB(116, 170, 212), 12)
	scribble(photo, 360, 34, 420, 62, Color3.fromRGB(116, 170, 212), 12)
	scribble(photo, 452, 44, 516, 104, Color3.fromRGB(244, 188, 36), 11)
	ring(photo, v(484, 74), 36, Color3.fromRGB(236, 148, 24), 8)
	for ray = 0, 8 do
		local angle = math.rad(70 + ray * 24)
		local out = v(math.cos(angle), math.sin(angle))
		crayon(photo, { v(484, 74) + out * 48, v(484, 74) + out * dice:NextNumber(70, 84) }, Color3.fromRGB(240, 164, 28), 8)
	end
	scribble(photo, 332, 196, 494, 318, Color3.fromRGB(206, 92, 60), 13)
	crayon(photo, { v(330, 194), v(496, 194), v(496, 320), v(330, 320), v(330, 194) }, Color3.fromRGB(96, 40, 30), 7)
	scribble(photo, 356, 144, 470, 190, Color3.fromRGB(70, 74, 130), 12)
	crayon(photo, { v(314, 198), v(412, 112), v(512, 198), v(314, 198) }, Color3.fromRGB(40, 40, 86), 8)
	scribble(photo, 392, 254, 428, 316, Color3.fromRGB(108, 66, 34), 9)
	for _, x in { 348, 446 } do
		scribble(photo, x, 220, x + 30, 246, Color3.fromRGB(248, 220, 96), 9)
		crayon(photo, { v(x, 218), v(x + 32, 218), v(x + 32, 248), v(x, 248), v(x, 218) }, INK, 5)
	end
	crayon(photo, { v(452, 146), v(452, 108), v(470, 108), v(470, 160) }, Color3.fromRGB(96, 40, 30), 7)
	crayon(photo, { v(462, 100), v(446, 90), v(458, 78), v(440, 66), v(424, 60) }, Color3.fromRGB(140, 140, 146), 6)
	local function person(x: number, foot: number, tall: number, coat: Color3, hair: Color3, skirt: boolean)
		local head = tall * 0.17
		local neck, hip = foot - tall + head * 2, foot - tall * 0.36
		scribble(photo, x - tall * 0.12, neck + 6, x + tall * 0.12, hip, coat, 9)
		if skirt then
			crayon(photo, { v(x, neck + 8), v(x - tall * 0.22, hip + 10), v(x + tall * 0.22, hip + 10), v(x, neck + 8) }, coat, 9)
		end
		crayon(photo, { v(x - tall * 0.08, hip), v(x - tall * 0.1, foot) }, INK, 7)
		crayon(photo, { v(x + tall * 0.08, hip), v(x + tall * 0.1, foot) }, INK, 7)
		scribble(photo, x - head * 0.7, neck - head * 1.7, x + head * 0.7, neck - head * 0.3, Color3.fromRGB(236, 190, 150), 8)
		ring(photo, v(x, neck - head), head, INK, 5)
		crayon(photo, { v(x - head, neck - head * 1.2), v(x - head * 0.4, neck - head * 2), v(x + head * 0.5, neck - head * 2), v(x + head, neck - head * 1.1) }, hair, 9)
		for _, side in { -0.36, 0.36 } do
			image:DrawCircle(v(photo[1] + x + head * side, photo[2] + neck - head * 1.1), 3, INK, 0)
		end
		crayon(photo, { v(x - head * 0.45, neck - head * 0.7), v(x, neck - head * 0.48), v(x + head * 0.45, neck - head * 0.7) }, Color3.fromRGB(190, 50, 50), 4)
	end
	person(94, 346, 176, Color3.fromRGB(196, 58, 50), Color3.fromRGB(84, 48, 26), true)
	person(182, 350, 106, Color3.fromRGB(236, 172, 44), Color3.fromRGB(150, 92, 36), false)
	person(268, 346, 190, Color3.fromRGB(58, 98, 160), Color3.fromRGB(40, 34, 32), false)
	crayon(photo, { v(120, 246), v(160, 294) }, INK, 6)
	crayon(photo, { v(206, 294), v(242, 238) }, INK, 6)
	-- Folded once, and carried for a long time.
	for _, line in { { v(288, 4), v(291, 396) }, { v(4, 214), v(290, 209) } } do
		for shift = 0, 2 do
			image:DrawLine(line[1] + v(shift, shift), line[2] + v(shift, shift), if shift == 1 then Color3.fromRGB(250, 246, 234) else Color3.fromRGB(160, 148, 124), 0.45)
		end
	end

	local back = PLACES.PhotoBack
	crayon(back, { v(288, 250), v(226, 176), v(232, 134), v(262, 128), v(288, 158), v(314, 128), v(346, 134), v(350, 176), v(288, 250) }, Color3.fromRGB(186, 40, 44), 8)
	write(back, 150, 330, "COME HOME SOON", 26, Color3.fromRGB(52, 62, 120), 2)

	-- The ring from above, with its spokes, its measures and a block of small print.
	local plan = PLACES.Plan
	local blue, red = Color3.fromRGB(48, 56, 78), Color3.fromRGB(168, 44, 36)
	write(plan, 26, 64, "KR-209", 46, blue)
	write(plan, 26, 100, "RING B  DECK 2", 22, blue)
	local middle = v(plan[1] + 210, plan[2] + 290)
	for _, one in { { 166, 5 }, { 134, 3 }, { 46, 4 } } do
		for step = 0, 71 do
			local a, b = step / 72 * math.pi * 2, (step + 1) / 72 * math.pi * 2
			rule(middle + v(math.cos(a), math.sin(a)) * one[1], middle + v(math.cos(b), math.sin(b)) * one[1], blue, one[2])
		end
	end
	for spoke = 0, 23 do
		local angle = spoke / 24 * math.pi * 2
		local out = v(math.cos(angle), math.sin(angle))
		rule(middle + out * 134, middle + out * 166, blue, 2)
		if spoke % 4 == 1 then
			rule(middle + out * 46, middle + out * 134, blue, 6)
		end
	end
	rule(middle + v(104, -124), middle + v(150, -196), red, 4)
	write(plan, 320, 84, "HERE", 30, red, 1.5)
	for row = 0, 6 do
		for word = 0, 1 do
			local x, y = plan[1] + 26 + word * 204, plan[2] + 484 + row * 14
			rule(v(x, y), v(x + dice:NextNumber(90, 176), y), blue, 4)
		end
	end

	local roster = PLACES.Roster
	write(roster, 34, 48, "DUTY LIST", 24, INK)
	for row = 0, 11 do
		local y = roster[2] + 72 + row * 27
		rule(v(roster[1] + 18, y), v(roster[1] + 242, y), INK, 2)
		if row < 11 and dice:NextNumber() < 0.8 then
			write(roster, 26, y - roster[2] + 22, ({ "OKORO", "LIND", "VARGA", "SATO", "BREN", "ILIC", "MOSS", "TARN", "OKORO", "LIND", "SATO" })[row + 1], 15, Color3.fromRGB(56, 60, 96), 1)
		end
	end
	for _, x in { 18, 118, 160, 202, 242 } do
		rule(v(roster[1] + x, roster[2] + 72), v(roster[1] + x, roster[2] + 369), INK, 2)
	end

	write(PLACES.NoteA, 24, 58, "FILTER 3", 34, Color3.fromRGB(40, 48, 90), 2)
	write(PLACES.NoteA, 24, 104, "STILL LEAKS", 23, Color3.fromRGB(40, 48, 90), 2)
	write(PLACES.NoteA, 24, 150, "- V.", 30, Color3.fromRGB(40, 48, 90), 2)
	local other = PLACES.NoteB
	ring(other, v(90, 92), 46, INK, 4)
	for row = 0, 5 do
		rule(v(other[1] + 156, other[2] + 48 + row * 18), v(other[1] + 156 + dice:NextNumber(60, 116), other[2] + 48 + row * 18), INK, 5)
	end
	write(PLACES.Tape, 22, 42, "M. OKORO", 20, INK, 1)
	write(PLACES.Tag, 16, 34, "HALCYON", 16, INK)
	for bar = 0, 34 do
		if dice:NextNumber() < 0.62 then
			image:DrawRectangle(v(PLACES.Tag[1] + 16 + bar * 4.2, PLACES.Tag[2] + 48), v(dice:NextInteger(1, 3), 40), INK, 0)
		end
	end

	-- Paper is matt and has no gloss at any angle.
	local shader = Instance.new("ShaderScript")
	shader.Name = "DerelictPaper"
	shader.Source = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	o.Roughness = 0.85;
	o.Metalness = 0.0;
	o.Specular = 0.3;
}
]]
	shader.Parent = game:GetService("ReplicatedStorage")
	local material = Instance.new("Material")
	material.Name = "DerelictPapers"
	material.ColorMap = image.ContentId
	material.Shader = shader.Name
	material.Parent = game:GetService("ReplicatedStorage")
	made = material
	return material
end

-- A sheet cut from the picture, as a part. `wide` in metres; the height follows.
function Papers.Sheet(name: string, wide: number, curl: number, back: string?): MeshPart
	local part = Forms.Sheet(name, wide, wide / Papers.Wide[name], curl, Papers.Cuts[name], Papers.Cuts[back or "Blank"])
	part.MaterialInstance = Papers.Material()
	return part
end

return Papers
