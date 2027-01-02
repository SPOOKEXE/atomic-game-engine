--!strict
-- The round speedometer beside the map, made as the map is: one `ImageLabel` whose shader draws plate, ring, marks, revs
-- and needle at the pixel. The picture turns with the needle, and the shader reads the angle off it. What moves in every
-- frame has a screen of its own, since the engine lays out a whole screen anew when one thing on it moves; the numbers
-- lie on another, over the needle.

local Types = require("../RallyShared/Types")

local Speedometer = {}
Speedometer.__index = Speedometer

-- Pixels across at 1080 lines before the share that the map takes outside too, so both rings are one size.
Speedometer.Size = 252

-- Kilometres an hour at the end of the scale, and between two of its numbers.
local MOST = 220
local NUMBER_STEP = 20
-- Radians either side of straight up at which the scale ends.
local SWEEP = math.rad(130)
-- Shares of the radius: the ring where the map has its own, the middle of the band of numbers outside it, and the needle.
local RIM_SHARE = 0.8
local NUMBER_SHARE = 0.902
local TIP_SHARE = 0.775
-- Share of the most revs from which they are red.
local RED_SHARE = 0.88
-- The needle has some weight: it takes this long to go most of the way. Under gas it is then about 1 km/h behind, and
-- about 2 under the brakes.
local NEEDLE_SECONDS = 0.04
-- Pixels: while neither the needle's tip nor the end of the revs moves by this much, nothing is drawn anew.
local STEP_PIXELS = 0.25
local REVS_SHARE = 0.27
-- A new gear is marked for so long.
local MARK_SECONDS = 0.14
-- Text at 1080 lines, and pixels of the screen under which every second number goes and the rest grow.
local NUMBER_TEXT = 14
local NUMBER_MOST = 18
local NUMBER_PIXELS = 9
local GEAR_TEXT = 46
local SPEED_TEXT = 30
local UNIT_TEXT = 13

local WHITE = Color3.new(1, 1, 1)
local SOFT = Color3.fromRGB(228, 228, 231)

local SOURCE = [[
#version 450
layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColour; // red is the share of the most revs
layout(location = 2) in vec2 inCanvasPosition;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D blank;
layout(set = 3, binding = 0) uniform Batch {
	vec4 Clip;
	vec4 MaskBounds[8];
	vec4 MaskData[8];
	vec4 MaskCount;
} batch;

const float RIM = @RIM@;
const float SWEEP = @SWEEP@;
const float MARKS = @MARKS@; // of 5 km/h on the whole scale
const float TIP = @TIP@;
const float REVS = @REVS@;
const float RED = @RED@;
const vec3 ACCENT = vec3(@ACCENT@);

vec4 over(vec4 below, vec3 colour, float alpha) {
	float a = alpha + below.a * (1.0 - alpha);
	return vec4(mix(below.rgb * below.a, colour, alpha) / max(a, 1e-5), a);
}

void main() {
	float pixel = max(length(dFdx(inCanvasPosition)), 1e-5);
	vec4 bounds = batch.MaskBounds[0];
	float whole = 0.5 * (bounds.z - bounds.x) / pixel;
	vec2 at = (inCanvasPosition - 0.5 * (bounds.xy + bounds.zw)) / pixel;
	float out_ = length(at);
	if (out_ > whole) discard;

	// Plate, ring and line weights are the map's.
	float unit = max(whole / 126.0, 0.75);
	float rim = RIM * whole;
	float closed = mix(0.62, 0.93, clamp(rim - out_ + 0.5, 0.0, 1.0));
	vec4 colour = vec4(0.0, 0.0, 0.0, closed * clamp(whole - out_, 0.0, 1.0) * texture(blank, inUv).a);
	colour = over(colour, vec3(1.0), 0.55 * clamp(0.5 * unit - abs(out_ - rim) + 0.5, 0.0, 1.0));

	// 0 at the scale's start and 1 at its end.
	float round_ = atan(at.x, -at.y);
	float share = 0.5 + 0.5 * round_ / SWEEP;

	float place = clamp(round(share * MARKS), 0.0, MARKS);
	float beside = abs(share * MARKS - place) / MARKS * 2.0 * SWEEP * out_;
	int which = int(place) % 4;
	float reach = (which == 0 ? 11.0 : which == 2 ? 7.0 : 4.0) * unit;
	float thick = (which == 0 ? 1.0 : 0.5) * unit;
	float mark = clamp(thick - beside + 0.5, 0.0, 1.0) * clamp(out_ - rim + reach + 0.5, 0.0, 1.0) * step(out_, rim);
	colour = over(colour, vec3(1.0), mark * (which == 0 ? 0.95 : 0.6));

	float ring = clamp(2.5 * unit - abs(out_ - REVS * whole) + 0.5, 0.0, 1.0);
	float along = 2.0 * SWEEP * out_;
	float scale = clamp(share * along + 0.5, 0.0, 1.0) * clamp((1.0 - share) * along + 0.5, 0.0, 1.0);
	vec3 paint = mix(vec3(1.0), ACCENT, clamp((share - RED) * along + 0.5, 0.0, 1.0));
	float turning = clamp((inColour.r - share) * along + 0.5, 0.0, 1.0) * step(0.002, inColour.r);
	colour = over(colour, paint, ring * scale * mix(share > RED ? 0.4 : 0.2, 1.0, turning));

	// The needle's hub is a cap round the gear, with the revs along its edge.
	float hub = REVS * whole + 4.5 * unit;
	colour = over(colour, vec3(1.0), 0.55 * clamp(0.5 * unit - abs(out_ - hub) + 0.5, 0.0, 1.0));

	// `right` is where the screen's right lies in the picture, whose own top the needle points to.
	vec2 right = normalize(dFdx(inUv));
	vec2 way = vec2(-right.y, -right.x);
	float far = dot(at, way);
	float root = hub;
	float tip = TIP * whole;
	float half_ = mix(3.4, 1.0, clamp((far - root) / (tip - root), 0.0, 1.0)) * unit;
	float needle = max(abs(dot(at, vec2(-way.y, way.x))) - half_, max(root - far, far - tip));
	colour = over(colour, vec3(0.0), 0.8 * clamp(1.6 * unit - needle + 0.5, 0.0, 1.0) * step(root, out_));
	colour = over(colour, ACCENT, clamp(0.5 - needle, 0.0, 1.0));

	outColour = vec4(colour.rgb, colour.a * inColour.a * batch.MaskCount.y);
}
]]

