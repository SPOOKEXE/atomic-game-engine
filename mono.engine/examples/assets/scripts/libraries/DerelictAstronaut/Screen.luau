--!strict
-- The picture on the wrist unit, drawn once with a small dot font. It holds two pages side by side:
-- the state of the suit, and the call that comes up when the unit is tapped. The suit's shader
-- shows one of them (`page`), and the heart's trace again on the chest pack. Under the pages is what
-- is printed on the housing.

local Screen = {}

local PAGE, HIGH = 640, 448

export type Print = { X: number, Wide: number }
-- The prints, all on one line: where each starts and how wide it is, in dots of the picture.
local LINE, TALL = 392, 48
Screen.Prints = {
	Plate = { X = 0, Wide = 440 },
	Aux = { X = 440, Wide = 112 },
	Down = { X = 552, Wide = 80 },
	Up = { X = 632, Wide = 80 },
	Ack = { X = 712, Wide = 112 },
	Tx = { X = 824, Wide = 80 },
	Power = { X = 904, Wide = 112 },
	Hear = { X = 1016, Wide = 80 },
	-- Two lamps, lit and dark.
	Lit = { X = 1104, Wide = 40 },
	Dark = { X = 1160, Wide = 40 },
}

-- The corners of a print as shares of the whole picture.
function Screen.Place(print: Print): (Vector2, Vector2)
	return Vector2.new(print.X / (PAGE * 2), LINE / HIGH), Vector2.new((print.X + print.Wide) / (PAGE * 2), (LINE + TALL) / HIGH)
end

-- Five dots wide, seven rows high, one number a row with the leftmost dot highest.
local FONT: { [string]: { number } } = {
	["0"] = { 14, 17, 19, 21, 25, 17, 14 },
	["1"] = { 4, 12, 4, 4, 4, 4, 14 },
	["2"] = { 14, 17, 1, 6, 8, 16, 31 },
	["3"] = { 30, 1, 1, 14, 1, 1, 30 },
	["4"] = { 2, 6, 10, 18, 31, 2, 2 },
	["5"] = { 31, 16, 30, 1, 1, 17, 14 },
	["6"] = { 6, 8, 16, 30, 17, 17, 14 },
	["7"] = { 31, 1, 2, 4, 8, 8, 8 },
	["8"] = { 14, 17, 17, 14, 17, 17, 14 },
	["9"] = { 14, 17, 17, 15, 1, 2, 12 },
	["A"] = { 14, 17, 17, 31, 17, 17, 17 },
	["B"] = { 30, 17, 17, 30, 17, 17, 30 },
	["C"] = { 14, 17, 16, 16, 16, 17, 14 },
	["D"] = { 30, 17, 17, 17, 17, 17, 30 },
	["E"] = { 31, 16, 16, 30, 16, 16, 31 },
	["G"] = { 14, 17, 16, 23, 17, 17, 15 },
	["H"] = { 17, 17, 17, 31, 17, 17, 17 },
	["I"] = { 14, 4, 4, 4, 4, 4, 14 },
	["K"] = { 17, 18, 20, 24, 20, 18, 17 },
	["L"] = { 16, 16, 16, 16, 16, 16, 31 },
	["M"] = { 17, 27, 21, 21, 17, 17, 17 },
	["N"] = { 17, 25, 21, 19, 17, 17, 17 },
	["O"] = { 14, 17, 17, 17, 17, 17, 14 },
	["P"] = { 30, 17, 17, 30, 16, 16, 16 },
	["R"] = { 30, 17, 17, 30, 20, 18, 17 },
	["S"] = { 15, 16, 16, 14, 1, 1, 30 },
	["T"] = { 31, 4, 4, 4, 4, 4, 4 },
	["U"] = { 17, 17, 17, 17, 17, 17, 14 },
	["W"] = { 17, 17, 17, 21, 21, 27, 17 },
	["F"] = { 31, 16, 16, 30, 16, 16, 16 },
	["V"] = { 17, 17, 17, 17, 17, 10, 4 },
	["X"] = { 17, 17, 10, 4, 10, 17, 17 },
	["^"] = { 0, 4, 10, 17, 4, 10, 17 },
	["_"] = { 17, 10, 4, 17, 10, 4, 0 }, -- the same, pointing down
	["Y"] = { 17, 17, 10, 4, 4, 4, 4 },
	[":"] = { 0, 12, 12, 0, 12, 12, 0 },
	["%"] = { 25, 26, 2, 4, 8, 11, 19 },
	["."] = { 0, 0, 0, 0, 0, 12, 12 },
}

