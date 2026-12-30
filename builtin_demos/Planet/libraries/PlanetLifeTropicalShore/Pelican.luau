--!strict
-- A brown pelican with a pale head and neck. Up to nine glide behind one another along the shore, the head laid back on
-- the shoulders and the long bill on the neck.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local soft = require(script.Parent.Tone).Soft

local c = Color3.new

local Pelican: Kinds.Species = {
	Name = "Shore Pelican",
	Rig = "Bird",
	Way = "Wing",
	PerKm2 = 5,
	Count = { 5, 9 },
	Spread = 14,
	Roam = 170,
	Length = 0.8,
	Size = { 0.95, 1.12 },
	Speed = { 0.4, 0.8, 1.6 },
	Stride = { 0.3, 0.45, 0.7 },
	Lift = 0.05,
	Lie = 0.08,
	Shy = 0,
	Reach = 550,
	Shore = 2,
	Air = { Height = { 22, 32 }, Speed = 7.8, Beat = 1.7 },
	Coat = {
		Pattern = "Feathers",
		PatternSize = 0.055,
		PatternColour = c(0.26, 0.23, 0.20),
		Roughness = 0.85,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			local dark = c(0.030, 0.025, 0.022)
			if part == "Horn" then
				return c(0.36, 0.30, 0.22):Lerp(c(0.42, 0.12, 0.05), soft(-0.62, -0.69, p.Z))
			elseif part == "Pouch" then
				return c(0.10, 0.075, 0.055):Lerp(c(0.20, 0.10, 0.06), soft(-0.4, -0.5, p.Z))
			elseif part == "Eye" then
				return c(0.40, 0.36, 0.24)
			elseif part == "Leg" then
				return dark
			elseif part == "Wing" then
				-- Silver-brown coverts above, dark flight feathers, and a pale band along the middle from below.
				local flight = math.max(soft(0.03, 0.07, p.Z), soft(0.70, 0.80, math.abs(p.X)))
				local coverts = if out.Y > 0 then c(0.20, 0.17, 0.145) else c(0.075, 0.062, 0.052):Lerp(c(0.24, 0.21, 0.18), soft(0.05, 0.02, math.abs(p.Z)))
				return coverts:Lerp(dark, flight)
			elseif part == "Tail" then
				return c(0.10, 0.09, 0.08)
			end
			local back, belly = c(0.16, 0.135, 0.115), c(0.045, 0.036, 0.032)
			local colour = belly:Lerp(back, soft(-0.1, 0.5, out.Y))
			-- White neck with a chestnut nape, and a straw-yellow crown.
			local neck = soft(-0.16, -0.225, p.Z)
			local pale = c(0.62, 0.58, 0.48):Lerp(c(0.60, 0.45, 0.16), soft(0.47, 0.51, p.Y) * 0.8)
			pale = pale:Lerp(c(0.13, 0.045, 0.02), soft(0.1, 0.6, out.Z) * soft(0.47, 0.43, p.Y))
			return colour:Lerp(pale, neck)
		end,
		Marks = function(p: Vector3, _out: Vector3, part: string): number
			return if part == "Body" then soft(-0.24, -0.12, p.Z) * 0.6 elseif part == "Wing" or part == "Tail" then 0.6 else 0
		end,
	},
	Build = function(body: any)
		body.Spine({
			Rows = {
				{ -0.405, 0.462, 0.018, 0.018, 0.022 },
				{ -0.368, 0.476, 0.031, 0.034, 0.036 },
				{ -0.315, 0.482, 0.037, 0.038, 0.042 },
				{ -0.262, 0.454, 0.036, 0.040, 0.048 },
				{ -0.228, 0.398, 0.045, 0.050, 0.064 },
				{ -0.180, 0.340, 0.078, 0.078, 0.098 },
				{ -0.080, 0.310, 0.115, 0.095, 0.118 },
				{ 0.080, 0.300, 0.122, 0.092, 0.108 },
				{ 0.230, 0.298, 0.090, 0.066, 0.074 },
				{ 0.340, 0.296, 0.050, 0.036, 0.036 },
				{ 0.390, 0.294, 0.014, 0.012, 0.012 },
			},
			Head = 4,
			Neck = 7,
		})
		-- The bill is as long as the body is deep twice over, and the bare pouch hangs under it.
		body.Horn({ Rows = {
			{ 0, 0.470, -0.385, 0.0190, 0.020 },
			{ 0, 0.452, -0.470, 0.0200, 0.017 },
			{ 0, 0.430, -0.580, 0.0190, 0.013 },
			{ 0, 0.408, -0.690, 0.0150, 0.010 },
			{ 0, 0.396, -0.730, 0.0040, 0.005 },
		} })
		body.Horn({ Part = "Pouch", Skin = 3, Rows = {
			{ 0, 0.432, -0.335, 0.0190, 0.026 },
			{ 0, 0.414, -0.420, 0.0235, 0.046 },
			{ 0, 0.402, -0.530, 0.0190, 0.036 },
			{ 0, 0.400, -0.640, 0.0100, 0.013 },
			{ 0, 0.398, -0.700, 0.0040, 0.004 },
		} })
		body.Eyes({ At = Vector3.new(0.033, 0.486, -0.360), Radius = 0.0075 })
		body.Legs({
			Front = false,
			Knee = 3,
			Ankle = 4,
			Rows = {
				{ 0.265, 0.030, 0.040, 0.055, 0.055, 0.060 },
				{ 0.175, 0.045, 0.017, 0.022, 0.022, 0.060 },
				{ 0.105, 0.058, 0.0130, 0.014, 0.014, 0.060 },
				{ 0.026, 0.030, 0.0120, 0.012, 0.012, 0.060 },
				{ 0.010, -0.015, 0.0330, 0.007, 0.009, 0.062 },
				{ 0.000, -0.080, 0.0480, 0.003, 0.003, 0.064 },
			},
		})
		body.Tail({ Sway = 0.15, Rows = {
			{ 0.330, 0.300, 0.048, 0.020, 0.020 },
			{ 0.430, 0.298, 0.074, 0.009, 0.009 },
			{ 0.510, 0.294, 0.066, 0.003, 0.003 },
		} })
		body.Wings({
			Shoulder = Vector3.new(0.085, 0.360, -0.110),
			Elbow = { 0.370, 0.020 },
			Wrist = { 0.660, -0.110 },
			Tip = 1.10,
			Rows = {
				{ 0.0, -0.160, 0.120, 0.026 },
				{ 0.5, -0.115, 0.165, 0.028 },
				{ 1.0, -0.055, 0.190, 0.024 },
				{ 1.5, -0.125, 0.165, 0.019 },
				{ 2.0, -0.185, 0.115, 0.014 },
				{ 2.4, -0.150, 0.085, 0.010 },
				{ 2.8, -0.060, 0.080, 0.006 },
				{ 3.0, 0.025, 0.070, 0.002 },
			},
		})
	end,
}

return Pelican
