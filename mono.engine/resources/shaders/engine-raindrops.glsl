// engine/raindrops: water drops drawn as lenses on a surface. Needs engine/wet,
// which the assembler adds with engine/rain.
//
// Drops live in the cells of jittered grids laid over the part's UVs at two
// sizes, so they ride the part as it moves and poses. A cell holds a drop when
// its hash is under the drop density (the state image's B, or the rain's rate
// on a part without a `SurfaceWetness`); each drop has a seeded radius and
// lifetime. A drop's normal is a spherical cap as tall as `Bead` makes it, so
// the surface's own lighting gives every bead its highlight. On faces steep
// enough for gravity to pull past the `Bead` threshold a share of cells hold
// running drops instead, which slide downhill with a wiggle and leave a thin
// flat streak. Drops a script hands to `SetDrops` arrive in the state image's
// second and third layers and are drawn the same way.

// Cell sizes of the two static grids, in metres along the surface.
const float RAIN_DROP_SMALL_METRES = 0.006;
const float RAIN_DROP_LARGE_METRES = 0.016;
// Running drops travel in cells this many times longer than wide.
const float RAIN_RUN_STRETCH = 4.0;

// What the drops at one pixel add: a tangent-space normal (z out of the
// surface), how much of the pixel a drop covers, how deep in its body the
// pixel is (0 at the rim, 1 at the top) and how much of a streak it is on.
struct RainDropSample {
	vec3 Normal;
	float Cover;
	float Body;
	float Streak;
};

// The share of drops that run on a face whose normal leaves `slopeSine` of
// gravity along it; `scene::RunningDropShare` is the CPU twin.
float RainRunningThreshold(float bead) {
	return 0.5 + 0.4 * clamp(bead, 0.0, 1.0);
}
float RainRunningShare(float slopeSine, float bead) {
	float threshold = RainRunningThreshold(bead);
	if (!(slopeSine > threshold)) return 0.0;
	return 0.6 * clamp((slopeSine - threshold) / (1.0 - threshold), 0.0, 1.0);
}

// Keeps the larger of two drops, and the larger streak.
void RainKeepDrop(inout RainDropSample result, vec3 normal, float cover, float body) {
	if (cover <= result.Cover) return;
	result.Normal = normal;
	result.Cover = cover;
	result.Body = body;
}

// One drop of `radius` (cell units) at `offset` from its centre; `aa` is one
// pixel in the same units.
void RainDropShape(inout RainDropSample result, vec2 offset, float radius, float height, float aa) {
	vec2 d = offset / radius;
	float rr = dot(d, d);
	if (rr >= 1.0) return;
	float z = sqrt(1.0 - rr);
	float rim = sqrt(rr);
	float cover = 1.0 - smoothstep(1.0 - min(aa / radius, 0.5), 1.0, rim);
	RainKeepDrop(result, normalize(vec3(d * height, z)), cover, z);
}

// The static drops of one grid. `cell` is the cell size in UV units.
void RainStaticDrops(
	inout RainDropSample result, vec2 uv, float cell, float density, float height, float time, float aa, uint salt
) {
	vec2 p = uv / cell;
	vec2 at = floor(p);
	vec4 seed = RainHash(at, salt);
	// Each cell lives a seeded lifetime, then draws again.
	float life = mix(4.0, 12.0, seed.w);
	float age = time / life + seed.z;
	vec4 drop = RainHash(at, salt ^ uint(floor(age)) * 0x9E3779B9u);
	if (drop.x >= density) return;
	float fade = smoothstep(0.0, 0.04, fract(age)) * (1.0 - smoothstep(0.92, 1.0, fract(age)));
	vec2 centre = at + 0.5 + (drop.yz - 0.5) * 0.3;
	float radius = mix(0.12, 0.33, drop.w * drop.w) * fade;
	if (radius <= 0.01) return;
	RainDropShape(result, p - centre, radius, height, aa / cell);
}