local function Number(value: number): string
	return string.format("%.5f", value)
end

-- Degrees from straight up at which the needle stands for a speed in kilometres an hour.
function Speedometer.Angle(speed: number): number
	return math.deg(SWEEP) * (2 * math.clamp(speed / MOST, 0, 1) - 1)
end

local function Label(parent: Instance, name: string, size: number, bold: boolean, colour: Color3): TextLabel
	local label = Instance.new("TextLabel")
	label.Name = name
	label.BackgroundTransparency = 1
	label.AnchorPoint = Vector2.new(0.5, 0.5)
	label.Size = UDim2.fromOffset(80, size)
	label.Font = if bold then Enum.Font.Bold else Enum.Font.Regular
	label.TextSize = size
	label.TextColor3 = colour
	label.OpenTypeFeatures = "tnum"
	label.Text = ""
	label.Parent = parent
	return label
end

export type Speedometer = typeof(setmetatable(
	{} :: {
		View: ImageLabel,
		Numbers: { TextLabel },
		Gear: TextLabel,
		GearScale: UIScale,
		Speed: TextLabel,
		Radius: number, -- pixels of the screen
		Needle: number, -- kilometres an hour that it stands at
		NeedleWas: number, -- and a tick ago
		Revs: number,
		RevsWas: number,
		Shown: { Needle: number, Revs: number }?, -- as last drawn
		Resets: number,
	},
	Speedometer
))

