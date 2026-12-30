// What the passes of `bounced-light` share: the surfaces of the picture, and the light that
// baked probes keep for a place. See BounceNodes.cpp.
//
// Before this, define BOUNCE_VALUES, the set and binding of the block, and BOUNCE_IMAGES, the
// binding of the first of its images. A pass that asks for probes defines BOUNCE_PROBES as the
// binding of the first of their pictures.

#include "projection.glsl"
#include "surface-planes.glsl"
#include "crown-frame.glsl"

const int PROBE_VOLUMES = 4;

struct ProbeVolume {
	// Rows that take a place in the world to one in probes from the first, so that they stand at
	// whole numbers. The box goes on half a probe further on every side.
	vec4 Across, Up, Along;
	// xyz the probes along each axis, w how strong their light is.
	vec4 Counts;
	// xyz the metres between two probes, w the metres over which the light fades at the sides.
	vec4 Spacing;
	// xy one texel of the picture, z the probes in one row of it, w the texels down to the
	// distances.
	vec4 Picture;
};

layout(BOUNCE_VALUES, std140) uniform BounceValues {
	mat4 ViewProjection;
	mat4 InverseViewProjection;
	vec4 CameraDepth;
	// xyz the eye, w the far depth.
	vec4 Eye;
	// xy this image's size, zw one texel of it.
	vec4 Target;
	// xy the lit image's UV to that of the surface planes, zw where the lens looks straight ahead.
	vec4 Geometry;
	// x how far the trace looks, as a share of the picture's height, y how thick what it finds is
	// in metres, z the size of the lit picture's first level in texels down, w the levels it has.
	vec4 Trace;
	// The flat light. Of the outdoor one, w is how many volumes there are.
	vec4 Ambient, OutdoorAmbient, Direct;
	// x where a plain fog starts, y where it ends.
	vec4 Fog;
	CrownFrame Crowns;
	ProbeVolume Volumes[PROBE_VOLUMES];
} bounce;

layout(set = BOUNCE_SET, binding = BOUNCE_IMAGES) uniform sampler2D depthImage;
layout(set = BOUNCE_SET, binding = BOUNCE_IMAGES + 1) uniform sampler2D normalImage;

struct BounceSurface {
	vec3 Place, Normal;
	float Depth;
	// False for the sky and for what is drawn in its final colour.
	bool Lit;
};

vec3 BouncePlace(vec2 uv, float depth) {
	return WorldAtLinearDepth(bounce.InverseViewProjection, bounce.CameraDepth, bounce.Geometry.zw, uv, depth);
}

BounceSurface BounceSurfaceAt(vec2 uv) {
	BounceSurface surface;
	surface.Depth = textureLod(depthImage, uv, 0.0).r;
	vec4 packed = textureLod(normalImage, uv * bounce.Geometry.xy, 0.0);
	surface.Lit = surface.Depth < bounce.Eye.w * 0.999 && packed.a >= 0.5;
	surface.Normal = surface.Lit ? normalize(packed.xyz * 2.0 - 1.0) : vec3(0.0, 1.0, 0.0);
	surface.Place = BouncePlace(uv, surface.Depth);
	return surface;
}

vec3 BounceToEye(vec3 place) {
	return ParallelRays(bounce.InverseViewProjection)
		? -normalize(bounce.CameraDepth.xyz)
		: normalize(bounce.Eye.xyz - place);
}

#ifdef BOUNCE_PROBES
layout(set = BOUNCE_SET, binding = BOUNCE_PROBES) uniform sampler2D probes0;
layout(set = BOUNCE_SET, binding = BOUNCE_PROBES + 1) uniform sampler2D probes1;
layout(set = BOUNCE_SET, binding = BOUNCE_PROBES + 2) uniform sampler2D probes2;
layout(set = BOUNCE_SET, binding = BOUNCE_PROBES + 3) uniform sampler2D probes3;

// The directions a probe keeps apart, and a texel round them so that a filtered read never
// meets the next probe. `render/raytrace/ProbePicture.hpp` lays the picture out.
const float PROBE_SIDE = 8.0, PROBE_TILE = 10.0;

vec4 ProbeTexel(int volume, vec2 uv) {
	if (volume == 0) return textureLod(probes0, uv, 0.0);
	if (volume == 1) return textureLod(probes1, uv, 0.0);
	if (volume == 2) return textureLod(probes2, uv, 0.0);
	return textureLod(probes3, uv, 0.0);
}

