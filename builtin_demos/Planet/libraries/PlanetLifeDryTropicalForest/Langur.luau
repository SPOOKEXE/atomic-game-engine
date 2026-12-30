--!strict
-- Grey langurs: long-limbed silver monkeys with black faces and hands, who walk on the ground with their tails arched
-- over their backs. A troop with one or two large males, mothers and young, larger than the real ones for the high grass.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)
local Fur = require(script.Parent.Parent.PlanetLife.Fur)
local Tones = require(script.Parent.Tones)

local c, soft, uneven, times, far = Color3.new, Tones.Soft, Tones.Uneven, Tones.Times, Tones.Far

local Langur: Kinds.Species = {
	Name = "Dry Forest Langur",
	Rig = "Legs",
	Way = "Herd",
	PerKm2 = 16,
	Count = { 7, 15 },
	Spread = 11,
	Roam = 80,
	Length = 0.72,
	Size = { 1.35, 1.55 },
	Speed = { 0.8, 2.2, 7 },
	Stride = { 0.62, 1.05, 2.1 },
	Lift = 0.05,
	-- It bends over what it picks up. Its hands do the rest, so the mouth need not reach the ground.
	Feed = { 0.34, 0.35, 0.30 },
	Stay = 55,
	Feeding = 0.45,
	Lying = 0,
	Shy = 9,
	Reach = 200,
	Slope = 32,
	Variants = { { Share = 0.2, Size = 1.1 }, { Share = 0.55, Size = 0.95 }, { Share = 0.25, Size = 0.55 } },
	Coat = {
		Roughness = 0.95,
		Shag = 1.6,
		Paint = function(p: Vector3, out: Vector3, part: string, variant: number): Color3
			local black = c(0.026, 0.021, 0.021)
			if part == "Eye" then
				return c(0.150, 0.070, 0.018)
			elseif part == "Ear" then
				return black
			end
			local grey = if variant == 3 then c(0.200, 0.165, 0.125) else c(0.240, 0.208, 0.168)
			local dull, pale = c(0.105, 0.088, 0.070), c(0.50, 0.45, 0.37)
			local colour = grey:Lerp(dull, uneven(p, 0.12) * 0.5)
			if part == "Lock" then
				colour = times(colour, 0.80 + 0.55 * uneven(p * 7, 0.3))
			end
			if part == "Leg" then
				-- Sooty from the wrists and the ankles on.
				colour = colour:Lerp(pale, soft(0, -0.7, out.X * math.sign(p.X)) * 0.4)
				return colour:Lerp(black, soft(0.135, 0.065, p.Y + 0.02 * math.noise(p.X * 40, p.Y * 30, p.Z * 40)))
			elseif part == "Tail" then
				return colour:Lerp(pale, soft(0.10, -0.04, p.Z) * 0.8)
			end
			colour = colour:Lerp(dull, soft(0.45, 1, out.Y) * soft(-0.16, -0.06, p.Z) * 0.55)
			colour = colour:Lerp(pale, soft(-0.2, -0.8, out.Y) * soft(-0.3, -0.2, p.Z) * 0.7)
			if p.Z < -0.165 and p.Y > 0.49 then
				-- The crown, the cheeks and the beard are white round a black face.
				colour = colour:Lerp(pale, soft(-0.18, -0.27, p.Z) * 0.85)
				if part ~= "Lock" and part ~= "Root" then
					local face = soft(0.056, 0.046, far(p, 0, 0.586, -0.354))
					colour = colour:Lerp(black, face)
				end
			end
			return colour
		end,
	},
	Build = function(body: any, level: number, variant: number)
		local young = variant == 3
		-- The young have large heads on thin bodies.
		local head, slim = if young then 1.16 else 1, if young then 0.88 elseif variant == 1 then 1.08 else 1
		local rows = {
			{ -0.364, 0.560, 0.012 * head, 0.010 * head, 0.010 * head },
			{ -0.358, 0.564, 0.029 * head, 0.026 * head, 0.025 * head },
			{ -0.339, 0.582, 0.040 * head, 0.042 * head, 0.041 * head },
			{ -0.310, 0.600, 0.053 * head, 0.052 * head, 0.057 * head },
			{ -0.270, 0.608, 0.056 * head, 0.056 * head, 0.058 * head },
			{ -0.222, 0.592, 0.045 * head, 0.047 * head, 0.053 * head },
			{ -0.175, 0.550, 0.042 * slim, 0.047 * slim, 0.052 * slim },
			{ -0.115, 0.500, 0.060 * slim, 0.062 * slim, 0.080 * slim },
			{ -0.025, 0.466, 0.074 * slim, 0.070 * slim, 0.094 * slim },
			{ 0.085, 0.456, 0.070 * slim, 0.066 * slim, 0.080 * slim },
			{ 0.190, 0.466, 0.066 * slim, 0.068 * slim, 0.066 * slim },
			{ 0.275, 0.464, 0.056 * slim, 0.062 * slim, 0.060 * slim },
			{ 0.322, 0.448, 0.020, 0.028, 0.030 },
		}
		body.Spine({ Rows = rows, Head = 6, Neck = 8, Pivot = { 0.49, -0.12 }, Sides = ({ 12, 8, 5 })[level] })
		-- An elbow points back and a knee forward, and hands and feet lie flat.
		body.Legs({ Front = true, Knee = 4, Ankle = 6, Rows = {
			{ 0.505, -0.105, 0.018, 0.038, 0.038, 0.040 },
			{ 0.425, -0.108, 0.025, 0.036, 0.038, 0.056 },
			{ 0.330, -0.098, 0.019, 0.022, 0.024, 0.064 },
			{ 0.258, -0.088, 0.016, 0.018, 0.019, 0.064 },
			{ 0.145, -0.116, 0.013, 0.014, 0.015, 0.062 },
			{ 0.045, -0.136, 0.0105, 0.011, 0.012, 0.060 },
			{ 0.017, -0.150, 0.0150, 0.011, 0.012, 0.060 },
			{ 0.000, -0.196, 0.0160, 0.005, 0.005, 0.060 },
		} })
		body.Legs({ Front = false, Knee = 4, Ankle = 6, Rows = {
			{ 0.500, 0.240, 0.022, 0.056, 0.050, 0.036 },
			{ 0.420, 0.212, 0.031, 0.056, 0.056, 0.050 },
			{ 0.330, 0.174, 0.025, 0.034, 0.037, 0.060 },
			{ 0.262, 0.152, 0.019, 0.022, 0.023, 0.062 },
			{ 0.150, 0.208, 0.015, 0.017, 0.019, 0.060 },
			{ 0.045, 0.254, 0.0115, 0.013, 0.015, 0.058 },
			{ 0.017, 0.232, 0.0155, 0.012, 0.013, 0.058 },
			{ 0.000, 0.156, 0.0165, 0.005, 0.005, 0.058 },
		} })
		body.Tail({ Sway = 0.25, Lift = 0, Rows = {
			{ 0.300, 0.470, 0.020, 0.020, 0.020 },
			{ 0.385, 0.560, 0.014, 0.014, 0.014 },
			{ 0.415, 0.710, 0.0125, 0.0125, 0.0125 },
			{ 0.350, 0.870, 0.0125, 0.0125, 0.0125 },
			{ 0.215, 0.950, 0.0130, 0.0130, 0.0130 },
			{ 0.070, 0.930, 0.0145, 0.0145, 0.0145 },
			{ -0.020, 0.850, 0.0170, 0.0170, 0.0170 },
			{ -0.045, 0.805, 0.004, 0.004, 0.004 },
		} })
		body.Ears({ Foot = Vector3.new(0.050 * head, 0.606, -0.285), Tip = Vector3.new(0.082 * head, 0.640, -0.275), Wide = 0.018 })
		body.Eyes({ At = Vector3.new(0.0200 * head, 0.605 + 0.030 * (head - 1), -0.3475), Radius = 0.0085 })
		-- The ruff that stands off round the face, and long hair on shoulders and flanks.
		Fur.Cover(body, rows, { Many = { 110, 40, 0 }, From = 3.9, To = 6.4, Low = -1, High = 1, Long = 0.036, Wide = 0.013, Lift = 0.015, Fall = 0.1, Seed = 11 })
		Fur.Cover(body, rows, { Many = { 420, 60, 0 }, From = 6.4, To = 11.8, Low = -0.75, High = 1, Long = 0.055, Wide = 0.012, Lift = 0.003, Out = 0.002, Fall = 0.45, Seed = 23 })
	end,
}

return Langur
