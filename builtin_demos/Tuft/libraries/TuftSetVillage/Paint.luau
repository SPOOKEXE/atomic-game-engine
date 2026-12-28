--!strict
-- Things that wear their own painted colours: caps, jars, fruit, flags, lantern paper and the acorn.
--
-- `TuftNature`'s surfaces show their pictures and one tint for a whole part. Here every point's own colour shows,
-- and what gives light has a bright middle and a darker edge, so that a lantern looks round.

local Rig = require(script.Parent.Parent.TuftCritter.Rig)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Paint = {}

local SHADER = "TuftVillagePaint"
local SOURCE = [==[
#pragma parameter vec4 paint = 0.5, 0, 0, 0 // roughness, light given off, how much darker the edge is, how much of a metal
#pragma parameter vec4 cloth = 90, 0.25, 0, 0 // grains to a metre, and how much they show

void Vertex(inout VertexInput v) {
	v.Attribute[2] = vec4(v.Local, 0.0);
}

float Dice(vec3 at) {
	at = fract(at * vec3(0.1031, 0.1137, 0.0973));
	at += dot(at, at.yzx + 19.19);
	return fract((at.x + at.y) * at.z);
}
float Grain(vec3 at) {
	vec3 c = floor(at), f = at - c;
	f = f * f * (3.0 - 2.0 * f);
	vec4 low = vec4(Dice(c), Dice(c + vec3(1, 0, 0)), Dice(c + vec3(0, 1, 0)), Dice(c + vec3(1, 1, 0)));
	vec4 high = vec4(Dice(c + vec3(0, 0, 1)), Dice(c + vec3(1, 0, 1)), Dice(c + vec3(0, 1, 1)), Dice(c + vec3(1, 1, 1)));
	vec4 flat_ = mix(low, high, f.z);
	return mix(mix(flat_.x, flat_.y, f.x), mix(flat_.z, flat_.w, f.x), f.y);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 colour = i.Attributes[1].rgb;
	vec3 at = i.Attributes[2].xyz * cloth.x;
	// The grain is gone before it is finer than a pixel.
	float seen = cloth.y * clamp(1.5 - length(fwidth(at)), 0.0, 1.0);
	float grain = (Grain(at) * 0.6 + Grain(at * 0.23) * 0.4 - 0.5) * 2.0;
	float face = clamp(dot(normalize(i.Normal), normalize(i.View)), 0.0, 1.0);
	o.Albedo = max(colour * (1.0 + grain * seen), vec3(0.0));
	o.Roughness = clamp(paint.x * (1.0 + grain * seen * 0.5), 0.05, 1.0);
	o.Metalness = paint.w;
	o.Specular = 0.5;
	o.Occlusion = 1.0 - i.Attributes[0].y;
	// Paper is thinnest to the eye where it faces it: there the flame shows, and towards the edge it reddens.
	float core = mix(1.0, face * face * 1.45, paint.z);
	vec3 warm = mix(vec3(1.0), vec3(1.0, 0.62 + 0.42 * face, 0.4 + 0.75 * face * face), paint.z);
	o.Emissive = colour * warm * core * paint.y * (1.0 + grain * seen);
	o.Alpha = 1.0;
}
]==]

local shader = Instance.new("ShaderScript")
shader.Name = SHADER
shader.Source = SOURCE
shader.Parent = Skins.Store

export type Look = { Rough: number?, Glow: number?, Edge: number?, Metal: number?, Grain: number?, Show: number? }

local made: { [string]: Material } = {}
function Paint.Material(look: Look): Material
	local row = { look.Rough or 0.5, look.Glow or 0, look.Edge or 0, look.Metal or 0 }
	local cloth = { look.Grain or 90, look.Show or 0.25 }
	local key = table.concat(row, ",") .. ";" .. table.concat(cloth, ",")
	local found = made[key]
	if found then
		return found
	end
	local material = Instance.new("Material")
	material.Name = `VillagePaint{key}`
	material.Shader = SHADER
	material:SetMaterialParameter("paint", Rect.new(row[1], row[2], row[3], row[4]))
	material:SetMaterialParameter("cloth", Rect.new(cloth[1], cloth[2], 0, 0))
	material.Parent = Skins.Store
	made[key] = material
	return material
end

-- Puts each point's colour where the shader finds it: in the second free row.
function Paint.Colours(b: Shapes.Builder): Shapes.Builder
	for index = 0, b.Count - 1 do
		buffer.copy(b.Points, index * 80 + 64, b.Points, index * 80 + 32, 12)
	end
	return b
end

-- As `Shapes.Finish`, for a mesh that wears its points' colours.
function Paint.Finish(b: Shapes.Builder, name: string, smooth: boolean?): Shapes.Shape
	Paint.Colours(b)
	return Shapes.Finish(b, name, smooth)
end

-- One thing that Tuft carries: a mesh on a single bone that never moves in it. The engine draws bones where they are on
-- this tick, and Tuft with them, but a plain part between the last tick and this one, so it would trail the paws by a
-- hand's breadth in a fall. `scale` is worked into the mesh, whose middle is the part's.
local WIDE_STRIDE, ROOM = 104, 0.3
function Paint.Carried(b: Shapes.Builder, name: string, material: Material, parent: Instance, scale: Vector3): SkinnedMeshPart
	local count = b.Count + 2
	local points, welds = buffer.create(count * WIDE_STRIDE), buffer.create(count * 4)
	for index = 0, count - 1 do
		local at = index * WIDE_STRIDE
		if index < b.Count then
			buffer.copy(points, at, b.Points, index * 80, 80)
			for axis = 0, 2 do
				local size = if axis == 0 then scale.X elseif axis == 1 then scale.Y else scale.Z
				buffer.writef32(points, at + axis * 4, buffer.readf32(points, at + axis * 4) * size)
			end
			buffer.copy(welds, index * 4, b.Welds, index * 4, 4)
		else
			-- Two points of no triangle make the mesh's box the part's.
			for axis = 0, 2 do
				buffer.writef32(points, at + axis * 4, if index == b.Count then -ROOM else ROOM)
			end
			buffer.writef32(points, at + 16, 1)
			buffer.writeu32(welds, index * 4, index)
		end
		buffer.writef32(points, at + 88, 1)
	end
	local order = buffer.create(b.Corners * 4)
	buffer.copy(order, 0, b.Order, 0, b.Corners * 4)
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = parent
	assert(mesh:SetGeometryFromBuffer({
		VertexCount = count, IndexFormat = "u32", Stride = WIDE_STRIDE,
		Position = 0, Normal = 12, UV = 24, Attribute2 = if b.Painted then 32 else nil, Attribute0 = 48, Attribute1 = 64, Joints = 80, Weights = 88,
	} :: any, points, order), `{name}: the geometry was refused`)
	assert(mesh:SetVertexStreamFromBuffer("Weld", welds), `{name}: the seams were refused`)
	assert(mesh:RecalculateNormals(), `{name}: the normals were refused`)

	local part = Instance.new("SkinnedMeshPart")
	part.Name = name
	part.MeshId = mesh.ContentId
	part.Size = Vector3.one * ROOM * 2
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	-- A shorter copy of the mesh would lose the channels the shaders read.
	part.AutoLodEnabled = false
	part.Color = Color3.new(1, 1, 1)
	part.MaterialInstance = material
	Rig.Bind(part, { { Name = name, At = Vector3.zero } })
	part.Parent = parent
	return part
end

return Paint
