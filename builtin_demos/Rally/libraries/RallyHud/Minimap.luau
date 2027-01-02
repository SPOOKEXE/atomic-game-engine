--!strict
-- The round map and the compass round it. One `ImageLabel` shows all of it but the letters: its picture holds how far
-- each place is from the middle of the road, and its shader draws the plate, the road, the arrow and the ticks out of
-- that at the pixel, so nothing is redrawn when the car moves and every line stays sharp at any size.

local Path = require("../RallyTrack/Path")
local Types = require("../RallyShared/Types")

local Minimap = {}
Minimap.__index = Minimap

-- Pixels across at 1080 lines, compass included.
Minimap.Size = 252

local TEXELS = 1024
-- Metres from the middle of the road at which the picture's red channel is full.
local REACH = 16
-- Metres of nothing round the loop, so the far value also fills the picture's rim.
local MARGIN = 40
-- Shares of the whole radius: the map's own rim, and how far below the middle the car is.
local MAP_SHARE = 0.8
local DROP = 0.3
local LETTER_SHARE = 0.912
-- The square turns about the car, so it reaches past the circle on every side.
local COVER = 1 + DROP + 0.04
-- Metres from the car to the map's rim across, standing and at SPEED_WIDE metres a second.
local NEAR_METRES = 220
local WIDE_METRES = 290
local SPEED_WIDE = 50
local ZOOM_SECONDS = 1.2
-- Pixels: while nothing on the map would move by this much it stays as it is drawn. Each change makes the engine build the
-- map's screen anew, and at 165 frames a second this leaves out about half of them.
local STEP_PIXELS = 0.25
-- Text at 1080 lines, and in pixels of the screen: letters grow against a small map so that they stay readable, as far
-- as the ring has room, and numbers that would be too small to read are left out.
local LETTER_TEXT = 16
local NUMBER_TEXT = 12
local LETTER_PIXELS = 10
local LETTER_MOST = 24
local NUMBER_PIXELS = 9

local SOURCE = [[
#version 450
layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColour;
layout(location = 2) in vec2 inCanvasPosition;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D roadMap;
layout(set = 3, binding = 0) uniform Batch {
	vec4 Clip;
	vec4 MaskBounds[8];
	vec4 MaskData[8];
	vec4 MaskCount;
} batch;

const float SIDE = @SIDE@;
const float REACH = @REACH@;
const float ROAD = @ROAD@;
const float MAP = @MAP@;
const float DROP = @DROP@;

vec4 over(vec4 below, vec3 colour, float alpha) {
	float a = alpha + below.a * (1.0 - alpha);
	return vec4(mix(below.rgb * below.a, colour, alpha) / max(a, 1e-5), a);
}

// The arrow, two mirrored halves cut by straight edges. Negative inside.
float arrow(vec2 at) {
	at.x = abs(at.x);
	const vec2 flank = normalize(vec2(1.75, -0.68));
	const vec2 notch = normalize(vec2(-0.42, 0.68));
	return max(dot(at - vec2(0.0, -1.0), flank), dot(at - vec2(0.0, 0.42), notch));
}

void main() {
	vec2 across = dFdx(inUv);
	float pixel = max(length(dFdx(inCanvasPosition)), 1e-5);
	vec4 bounds = batch.MaskBounds[0];
	float whole = 0.5 * (bounds.z - bounds.x) / pixel;
	vec2 at = (inCanvasPosition - 0.5 * (bounds.xy + bounds.zw)) / pixel;
	float out_ = length(at);
	if (out_ > whole) discard;

	// Lines keep their weight when the interface grows, and do not go under a pixel when it shrinks.
	float unit = max(whole / 126.0, 0.75);
	float rim = MAP * whole;
	// Nearly closed behind the road, or the real road's white line would read as a second one. The band of the letters
	// lets more of the picture through, so the disc weighs less.
	float closed = mix(0.62, 0.93, clamp(rim - out_ + 0.5, 0.0, 1.0));
	vec4 colour = vec4(0.0, 0.0, 0.0, closed * clamp(whole - out_, 0.0, 1.0));

	vec2 inside = step(vec2(0.0), inUv) * step(inUv, vec2(1.0));
	float away = mix(REACH, texture(roadMap, inUv).r * REACH, inside.x * inside.y);
	float road = (ROAD - away) / (length(across) * SIDE);
	float shown = clamp(rim - out_, 0.0, 1.0);
	colour = over(colour, vec3(0.0), 0.75 * shown * clamp(road + 1.6 * unit + 0.5, 0.0, 1.0));
	colour = over(colour, vec3(0.96), shown * clamp(road + 0.5, 0.0, 1.0));

	// Which way of the world this pixel lies from the middle: the picture has north up, and `across` is screen right in it.
	vec2 right = normalize(across);
	vec2 way = right * at.x + vec2(-right.y, right.x) * at.y;
	float steps = atan(way.x, -way.y) / 0.2617993878;
	float place = round(steps);
	float beside = abs(steps - place) * 0.2617993878 * out_;
	int which = int(mod(place + 24.0, 24.0));
	bool big = which % 2 == 0;
	float reach = (big ? 4.0 : 2.5) * unit;
	float tick = clamp(0.5 * unit - beside + 0.5, 0.0, 1.0) * clamp(rim + reach - out_ + 0.5, 0.0, 1.0) * step(rim, out_);
	colour = over(colour, vec3(1.0), tick * (big ? 0.85 : 0.5));
	colour = over(colour, vec3(1.0), 0.55 * clamp(0.5 * unit - abs(out_ - rim) + 0.5, 0.0, 1.0));

	// The fixed notch: a wedge under the rim that points at where the car heads.
	vec2 tip = at + vec2(0.0, rim - 1.0 * unit);
	float wedge = max(dot(vec2(abs(tip.x), tip.y), normalize(vec2(1.0, -0.62))), tip.y - 8.0 * unit);
	colour = over(colour, vec3(0.0), 0.8 * clamp(1.5 * unit - wedge + 0.5, 0.0, 1.0) * shown);
	colour = over(colour, vec3(1.0), clamp(0.5 - wedge, 0.0, 1.0) * shown);

	float size = 11.0 * unit;
	float mark = arrow((at - vec2(0.0, DROP * whole)) / size) * size;
	colour = over(colour, vec3(0.0), clamp(1.8 * unit - mark + 0.5, 0.0, 1.0));
	colour = over(colour, inColour.rgb, clamp(0.5 - mark, 0.0, 1.0));

	outColour = vec4(colour.rgb, colour.a * inColour.a * batch.MaskCount.y);
}
]]

