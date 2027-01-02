--!strict
-- What the people of the band are covered with.

local Look = require(script.Parent.Parent.ConcertKit.Look)

local Dress = {}

local CLOTH = [[
#pragma texture picture
#pragma parameter float Rough = 0.8
#pragma parameter float Shine = 0.0
#pragma parameter float Skin = 0.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 seen = texture(picture, i.MeshUV).rgb;
	o.Albedo = seen * i.Tint.rgb;
	float bright = dot(seen, vec3(0.3, 0.6, 0.1));
	// Plate and leather are dark cloth with bright metal on it.
	float metal = Shine * smoothstep(0.10, 0.35, bright);
	o.Metalness = metal * 0.85;
	o.Roughness = mix(Rough, 0.32, metal);
	// Blood under the skin, where the light goes past it.
	float rim = pow(1.0 - max(dot(i.Normal, i.View), 0.0), 3.0);
	o.Albedo += Skin * rim * vec3(0.10, 0.02, 0.01);
	o.Scattering = Skin * 0.6;
}
]]

local HAIR = [[
#pragma texture picture
#pragma parameter vec4 Swing = 0.0, 0.0, 0.0, 0.0
#pragma parameter float Top = 1.8
void Vertex(inout VertexInput v) {
	// The tips come after the head.
	float down = max(Top - v.Rest.y, 0.0);
	v.Position += Swing.xyz * down * down * 4.0;
	v.Position.y += dot(Swing.xyz, Swing.xyz) * down * 2.0;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 seen = texture(picture, i.MeshUV);
	if (seen.a < 0.42) discard;
	o.Albedo = seen.rgb * i.Tint.rgb;
	vec3 n = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	o.Normal = n;
	o.Roughness = 0.48;
	o.Scattering = 0.5;
}
]]

local EYE = [[
#pragma parameter vec4 Iris = 0.12, 0.2, 0.28, 1.0
void Vertex(inout VertexInput v) { v.Attribute[0] = vec4(v.RestNormal, 0.0); }
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float front = normalize(i.Attributes[0].xyz).z;
	vec3 c = mix(vec3(0.72, 0.66, 0.62), Iris.rgb, smoothstep(0.885, 0.9, front));
	c = mix(c, vec3(0.005), smoothstep(0.975, 0.98, front));
	o.Albedo = c; o.Roughness = 0.12;
}
]]

local LEATHER = [[
void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0.018, 0.016, 0.015); o.Roughness = 0.45; }
]]

local made: { [string]: Material } = {}

function Dress.Make()
	Look.Shader("ConcertCloth", CLOTH)
	Look.Shader("ConcertHair", HAIR)
	Look.Shader("ConcertEye", EYE)
	Look.Shader("ConcertLeather", LEATHER)
	made.Eye = Look.Material("ConcertEyes", "ConcertEye")
	made.Glove = Look.Material("ConcertGloves", "ConcertLeather")
end

-- Gives a piece its material. `picture` is the person whose picture it is, which may be another's.
function Dress.For(who: string): (string, SkinnedMeshPart) -> ()
	return function(piece: string, part: SkinnedMeshPart)
		local ready = made[piece]
		if ready then
			part.MaterialInstance = ready
			return
		end
		local name = `{who}-{piece}`
		local material = made[name]
		if material == nil then
			local picture = if piece == "Teeth" then "people/teeth" elseif piece == "Face" then `people/{who}-Skin` else `people/{who}-{piece}`
			if piece == "Hair" then
				material = Look.Material(name, "ConcertHair", { Pictures = { picture = picture } })
			else
				local skin = piece == "Skin" or piece == "Face"
				material = Look.Material(name, "ConcertCloth", {
					Pictures = { picture = picture },
					Values = {
						Rough = if skin then 0.5 elseif piece == "Boots" then 0.5 elseif piece == "Teeth" then 0.25 elseif piece == "Vest" then 0.55 else 0.85,
						Shine = if piece == "Vest" then 1 else 0,
						Skin = if skin then 1 else 0,
					},
				})
			end
			made[name] = material
		end
		part.MaterialInstance = material
	end
end

function Dress.Swing(who: string, swing: Vector3, top: number)
	local material = made[`{who}-Hair`]
	if material then
		material:SetMaterialParameter("Swing", Rect.new(swing.X, swing.Y, swing.Z, 0))
		material:SetMaterialParameter("Top", top)
	end
end

return Dress