// Running drops: cells laid along `flow` (unit, UV space), each sliding one
// drop downhill on its own clock and wiggling as it goes, a streak behind it.
void RainRunningDrops(
	inout RainDropSample result, vec2 uv, vec2 flow, float cell, float share, float height, float time, float aa, uint salt
) {
	vec2 across = vec2(flow.y, -flow.x);
	vec2 q = vec2(dot(uv, across), dot(uv, flow)) / cell;
	q.y /= RAIN_RUN_STRETCH;
	vec2 at = floor(q);
	vec4 seed = RainHash(at, salt);
	if (seed.x >= share) return;
	vec2 local = q - at;
	float travel = fract(time * mix(0.12, 0.4, seed.y) + seed.z);
	float wiggle = seed.w * 6.2831;
	float x = 0.5 + 0.15 * sin(travel * 9.0 + wiggle);
	vec2 offset = vec2(local.x - x, (local.y - travel) * RAIN_RUN_STRETCH);
	RainDropSample drop = RainDropSample(vec3(0.0, 0.0, 1.0), 0.0, 0.0, 0.0);
	RainDropShape(drop, offset, 0.2, height, aa / cell);
	if (drop.Cover > 0.0) {
		vec3 n = drop.Normal;
		RainKeepDrop(result, vec3(n.x * across + n.y * flow, n.z), drop.Cover, drop.Body);
	}
	// Behind the drop, along the path it took, a thin wet trail fading with distance.
	float behind = travel - local.y;
	if (behind > 0.0) {
		float path = 0.5 + 0.15 * sin(local.y * 9.0 + wiggle);
		float width = 0.05 + 0.03 * (1.0 - behind);
		float streak = (1.0 - smoothstep(width * 0.6, width, abs(local.x - path))) * (1.0 - behind / max(travel, 1e-3));
		result.Streak = max(result.Streak, streak);
	}
}

// Drops a script handed to `SetDrops`: the state image's second layer holds,
// per texel, the nearest drop's centre (texels from the texel's centre),
// radius (texels) and presence; the third its velocity in texels a second.
void RainScriptDrops(inout RainDropSample result, vec2 meshUv, float height, float aa) {
	ivec3 size = textureSize(surfaceWetnessImage, 0);
	if (size.z < 3) return;
	vec2 p = WetnessUv(meshUv) * vec2(size.xy);
	ivec2 texel = clamp(ivec2(floor(p)), ivec2(0), size.xy - 1);
	vec4 drop = texelFetch(surfaceWetnessImage, ivec3(texel, 1), 0);
	if (drop.w < 0.5 || drop.z <= 0.0) return;
	vec2 centre = vec2(texel) + 0.5 + drop.xy;
	RainDropShape(result, p - centre, drop.z, height, aa);
	vec2 velocity = texelFetch(surfaceWetnessImage, ivec3(texel, 2), 0).xy;
	float speed = length(velocity);
	if (speed <= 1e-3) return;
	// A moving drop's streak runs back along its velocity for a second of travel.
	vec2 back = -velocity / speed;
	vec2 offset = p - centre;
	float along = dot(offset, back);
	float side = abs(dot(offset, vec2(back.y, -back.x)));
	if (along > 0.0 && along < speed) {
		float streak = (1.0 - smoothstep(0.25 * drop.z, 0.4 * drop.z, side)) * (1.0 - along / speed);
		result.Streak = max(result.Streak, streak);
	}
}

