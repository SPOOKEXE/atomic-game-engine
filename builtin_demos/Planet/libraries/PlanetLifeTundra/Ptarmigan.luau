--!strict
-- Ptarmigan in their summer coat: round grouse, barred brown over a white belly, feathered white down to the toes, with
-- white wings that flash when a party goes up. The cock has a red comb over the eye.

local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c, soft = Color3.new, Fur.Soft

-- How much of the wing there is brown: the feathers over the shoulder and those by the back. On a wing that is folded they
-- hide all but a white edge along the flank.
local function covert(p: Vector3): number
	local x = math.abs(p.X)
	return math.max(soft(0.100, 0.085, x), soft(0.175, 0.150, x) * soft(0.004, 0.020, p.Z))
end

local Ptarmigan: Kinds.Species = {
	Name = "Tundra Ptarmigan",
	Rig = "Bird",
	Way = "Flock",
	PerKm2 = 60,
	Count = { 4, 9 },
	Spread = 6,
	Roam = 45,
	Length = 0.33,
	Size = { 1.3, 1.5 },
	Speed = { 0.35, 0.9, 2 },
	Stride = { 0.15, 0.26, 0.42 },
	Lift = 0.02,
	Feed = { 0.9, -0.15, 0.5 },
	Lie = 0.055,
	Stay = 60,
	Feeding = 0.5,
	Lying = 0.15,
	Shy = 9,
	Reach = 130,
	Slope = 32,
	Air = { Height = { 2, 5 }, Speed = 9, Beat = 6.5, Wedge = false, Neck = 0.5 },
	Variants = { { Share = 0.45 }, { Share = 0.55, Size = 0.94 } },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.0125,
		PatternColour = c(0.028, 0.020, 0.015),
		Roughness = 0.85,
		Marks = function(p: Vector3, out: Vector3, part: string): number
			if part == "Body" then
				return 0.9 * soft(-0.45, -0.05, out.Y + 0.25 * math.noise(p.X * 40, p.Y * 40, p.Z * 40))
			end
			return if part == "Wing" then 0.12 + 0.78 * covert(p) else 0
		end,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local white, black = c(0.64, 0.62, 0.57), c(0.018, 0.016, 0.016)
			if part == "Horn" then
				return black
			elseif part == "Comb" then
				return c(0.42, 0.035, 0.016)
			elseif part == "Eye" then
				return c(0.012, 0.009, 0.008)
			elseif part == "Leg" then
				return white
			elseif part == "Tail" then
				return black:Lerp(white, soft(0.222, 0.232, p.Z) * 0.8)
			end
			-- A cock is chestnut on neck and breast, a hen is straw all over.
			local brown = if variant == 1 then c(0.165, 0.084, 0.040) else c(0.27, 0.185, 0.095)
			if part == "Wing" then
				return white:Lerp(Fur.Worn(brown:Lerp(c(0.30, 0.23, 0.14), 0.3), p, 0.03, 0.4), covert(p))
			end
			local colour = Fur.Worn(brown, p, 0.03, 0.4)
			colour = colour:Lerp(c(0.30, 0.23, 0.14), soft(-0.02, 0.10, p.Z) * soft(0.2, 0.8, out.Y) * 0.5)
			local ragged = 0.3 * math.noise(p.X * 40, p.Y * 40, p.Z * 40)
			return colour:Lerp(white, soft(-0.25, -0.60, out.Y + ragged) * soft(-0.075, -0.045, p.Z))
		end,
	},
	Build = function(body: any, level: number, variant: number)
		body.Spine({
			Rows = {
				{ -0.146, 0.186, 0.009, 0.009, 0.009 },
				{ -0.135, 0.190, 0.019, 0.018, 0.019 },
				{ -0.112, 0.193, 0.025, 0.023, 0.025 },
				{ -0.090, 0.180, 0.028, 0.027, 0.033 },
				{ -0.068, 0.154, 0.041, 0.037, 0.048 },
				{ -0.028, 0.126, 0.059, 0.049, 0.062 },
				{ 0.032, 0.114, 0.065, 0.054, 0.062 },
				{ 0.092, 0.112, 0.053, 0.044, 0.048 },
				{ 0.142, 0.115, 0.030, 0.023, 0.026 },
				{ 0.168, 0.118, 0.008, 0.007, 0.007 },
			},
			Head = 4,
			Neck = 6,
		})
		body.Horn({ Rows = {
			{ 0, 0.188, -0.139, 0.0085, 0.0085 },
			{ 0, 0.184, -0.152, 0.0060, 0.0065 },
			{ 0, 0.178, -0.161, 0.0015, 0.0015 },
		} })
		body.Eyes({ At = Vector3.new(0.0215, 0.198, -0.121), Radius = 0.0045 })
		if variant == 1 and level < 3 then
			body.Ball({ At = Vector3.new(0.0170, 0.2095, -0.117), Radius = Vector3.new(0.0045, 0.0050, 0.0110), Pair = true, Skin = 3, Part = "Comb" })
		end
		body.Legs({
			Front = false,
			Knee = 3,
			Ankle = 4,
			Rows = {
				{ 0.098, 0.000, 0.022, 0.034, 0.032, 0.026 },
				{ 0.064, 0.008, 0.016, 0.020, 0.020, 0.030 },
				{ 0.040, 0.018, 0.0105, 0.0115, 0.0115, 0.030 },
				{ 0.012, 0.006, 0.0095, 0.0105, 0.0105, 0.030 },
				{ 0.000, -0.020, 0.016, 0.005, 0.005, 0.030 },
			},
		})
		body.Tail({ Sway = 0.15, Lift = 0, Rows = {
			{ 0.125, 0.116, 0.026, 0.013, 0.013 },
			{ 0.180, 0.112, 0.038, 0.006, 0.006 },
			{ 0.225, 0.106, 0.040, 0.004, 0.004 },
			{ 0.240, 0.104, 0.020, 0.002, 0.002 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.042, 0.136, -0.040),
			Elbow = { 0.105, 0.000 },
			Wrist = { 0.175, -0.040 },
			Tip = 0.310,
			Folded = 0.135,
			Rows = {
				{ 0.0, -0.062, 0.060, 0.010 },
				{ 0.5, -0.056, 0.078, 0.009 },
				{ 1.0, -0.046, 0.082, 0.008 },
				{ 1.5, -0.056, 0.076, 0.007 },
				{ 2.0, -0.066, 0.066, 0.005 },
				{ 2.4, -0.052, 0.058, 0.004 },
				{ 2.8, -0.020, 0.046, 0.002 },
				{ 3.0, 0.014, 0.034, 0.001 },
			},
		})
	end,
}

return Ptarmigan
