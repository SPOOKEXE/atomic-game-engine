--!strict
-- The picture on the wrist unit, drawn once with a small dot font. It holds two pages side by side:
-- the state of the suit, and the signal that comes up when the unit is tapped. The suit's shader
-- shows one of them (`page`).

local Screen = {}

local PAGE, HIGH = 320, 192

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
	for at = 0, wide * HIGH - 1 do
		buffer.writeu32(pixels, at * 4, 0xFF070503)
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

	Write("SUIT", 14, 12, 3, PALE)
	Write("OK", 270, 12, 3, PALE)
	Fill(14, 40, 292, 2, DIM)
	for row, line in { { "O2", "61%", 61 }, { "PWR", "38%", 38 } } :: { { any } } do
		local y = 24 + row * 32
		Write(line[1], 14, y, 3, DIM)
		Write(line[2], 80, y, 3, if line[3] < 50 then AMBER else PALE)
		Fill(150, y, 156, 20, DIM)
		Fill(152, y + 2, 152, 16, 0xFF070503)
		for piece = 0, line[3] // 5 - 1 do
			Fill(154 + piece * 7 + piece // 2, y + 4, 5, 12, if line[3] < 50 then AMBER else PALE)
		end
	end
	-- The heart's trace.
	local last = 152
	for x = 14, 305 do
		local beat = (x - 14) % 73
		local up = if beat > 30 and beat <= 34 then (beat - 30) * 8
			elseif beat > 34 and beat <= 41 then 32 - (beat - 34) * 6
			elseif beat > 41 and beat <= 46 then -10 + (beat - 41) * 2
			elseif beat > 54 and beat < 66 then 6 * math.sin((beat - 54) / 12 * math.pi)
			else 0
		local y = math.round(158 - up)
		Fill(x, math.min(y, last), 2, math.abs(y - last) + 2, PALE)
		last = y
	end

	Write("SIGNAL", PAGE + 14, 12, 3, AMBER)
	Write("1", PAGE + 288, 12, 3, AMBER)
	Fill(PAGE + 14, 40, 292, 2, DIM)
	for piece = 0, 40 do
		local high = 6 + 62 * math.exp(-((piece - 26) / 3.2) ^ 2) + 5 * (1 + math.sin(piece * 2.7) * math.cos(piece * 1.1))
		Fill(PAGE + 16 + piece * 7, 128 - math.round(high), 5, math.round(high), if math.abs(piece - 26) < 5 then AMBER else DIM)
	end
	Write("RANGE", PAGE + 14, 146, 3, DIM)
	Write("412 M", PAGE + 118, 140, 5, PALE)

	assert(image:FromBuffer(pixels), "the wrist screen's pixels were refused")
	return image.ContentId
end

return Screen