-- `moving` and `still` are two corners of the same place on two screens, the second in front. The shader and its blank
-- picture go beside the world, where both are found by name.
function Speedometer.new(moving: Instance, still: Instance, accent: Color3): Speedometer
	local blank = Instance.new("EditableImage")
	blank.Name = "RallyDialBlank"
	local pixels = buffer.create(2 * 2 * 4)
	buffer.fill(pixels, 0, 255)
	assert(blank:Resize(2, 2), "the dial's picture was refused")
	assert(blank:FromBuffer(pixels), "the dial's picture was refused")
	blank.Parent = workspace

	local shader = Instance.new("ShaderScript")
	shader.Name = "RallySpeedometer"
	local values: { [string]: string } = {
		RIM = Number(RIM_SHARE),
		SWEEP = Number(SWEEP),
		MARKS = Number(MOST / 5),
		TIP = Number(TIP_SHARE),
		REVS = Number(REVS_SHARE),
		RED = Number(RED_SHARE),
		ACCENT = `{Number(accent.R)}, {Number(accent.G)}, {Number(accent.B)}`,
	}
	shader.Source = (string.gsub(SOURCE, "@(%u+)@", values))
	shader.Parent = workspace

	local disc = Instance.new("Frame")
	disc.Name = "Disc"
	disc.BackgroundTransparency = 1
	disc.Size = UDim2.fromScale(1, 1)
	disc.Parent = moving
	local mask = Instance.new("UIMask")
	mask.CornerRadius = UDim.new(0.5, 0)
	mask.Parent = disc
	local view = Instance.new("ImageLabel")
	view.Name = "Dial"
	view.BackgroundTransparency = 1
	view.AnchorPoint = Vector2.new(0.5, 0.5)
	view.Position = UDim2.fromScale(0.5, 0.5)
	-- A little over the circle, or its edge would be the picture's where that touches it.
	view.Size = UDim2.fromScale(1.02, 1.02)
	view.Image = blank.ContentId
	view.Shader = shader.Name
	view.ImageColor3 = Color3.new(0, 0, 0)
	view.Rotation = Speedometer.Angle(0)
	view.Parent = disc

	local numbers: { TextLabel } = {}
	for index = 0, MOST // NUMBER_STEP do
		local label = Label(still, `Number{index * NUMBER_STEP}`, NUMBER_TEXT, false, SOFT)
		local angle = math.rad(Speedometer.Angle(index * NUMBER_STEP))
		label.Position =
			UDim2.fromScale(0.5 + 0.5 * NUMBER_SHARE * math.sin(angle), 0.5 - 0.5 * NUMBER_SHARE * math.cos(angle))
		label.Text = tostring(index * NUMBER_STEP)
		numbers[index + 1] = label
	end

	local gear = Label(still, "Gear", GEAR_TEXT, true, WHITE)
	gear.Position = UDim2.fromScale(0.5, 0.5)
	local gearScale = Instance.new("UIScale")
	gearScale.Parent = gear
	local speed = Label(still, "Speed", SPEED_TEXT, true, WHITE)
	speed.Position = UDim2.fromScale(0.5, 0.745)
	local unit = Label(still, "Unit", UNIT_TEXT, false, SOFT)
	unit.Position = UDim2.fromScale(0.5, 0.835)
	unit.Text = "km/h"

	return setmetatable({
		View = view,
		Numbers = numbers,
		Gear = gear,
		GearScale = gearScale,
		Speed = speed,
		Radius = Speedometer.Size / 2,
		Needle = 0,
		NeedleWas = 0,
		Revs = 0,
		RevsWas = 0,
		Shown = nil :: { Needle: number, Revs: number }?,
		Resets = -1,
	}, Speedometer)
end

-- `pixels` is how many of the screen's one of the dial's own units covers.
function Speedometer.Fit(self: Speedometer, pixels: number)
	self.Radius = Speedometer.Size / 2 * pixels
	local all = NUMBER_TEXT * pixels >= NUMBER_PIXELS
	for index, label in self.Numbers do
		label.Visible = all or index % 2 == 1
		label.TextSize = if all then NUMBER_TEXT else math.min(NUMBER_PIXELS / pixels, NUMBER_MOST)
	end
end

function Speedometer.Step(self: Speedometer, state: Types.CarState, dt: number)
	local true_ = math.abs(state.Speed) * 3.6
	local revs = math.clamp(state.Rpm / math.max(state.MaxRpm, 1), 0, 1)
	if self.Resets ~= state.Resets then
		-- Put back at the start: there at once, not on a way down that nobody drove.
		self.Resets = state.Resets
		self.Needle, self.Revs = true_, revs
		self.NeedleWas, self.RevsWas = true_, revs
	else
		self.NeedleWas, self.RevsWas = self.Needle, self.Revs
		self.Needle += (true_ - self.Needle) * (1 - math.exp(-dt / NEEDLE_SECONDS))
		self.Revs = revs
	end

	local gear = if state.Gear < 0 then "R" elseif state.Gear == 0 then "N" else tostring(state.Gear)
	if self.Gear.Text ~= gear then
		self.Gear.Text = gear
	end
	local mark = math.clamp(1 - state.SinceShift / MARK_SECONDS, 0, 1)
	local grown = 1 + 0.28 * mark * mark
	if self.GearScale.Scale ~= grown then
		self.GearScale.Scale = grown
	end
	local digits = tostring(math.round(true_))
	if self.Speed.Text ~= digits then
		self.Speed.Text = digits
	end
end

-- Shows the needle and the revs `share` of the way from the last tick but one to the last.
function Speedometer.Draw(self: Speedometer, share: number)
	local needle = self.NeedleWas + (self.Needle - self.NeedleWas) * share
	local revs = self.RevsWas + (self.Revs - self.RevsWas) * share
	local shown = self.Shown
	if shown ~= nil then
		local tip = math.abs(needle - shown.Needle) / MOST * 2 * SWEEP * TIP_SHARE * self.Radius
		local tail = math.abs(revs - shown.Revs) * 2 * SWEEP * REVS_SHARE * self.Radius
		-- At rest it goes all the way, however little is left.
		local rests = needle == self.NeedleWas and needle ~= shown.Needle
		if tip < STEP_PIXELS and tail < STEP_PIXELS and not rests then
			return
		end
	end
	self.Shown = { Needle = needle, Revs = revs }
	self.View.Rotation = Speedometer.Angle(needle)
	self.View.ImageColor3 = Color3.new(revs, 0, 0)
end

return Speedometer