-- Draws the picture and answers with its content id.
function Screen.Draw(): string
	local image = Instance.new("EditableImage")
	image.Name = "AstronautWristScreen"
	image.Parent = game:GetService("ReplicatedStorage")
	local wide = PAGE * 2
	assert(image:Resize(wide, HIGH), "the wrist screen's size was refused")
	local pixels = buffer.create(wide * HIGH * 4)
	for at = 0, wide - 1 do
		buffer.writeu32(pixels, at * 4, 0xFF070503)
	end
	for row = 1, HIGH - 1 do
		buffer.copy(pixels, row * wide * 4, pixels, 0, wide * 4)
	end
	local function Fill(x: number, y: number, w: number, h: number, colour: number)
		for row = math.max(y, 0), math.min(y + h, HIGH) - 1 do
			for column = math.max(x, 0), math.min(x + w, wide) - 1 do
				buffer.writeu32(pixels, (row * wide + column) * 4, colour)
			end
		end
	end
	local function Write(text: string, x: number, y: number, dot: number, colour: number)
		for number = 1, #text do
			local letter = FONT[text:sub(number, number)]
			if letter then
				for row, bits in letter do
					for column = 0, 4 do
						if bit32.btest(bits, bit32.lshift(1, 4 - column)) then
							Fill(x + ((number - 1) * 6 + column) * dot, y + (row - 1) * dot, dot, dot, colour)
						end
					end
				end
			end
		end
	end
	-- Written as 0xAABBGGRR.
	local PALE, DIM, AMBER = 0xFFD8E6A8, 0xFF5A6430, 0xFF2090F0

	Write("SUIT", 28, 24, 6, PALE)
	Write("OK", 540, 24, 6, PALE)
	Fill(28, 80, 584, 4, DIM)
	for row, line in { { "O2", "61%", 61 }, { "PWR", "38%", 38 } } :: { { any } } do
		local y = 48 + row * 64
		local colour = if line[3] < 50 then AMBER else PALE
		Write(line[1], 28, y, 6, DIM)
		Write(line[2], 160, y, 6, colour)
		Fill(300, y, 312, 40, DIM)
		Fill(304, y + 4, 304, 32, 0xFF070503)
		for piece = 0, line[3] // 5 - 1 do
			Fill(308 + piece * 15, y + 8, 11, 24, colour)
		end
	end
	-- The heart's trace.
	local last = 316
	for x = 28, 610 do
		local beat = (x / 2 - 14) % 73
		local up = if beat > 30 and beat <= 34 then (beat - 30) * 16
			elseif beat > 34 and beat <= 41 then 64 - (beat - 34) * 12
			elseif beat > 41 and beat <= 46 then -20 + (beat - 41) * 4
			elseif beat > 54 and beat < 66 then 12 * math.sin((beat - 54) / 12 * math.pi)
			else 0
		local y = math.round(316 - up)
		Fill(x, math.min(y, last), 4, math.abs(y - last) + 4, PALE)
		last = y
	end

	-- The call, as large as its longest line lets it be.
	Write("HALCYON CALLING", PAGE + 28, 36, 6, AMBER)
	Fill(PAGE + 28, 100, 584, 4, DIM)
	for row, line in { "THIS UNIT: MOTH 6", "CALLER: MOTH 6", "SIGNAL AGE 14 YEARS" } do
		Write(line, PAGE + 28, 60 + row * 76, 5, PALE)
	end

	local prints = Screen.Prints
	for text, print in
		{
			["EVA 6  UHF 243"] = prints.Plate,
			AUX = prints.Aux,
			["_"] = prints.Down,
			["^"] = prints.Up,
			ACK = prints.Ack,
			TX = prints.Tx,
			PWR = prints.Power,
			RX = prints.Hear,
		} :: { [string]: Print }
	do
		Write(text, print.X + (print.Wide - #text * 30 + 5) // 2, LINE + 7, 5, 0xFFFFFFFF)
	end
	Fill(prints.Lit.X - 8, LINE, prints.Lit.Wide + 16, TALL, 0xFFB0FFC8)
	Fill(prints.Dark.X - 8, LINE, prints.Dark.Wide + 16, TALL, 0xFF101C12)

	assert(image:FromBuffer(pixels), "the wrist screen's pixels were refused")
	return image.ContentId
end

return Screen