// Draws the drops over `o`. `metresPerUv` is how far one UV unit spans on the
// surface; 0 measures it from screen derivatives, snapped to a power of two so
// the grids hold still across a part with even texel density.
void ApplyRainDrops(inout SurfaceOutput o, SurfaceInput i, float metresPerUv) {
	// Derivatives first, in uniform control flow.
	vec3 positionX = dFdx(i.WorldPosition), positionY = dFdy(i.WorldPosition);
	vec2 uvX = dFdx(i.MeshUV), uvY = dFdy(i.MeshUV);
	vec2 colourX = dFdx(i.UV), colourY = dFdy(i.UV);
	float pixelUv = sqrt(max(dot(uvX, uvX), dot(uvY, uvY)));
	float measured = sqrt(dot(positionX, positionX) + dot(positionY, positionY)) /
					 max(sqrt(dot(uvX, uvX) + dot(uvY, uvY)), 1e-8);
	float scale = metresPerUv > 0.0 ? metresPerUv : exp2(floor(log2(max(measured, 1e-6)) + 0.5));
	// The surface's U and V directions, each made unit on its own: a drop's
	// normal tilts as far along either, and drops a millimetre across have
	// derivatives too small for the shared cotangent frame's epsilon.
	vec3 alongU = positionX * uvY.y - positionY * uvX.y;
	vec3 alongV = -positionX * uvY.x + positionY * uvX.x;
	alongU = alongU - i.Normal * dot(alongU, i.Normal);
	alongV = alongV - i.Normal * dot(alongV, i.Normal);
	mat3 frame = mat3(
		alongU * inversesqrt(max(dot(alongU, alongU), 1e-30)),
		alongV * inversesqrt(max(dot(alongV, alongV), 1e-30)),
		i.Normal
	);

	vec4 state = SurfaceWetnessAt(i);
	float density = clamp(state.z, 0.0, 1.0);
	float bead = WetnessBead();
	float height = mix(0.35, 1.0, bead);
	vec3 gravity = vec3(0.0, -1.0, 0.0);
	vec3 along = gravity - i.Normal * dot(i.Normal, gravity);
	float slope = length(along);
	float share = RainRunningShare(slope, bead);
	vec2 flow = vec2(dot(along, frame[0]), dot(along, frame[1]));
	flow = dot(flow, flow) > 1e-8 ? normalize(flow) : vec2(0.0, 1.0);

	RainDropSample drops = RainDropSample(vec3(0.0, 0.0, 1.0), 0.0, 0.0, 0.0);
	float small = RAIN_DROP_SMALL_METRES / scale, large = RAIN_DROP_LARGE_METRES / scale;
	// Drops a few pixels across or less would only sparkle; they fade into a
	// glossier surface instead, as distant rain reads.
	float smallShown = smoothstep(2.0, 5.0, small / max(pixelUv, 1e-8));
	float largeShown = smoothstep(2.0, 5.0, large / max(pixelUv, 1e-8));
	if (density > 0.0) {
		RainStaticDrops(drops, i.MeshUV, small, 0.55 * density * (1.0 - share) * smallShown, height, i.Time, pixelUv, 0x44524f50u);
		RainStaticDrops(drops, i.MeshUV, large, 0.3 * density * (1.0 - share) * largeShown, height, i.Time, pixelUv, 0x4c524f50u);
		if (share > 0.0)
			RainRunningDrops(drops, i.MeshUV, flow, large, share * density * largeShown, height, i.Time, pixelUv, 0x52554e53u);
	}
	float unseen = density * (1.0 - 0.5 * (smallShown + largeShown));
	o.Roughness = mix(o.Roughness, min(o.Roughness, 0.2), 0.6 * unseen);
	if (SurfaceWetnessBound()) {
		ivec3 size = textureSize(surfaceWetnessImage, 0);
		RainScriptDrops(drops, i.MeshUV, height, pixelUv * float(size.x) / max(lighting.Wetness.w, 1.0));
	}

	if (drops.Streak > 0.0) {
		// A streak is a thin film: flat, smooth and a little darker.
		o.Albedo *= mix(1.0, 0.8, drops.Streak);
		o.Roughness = mix(o.Roughness, 0.06, drops.Streak);
		o.Normal = normalize(mix(o.Normal, normalize(inNormal), drops.Streak));
	}
	if (drops.Cover <= 0.0) return;
	vec3 normal = normalize(frame * drops.Normal);
	// The body is a lens: it shows the surface under it shifted and dimmed,
	// darkest toward a contact ring at the rim.
	vec3 under = o.Albedo;
	if (lighting.Surface.x > 0.5) {
		vec2 shifted = i.UV - drops.Normal.xy * small * 0.6;
		under = textureGrad(colourMap, shifted, colourX, colourY).rgb * lighting.BaseColour.rgb * inColour.rgb * inSurfaceColour;
	}
	float ring = 1.0 - smoothstep(0.0, 0.35, drops.Body);
	vec3 body = under * mix(0.6, 0.3, ring);
	o.Albedo = mix(o.Albedo, body, drops.Cover);
	o.Normal = normalize(mix(o.Normal, normal, drops.Cover));
	// Water is smoother than this, but a drop a few pixels across would then
	// catch the sun in no pixel at all; this keeps each bead's highlight.
	o.Roughness = mix(o.Roughness, 0.1, drops.Cover);
	o.Metalness = mix(o.Metalness, 0.0, drops.Cover);
	o.Specular = mix(o.Specular, 1.0, drops.Cover);
}