// A direction on the unit square, and the square's middle is up.
vec2 ProbeSquare(vec3 direction) {
	direction /= abs(direction.x) + abs(direction.y) + abs(direction.z);
	vec2 at = direction.xz;
	if (direction.y < 0.0)
		at = (1.0 - abs(at.yx)) * vec2(at.x >= 0.0 ? 1.0 : -1.0, at.y >= 0.0 ? 1.0 : -1.0);
	return at * 0.5 + 0.5;
}

vec4 ProbeRead(int volume, float probe, vec3 direction, float down) {
	vec4 picture = bounce.Volumes[volume].Picture;
	vec2 tile = vec2(mod(probe, picture.z), floor(probe / picture.z)) * PROBE_TILE;
	return ProbeTexel(volume, (tile + 1.0 + ProbeSquare(direction) * PROBE_SIDE + vec2(0.0, down)) * picture.xy);
}

// The light that comes to a surface from all sides by one volume, and in w how much it counts.
//
// A probe counts by how near it is and by whether it sees the place: what it knows of the
// distance to the next wall that way says so, after Majercik and others, "Dynamic Diffuse
// Global Illumination with Ray-Traced Irradiance Fields", JCGT 2019. Without that a dark room
// would glow with the day outside its wall.
vec4 ProbeLightOf(int volume, vec3 world, vec3 normal, vec3 toEye) {
	ProbeVolume box = bounce.Volumes[volume];
	vec3 at = vec3(dot(box.Across, vec4(world, 1.0)), dot(box.Up, vec4(world, 1.0)), dot(box.Along, vec4(world, 1.0)));
	vec3 most = box.Counts.xyz - 1.0;
	vec3 inside = (min(at, most - at) + 0.5) * box.Spacing.xyz;
	float nearest = min(box.Spacing.x, min(box.Spacing.y, box.Spacing.z));
	// A wall that lies in the side of the box, or a little past it, is in it.
	float least = min(inside.x, min(inside.y, inside.z)) + 0.25 * nearest;
	float share = box.Spacing.w > 0.0 ? clamp(least / box.Spacing.w, 0.0, 1.0) : float(least > 0.0);
	if (share <= 0.0) return vec4(0.0);
	mat3 toBox = mat3(
		normalize(box.Across.xyz), normalize(box.Up.xyz), normalize(box.Along.xyz)
	); // its transpose turns the world into the box
	vec3 facing = normal * toBox;
	// The place is asked about a little off its surface, so that a wall does not hide it from
	// the probes before it.
	vec3 off = (normal * 0.2 + toEye * 0.1) * nearest * toBox;
	vec3 asked = at + off / box.Spacing.xyz;
	vec3 low = clamp(floor(asked), vec3(0.0), max(most - 1.0, vec3(0.0)));
	vec3 between = clamp(asked - low, 0.0, 1.0);
	vec3 light = vec3(0.0);
	float total = 0.0;
	for (int corner = 0; corner < 8; corner++) {
		vec3 step = vec3(corner & 1, corner >> 1 & 1, corner >> 2 & 1);
		vec3 place = min(low + step, most);
		float probe = place.x + box.Counts.x * (place.y + box.Counts.y * place.z);
		vec3 toProbe = (place - at) * box.Spacing.xyz;
		vec3 from = (asked - place) * box.Spacing.xyz;
		vec3 near = mix(1.0 - between, between, step);
		float weight = max(near.x, 0.02) * max(near.y, 0.02) * max(near.z, 0.02);
		// One behind the surface knows little of its light.
		float ahead = dot(normalize(toProbe + vec3(1e-5)), facing) * 0.5 + 0.5;
		weight *= ahead * ahead + 0.05;
		float away = length(from);
		vec4 known = ProbeRead(volume, probe, from / max(away, 1e-4), box.Picture.w);
		if (away > known.x) {
			float spread = max(known.y - known.x * known.x, 1e-3 * nearest * nearest);
			float seen = spread / (spread + (away - known.x) * (away - known.x));
			weight *= max(seen * seen * seen, 1e-4);
		}
		// Its alpha is nought for one that stands inside of something.
		vec4 kept = ProbeRead(volume, probe, facing, 0.0);
		weight *= kept.a;
		light += kept.rgb * weight;
		total += weight;
	}
	if (total < 2e-6) return vec4(0.0);
	return vec4(light / total * box.Counts.w, share * smoothstep(2e-6, 1e-4, total));
}

// The light of all volumes: the first ones count before the later.
vec4 ProbeLight(vec3 world, vec3 normal, vec3 toEye) {
	vec4 light = vec4(0.0);
	for (int volume = 0; volume < int(bounce.OutdoorAmbient.w) && light.a < 0.999; volume++) {
		vec4 one = ProbeLightOf(volume, world, normal, toEye);
		light += vec4(one.rgb * one.a, one.a) * (1.0 - light.a);
	}
	return light;
}
#endif