local function Number(value: number): string
	return string.format("%.5f", value)
end

-- How far each texel is from the middle of the road, REACH metres at most. Only texels beside the road are visited.
local function PaintRoad(): (EditableImage, number, number)
	local steps = math.ceil(Path.Length / 4)
	local xs, zs = table.create(steps + 1, 0), table.create(steps + 1, 0)
	local widest = 0
	for index = 1, steps do
		local at = Path.Point((index - 1) * Path.Length / steps, 0)
		xs[index], zs[index] = at.X, at.Z
		widest = math.max(widest, math.abs(at.X), math.abs(at.Z))
	end
	xs[steps + 1], zs[steps + 1] = xs[1], zs[1]

	local side = 2 * (widest + MARGIN)
	local texel = side / TEXELS
	local pixels = buffer.create(TEXELS * TEXELS * 4)
	buffer.fill(pixels, 0, 255)
	for index = 1, steps do
		local ax, az = xs[index], zs[index]
		local alongX, alongZ = xs[index + 1] - ax, zs[index + 1] - az
		local square = alongX * alongX + alongZ * alongZ
		local left = math.floor((math.min(ax, ax + alongX) - REACH + side / 2) / texel)
		local right = math.ceil((math.max(ax, ax + alongX) + REACH + side / 2) / texel)
		local top = math.floor((math.min(az, az + alongZ) - REACH + side / 2) / texel)
		local bottom = math.ceil((math.max(az, az + alongZ) + REACH + side / 2) / texel)
		for row = top, bottom do
			local offZ = (row + 0.5) * texel - side / 2 - az
			for column = left, right do
				local offX = (column + 0.5) * texel - side / 2 - ax
				local share = math.clamp((offX * alongX + offZ * alongZ) / square, 0, 1)
				local gapX, gapZ = offX - alongX * share, offZ - alongZ * share
				local value = math.min(math.sqrt(gapX * gapX + gapZ * gapZ) / REACH * 255 + 0.5, 255) // 1
				local at = (row * TEXELS + column) * 4
				if value < buffer.readu8(pixels, at) then
					buffer.writeu8(pixels, at, value)
				end
			end
		end
	end

	local image = Instance.new("EditableImage")
	image.Name = "RallyRoadMap"
	image.ColorSpace = "linear"
	assert(image:Resize(TEXELS, TEXELS), "the road map's size was refused")
	assert(image:FromBuffer(pixels), "the road map was refused")
	return image, side, texel
end

local function Letter(parent: Instance, text: string, big: boolean): TextLabel
	local label = Instance.new("TextLabel")
	label.Name = `Bearing{text}`
	label.BackgroundTransparency = 1
	label.AnchorPoint = Vector2.new(0.5, 0.5)
	label.Size = UDim2.fromOffset(26, 16)
	label.Font = if big then Enum.Font.Bold else Enum.Font.Regular
	label.TextSize = if big then LETTER_TEXT else NUMBER_TEXT
	label.TextColor3 = if big then Color3.new(1, 1, 1) else Color3.fromRGB(228, 228, 231)
	label.Text = text
	label.ZIndex = 3
	label.Parent = parent
	return label
end

export type Minimap = typeof(setmetatable(
	{} :: {
		Frame: Frame,
		View: ImageLabel,
		Letters: { TextLabel },
		Texel: number,
		Zoom: number,
		Heading: number,
		Rim: number, -- pixels of the screen from the middle of the map to its rim
		Shown: { Heading: number, Place: Vector3, Zoom: number }?, -- as it was last drawn
		Resets: number,
	},
	Minimap
))

