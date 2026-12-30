--!strict
-- A great pale owl of the old woods: a head as wide as its trunk with a flat round face, yellow eyes, and broad blunt wings.
-- It hunts by day in this shade: low between the trunks from one glade to the next, where it drops to the floor and listens.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Tones = require(script.Parent.Tones)

local c, soft, uneven = Color3.new, Tones.Soft, Tones.Uneven

local Owl: Kinds.Species = {
	Name = "Rainwood Owl",
	Rig = "Bird",
	-- What flies by itself in rings goes through the trunks, and a flock of one goes round them.
	Way = "Flock",
	PerKm2 = 110,
	Count = { 1, 1 },
	Spread = 1,
	Roam = 80,
	Length = 0.5,
	Size = { 1.1, 1.25 },
	Speed = { 0.3, 0.8, 1.6 },
	Stride = { 0.22, 0.34, 0.5 },
	Lift = 0.03,
	Feed = { 0.35, 0.1, 0.1 },
	Stay = 14,
	Feeding = 0.2,
	Lying = 0,
	Shy = 11,
	Reach = 130,
	Slope = 38,
	Air = { Height = { 3, 7 }, Speed = 6.5, Beat = 1.7, Wedge = false },
	Coat = {
		Pattern = "Stripes",
		PatternSize = 0.042,
		PatternColour = c(0.065, 0.052, 0.042),
		Roughness = 0.9,
		Shag = 0.5,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(-0.14, -0.06, p.Z) * 0.32 elseif part == "Wing" or part == "Tail" then 0.6 else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local grey, pale, dark = c(0.255, 0.225, 0.185), c(0.56, 0.51, 0.43), c(0.070, 0.056, 0.045)
			if part == "Eye" then
				return c(0.62, 0.40, 0.03)
			elseif part == "Horn" then
				return c(0.52, 0.42, 0.16)
			elseif part == "Leg" then
				return pale:Lerp(grey, 0.45 + uneven(p, 0.03) * 0.3):Lerp(dark, soft(0.012, 0.004, p.Y) * 0.7)
			elseif part == "Tail" then
				return grey
			elseif part == "Wing" then
				local colour = if out.Y < -0.1 then pale else grey:Lerp(pale, uneven(p, 0.07) * 0.5)
				-- A pale patch at the root of the hand.
				return colour:Lerp(pale, soft(0.07, 0.03, math.abs(math.abs(p.X) - 0.47)) * soft(0.0, -0.05, p.Z) * 0.7)
			end
			local colour = grey:Lerp(pale, math.max(soft(0.1, -0.7, out.Y) * 0.8, uneven(p, 0.05) * 0.35))
			if p.Z < -0.160 then
				-- The face: a pale disc with a dark rim, dark round the eyes, and two white bows back to back between them.
				local side, up = math.abs(p.X), p.Y - 0.313
				local eye = math.sqrt((side - 0.033) ^ 2 + up * up)
				local face = soft(-0.205, -0.216, p.Z)
				colour = colour:Lerp(pale, face * 0.8)
				colour = colour:Lerp(dark, soft(0.034, 0.016, eye) * 0.75 * face)
				colour = colour:Lerp(c(0.70, 0.67, 0.60), soft(0.014, 0.007, math.abs(side - 0.006 - 0.35 * math.abs(up))) * soft(0.060, 0.045, math.abs(up)) * soft(-0.226, -0.231, p.Z))
				colour = colour:Lerp(dark, soft(-0.219, -0.212, p.Z) * soft(-0.190, -0.200, p.Z) * 0.85)
			elseif out.Y < 0.1 and p.Z < -0.11 then
				colour = colour:Lerp(c(0.66, 0.63, 0.57), 0.6)
			end
			return colour
		end,
	},
	Build = function(body: any)
		body.Spine({ Head = 6, Neck = 8, Rows = {
			{ -0.2380, 0.3080, 0.0080, 0.0080, 0.0080 },
			{ -0.2370, 0.3080, 0.0320, 0.0300, 0.0320 },
			{ -0.2310, 0.3085, 0.0600, 0.0560, 0.0600 },
			{ -0.2180, 0.3095, 0.0840, 0.0770, 0.0810 },
			{ -0.1850, 0.3090, 0.0960, 0.0860, 0.0900 },
			{ -0.1400, 0.2980, 0.0900, 0.0820, 0.0900 },
			{ -0.0980, 0.2680, 0.0840, 0.0760, 0.0940 },
			{ -0.0400, 0.2300, 0.0960, 0.0780, 0.1020 },
			{ 0.0500, 0.1920, 0.0920, 0.0740, 0.0940 },
			{ 0.1400, 0.1700, 0.0680, 0.0540, 0.0660 },
			{ 0.2150, 0.1540, 0.0340, 0.0270, 0.0320 },
			{ 0.2500, 0.1480, 0.0100, 0.0080, 0.0080 },
		} })
		body.Horn({ Rows = {
			{ 0, 0.3060, -0.2330, 0.0070, 0.0080 },
			{ 0, 0.2980, -0.2480, 0.0065, 0.0085 },
			{ 0, 0.2830, -0.2500, 0.0016, 0.0030 },
		} })
		body.Eyes({ At = Vector3.new(0.0330, 0.3170, -0.2300), Radius = 0.0135 })
		body.Legs({ Front = false, Knee = 3, Ankle = 4, Rows = {
			{ 0.1450, 0.0060, 0.0340, 0.0520, 0.0500, 0.0380 },
			{ 0.0900, 0.0160, 0.0250, 0.0330, 0.0330, 0.0420 },
			{ 0.0580, 0.0260, 0.0150, 0.0180, 0.0180, 0.0430 },
			{ 0.0160, 0.0080, 0.0140, 0.0160, 0.0160, 0.0430 },
			{ 0.0000, -0.0240, 0.0240, 0.0090, 0.0090, 0.0430 },
		} })
		body.Tail({ Sway = 0.1, Lift = 0, Rows = {
			{ 0.1850, 0.1570, 0.0320, 0.0170, 0.0170 },
			{ 0.2700, 0.1480, 0.0520, 0.0080, 0.0080 },
			{ 0.3500, 0.1400, 0.0660, 0.0050, 0.0050 },
			{ 0.4100, 0.1340, 0.0600, 0.0030, 0.0030 },
			{ 0.4350, 0.1315, 0.0220, 0.0020, 0.0020 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.0600, 0.2440, -0.0600),
			Elbow = { 0.2300, 0.0000 },
			Wrist = { 0.4000, -0.0600 },
			Tip = 0.7000,
			Folded = 0.300,
			Rows = {
				{ 0.0, -0.1000, 0.1200, 0.0180 },
				{ 0.6, -0.0800, 0.1650, 0.0170 },
				{ 1.0, -0.0700, 0.1800, 0.0150 },
				{ 1.5, -0.0920, 0.1720, 0.0130 },
				{ 2.0, -0.1120, 0.1550, 0.0110 },
				{ 2.4, -0.1000, 0.1400, 0.0080 },
				{ 2.75, -0.0620, 0.1180, 0.0050 },
				{ 2.93, -0.0180, 0.0850, 0.0030 },
				{ 3.0, 0.0150, 0.0500, 0.0010 },
			},
		})
	end,
}

return Owl