-- `accent` colours the arrow. The shader and the picture go beside the world, where both are found by name.
function Minimap.new(parent: Instance, accent: Color3): Minimap
	local image, side, texel = PaintRoad()
	image.Parent = workspace

	local shader = Instance.new("ShaderScript")
	shader.Name = "RallyMinimap"
	local values: { [string]: string } = {
		SIDE = Number(side),
		REACH = Number(REACH),
		ROAD = Number(Path.HalfWidth),
		MAP = Number(MAP_SHARE),
		DROP = Number(DROP),
	}
	shader.Source = (string.gsub(SOURCE, "@(%u+)@", values))
	shader.Parent = workspace

	local frame = Instance.new("Frame")
	frame.Name = "Map"
	frame.BackgroundTransparency = 1
	frame.Size = UDim2.fromOffset(Minimap.Size, Minimap.Size)
	frame.Parent = parent

	local disc = Instance.new("Frame")
	disc.Name = "Disc"
	disc.BackgroundTransparency = 1
	disc.Size = UDim2.fromScale(1, 1)
	disc.Parent = frame
	local mask = Instance.new("UIMask")
	mask.CornerRadius = UDim.new(0.5, 0)
	mask.Parent = disc

	local view = Instance.new("ImageLabel")
	view.Name = "Road"
	view.BackgroundTransparency = 1
	view.AnchorPoint = Vector2.new(0.5, 0.5)
	view.Position = UDim2.fromScale(0.5, 0.5 + DROP / 2)
	view.Size = UDim2.fromScale(COVER, COVER)
	view.Image = image.ContentId
	view.Shader = shader.Name
	view.ImageColor3 = accent
	view.Parent = disc

	local letters: { TextLabel } = {}
	local names = { "N", "30", "60", "E", "120", "150", "S", "210", "240", "W", "300", "330" }
	for index, text in names do
		letters[index] = Letter(frame, text, (index - 1) % 3 == 0)
	end

	return setmetatable({
		Frame = frame,
		View = view,
		Letters = letters,
		Texel = texel,
		Zoom = NEAR_METRES,
		Heading = 0,
		Rim = Minimap.Size / 2 * MAP_SHARE,
		Shown = nil :: { Heading: number, Place: Vector3, Zoom: number }?,
		Resets = -1,
	}, Minimap)
end

-- `pixels` is how many of the screen's one of the map's own units covers.
function Minimap.Fit(self: Minimap, pixels: number)
	self.Rim = Minimap.Size / 2 * MAP_SHARE * pixels
	for index, label in self.Letters do
		if (index - 1) % 3 == 0 then
			label.TextSize = math.clamp(LETTER_PIXELS / pixels, LETTER_TEXT, LETTER_MOST)
		else
			label.Visible = NUMBER_TEXT * pixels >= NUMBER_PIXELS
		end
	end
end

function Minimap.Step(self: Minimap, state: Types.CarState, dt: number)
	local wanted = NEAR_METRES + (WIDE_METRES - NEAR_METRES) * math.clamp(math.abs(state.Speed) / SPEED_WIDE, 0, 1)
	if self.Resets ~= state.Resets then
		self.Resets = state.Resets
		self.Zoom = wanted
	else
		self.Zoom += (wanted - self.Zoom) * (1 - math.exp(-dt / ZOOM_SECONDS))
	end
end

-- Turns and moves the map to a car that stands at `frame`.
function Minimap.Draw(self: Minimap, frame: CFrame)
	-- A car that stands on its nose has no heading, and keeps the last one.
	local look = frame.LookVector
	if look.X * look.X + look.Z * look.Z > 1e-4 then
		self.Heading = math.atan2(look.X, -look.Z)
	end

	local place = frame.Position
	local shown = self.Shown
	if shown ~= nil then
		-- It turns about the car, which stands below the middle: the far end of the map moves the most.
		local turned = math.abs((self.Heading - shown.Heading + math.pi) % (2 * math.pi) - math.pi)
			* (1 + DROP / MAP_SHARE)
		local gone = (place - shown.Place).Magnitude / self.Zoom
		local grown = math.abs(self.Zoom / shown.Zoom - 1) * (1 + DROP / MAP_SHARE)
		if (turned + gone + grown) * self.Rim < STEP_PIXELS then
			return
		end
	end
	self.Shown = { Heading = self.Heading, Place = place, Zoom = self.Zoom }

	local span = 2 * COVER * self.Zoom / MAP_SHARE / self.Texel
	local view = self.View
	view.ImageRectSize = Vector2.new(span, span)
	view.ImageRectOffset =
		Vector2.new(TEXELS / 2 + place.X / self.Texel - span / 2, TEXELS / 2 + place.Z / self.Texel - span / 2)
	view.Rotation = -math.deg(self.Heading)

	for index, label in self.Letters do
		local angle = (index - 1) * math.pi / 6 - self.Heading
		label.Position =
			UDim2.fromScale(0.5 + 0.5 * LETTER_SHARE * math.sin(angle), 0.5 - 0.5 * LETTER_SHARE * math.cos(angle))
	end
end

return Minimap
