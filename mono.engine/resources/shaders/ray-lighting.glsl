// Real-time rays from the G-buffer (R08); see RayLighting.hpp. Each traced pixel
// starts at the surface the rasteriser drew there, so what the camera sees has no
// noise of its own, and `path-common.glsl` carries on from it.
//
// One dispatch does one job: the sun's shadow, occlusion, light bounced off the
// surroundings, reflections, or a whole path tracer's light by layer. What comes
// out leaves the surface's own colour out, so the denoiser never blurs a texture.
//
// Each job is a program of its own, a `ray-lighting-*.comp` that says which with
// `RAY_JOB`. All five in one took over twice as long to follow the same paths.

layout(local_size_x = 8, local_size_y = 8) in;

#define RAY_SCENE_COLOUR 0
#define RAY_SCENE_BUFFER 7
#include "path-common.glsl"
#include "environment-brdf.glsl"
#include "camera-rays.glsl"
#include "ray-guide.glsl"
#include "surface-planes.glsl"
#include "plant-shadow.glsl"

layout(set = 0, binding = 3) uniform sampler2D depthImage;
layout(set = 0, binding = 4) uniform sampler2D normalImage;
layout(set = 0, binding = 5) uniform sampler2D materialImage;
layout(set = 0, binding = 6) uniform sampler2D albedoImage;

// rgb light, a how far away it was found: of the sun, off the surroundings and in
// reflections. The jobs of a frame run side by side in one pass, so each has its own.
layout(set = 1, binding = 0, rgba16f) uniform writeonly image2D sunImage;
layout(set = 1, binding = 1, rgba16f) uniform writeonly image2D aroundImage;
layout(set = 1, binding = 2, rgba16f) uniform writeonly image2D mirrorImage;

// `trace.Size` is the traced image's, `trace.Counts.x` the rays a pixel, and
// `trace.Size.z` the frame.
layout(set = 2, binding = 1) uniform LightingValues {
	uvec4 Job;	  // x always 0, y the scale, zw the scene's width and height
	vec4 Jitter;  // xy the camera's in scene pixels, z the sky's distance, w a pixel's size at distance one
	vec4 Limits;  // x occlusion's reach, y most light one ray may bring, z most nodes a path may read or 0 for all, w where rays end
	// x roughness past which a reflection is the bounced light, y the depth past which a
	// pixel rests every other frame, or 0 for none, z how far around a depth of w the sun's
	// shadow maps have the plants
	vec4 Surface;
} job;

// What `RAY_JOB` may be.
const uint JOB_SHADOW = 0u, JOB_OCCLUSION = 1u, JOB_BOUNCE = 2u, JOB_REFLECT = 3u, JOB_PATH = 4u;
const float FAR_AWAY = 65000.0;

// Where a job leaves its answer. Only a path has a second, of its reflections.
void Store(ivec2 pixel, vec4 first, vec4 second) {
	if (RAY_JOB == JOB_SHADOW) imageStore(sunImage, pixel, first);
	else if (RAY_JOB == JOB_REFLECT) imageStore(mirrorImage, pixel, first);
	else imageStore(aroundImage, pixel, first);
	if (RAY_JOB == JOB_PATH) imageStore(mirrorImage, pixel, second);
}

// A ray that ran into something very bright by chance would leave a speck no
// filter can hide, so it brings no more than this.
vec3 Bounded(vec3 light) {
	if (any(isnan(light)) || any(isinf(light))) return vec3(0.0);
	float most = max(light.r, max(light.g, light.b));
	return most > job.Limits.y ? light * (job.Limits.y / most) : light;
}

vec3 Reflectance(Surface surface, float nv) {
	return max(LayerReflectance(surface.Base, sqrt(surface.Alpha), nv), vec3(1e-3));
}

// Light on its way off one layer: a ray, and whatever it runs into.
vec3 Gather(Surface surface, vec3 view, bool specular, bool aimed, out float reached) {
	reached = 0.0;
	vec3 direction = ScatterLobe(surface, view, specular, Sample(1u + PAIR_DIRECTION));
	Lobes lobes = EvaluateLobes(surface, view, direction);
	float density = specular ? lobes.SpecularDensity : lobes.DiffuseDensity;
	if (density <= 0.0) return vec3(0.0);
	vec3 carried = (specular ? lobes.Specular : lobes.Diffuse) / density;
	return Follow(
		Leave(surface, direction), direction, RAY_BOUNCE | RAY_BOUNCE_BLENDED | RAY_BOUNCE_HAZE | RAY_GROUND, carried, surface.Position,
		aimed ? density : -1.0, 1u, reached
	);
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	// Never so. Metal numbers a program's images in a row, those it names alone, so every
	// job names all three to find its own at the number the pass has it under.
	if (job.Job.x != 0u) {
		imageStore(sunImage, pixel, vec4(0.0));
		imageStore(aroundImage, pixel, vec4(0.0));
		imageStore(mirrorImage, pixel, vec4(0.0));
		return;
	}
	if (any(greaterThanEqual(pixel, ivec2(trace.Size.xy)))) return;
	ivec2 scene = ivec2(job.Job.zw), at = ScenePixel(pixel, int(job.Job.y), scene);
	float depth = texelFetch(depthImage, at, 0).r;
	vec4 packed_ = texelFetch(normalImage, at, 0);
	bool drawn = depth < job.Jitter.z && packed_.a >= 0.5 && (job.Limits.w <= 0.0 || depth < job.Limits.w);
	if (!drawn) {
		Store(pixel, vec4(0.0), vec4(0.0));
		return;
	}

	vec4 material = texelFetch(materialImage, at, 0);
	// Far off, a pixel sends its rays every other frame, and its neighbours in between.
	// Not on a smooth surface, whose picture moves by itself.
	bool rests = ((pixel.x + pixel.y + int(trace.Size.z)) & 1) != 0;
	if (rests && job.Surface.y > 0.0 && depth > job.Surface.y && material.r > 0.3) {
		Store(pixel, vec4(0.0, 0.0, 0.0, NO_RAY), vec4(0.0, 0.0, 0.0, NO_RAY));
		return;
	}
	// A surface this rough shows its bounced light in place of a reflection.
	if (RAY_JOB == JOB_REFLECT && material.r >= job.Surface.x) {
		Store(pixel, vec4(0.0, 0.0, 0.0, NO_RAY), vec4(0.0, 0.0, 0.0, NO_RAY));
		return;
	}
	material.g = SurfaceMetalness(packed_.a, material.g);
	material.a = SurfaceSpecular(packed_.a, material.a);
	// Metal has no use for its bounced light, but a thin thing beside it that no traced
	// pixel met borrows it.
	if (RAY_JOB == JOB_BOUNCE) material.g = 0.0;
	vec3 albedo = texelFetch(albedoImage, at, 0).rgb;
	vec2 screen = (vec2(at) + 0.5 - job.Jitter.xy) / vec2(scene) * 2.0 - 1.0;
	vec3 across = CameraAcross(trace.Right, trace.Up, screen), along = CameraAlong(trace.Eye, trace.Forward, across);
	vec3 view = -normalize(along);
	vec3 normal = normalize(packed_.xyz * 2.0 - 1.0);
	// The sun shines through a leaf from its far side, so its shadow is asked there.
	if (RAY_JOB == JOB_SHADOW && SurfaceLetsThrough(packed_.a) && dot(normal, trace.ToSun.xyz) < 0.0) normal = -normal;
	// The rasteriser may have drawn a coarser level than the rays meet, which is
	// off by about a pixel, so a ray starts a pixel's size above.
	vec3 position = OutOfGround(CameraStart(trace.Eye, across) + along * depth, normal) +
		normal * (CameraSpread(trace.Eye, depth) * job.Jitter.w);
	Surface surface = DrawnSurface(position, normal, view, albedo, material);
	float roughness = clamp(material.r, 0.045, 1.0);

	pixelSeed = Hash(Hash(Hash(trace.Size.w, uint(pixel.x)), uint(pixel.y)), RAY_JOB);
	float nv = max(dot(surface.Normal, view), 1e-3);
	vec3 first = vec3(0.0), second = vec3(0.0);
	float firstReached = 0.0, secondReached = 0.0;
	uint shone = 0u, shaded = 0u;
	if (job.Limits.z > 0.0) rayStepsMost = uint(job.Limits.z);
	uint count = max(trace.Counts.x, 1u);
	bool leaf = SurfaceLetsThrough(packed_.a);
	bool shadows = RAY_JOB == JOB_SHADOW;
	float mapped = shadows ? PlantsMapped(across * CameraSpread(trace.Eye, depth), depth, job.Surface.zw) : 0.0;
	for (uint ray = 0u; ray < count; ++ray) {
		sampleIndex = trace.Size.z * count + ray;
		float reached = 0.0;
		raySteps = 0u;
		raySpent = false;
		// Set again for every ray, as a path changes it on its way.
		hazeSeen = leaf ? view : vec3(0.0);
		if (shadows) {
			vec3 direction = TowardsSun(Sample(1u + PAIR_SUN));
			if (dot(surface.Normal, direction) <= 0.0) continue;
			passesPlants = Sample(1u + PAIR_PASS).x < mapped;
			if (trace.Values.w > 0.5) {
				first += 1.0;
				continue;
			}
			first += Reach(surface, direction, 1e30, reached);
			if (reached >= 0.0) firstReached += min(reached, FAR_AWAY), ++shaded;
		} else if (RAY_JOB == JOB_OCCLUSION) {
			vec3 direction = ScatterLobe(surface, view, false, Sample(1u + PAIR_DIRECTION));
			SceneHit hit;
			bool met = TraceScene(Leave(surface, direction), direction, 0.0, job.Limits.x, RAY_BOUNCE | RAY_GROUND, false, hit);
			// Fades out at its reach, where a hard end would draw a line.
			float share = met ? hit.Distance / job.Limits.x : 1.0;
			first += vec3(share * share);
			firstReached += met ? hit.Distance : job.Limits.x;
		} else if (RAY_JOB == JOB_BOUNCE) {
			Lobes aimed = DirectLobes(surface, view, 1u, AIM_EMITTER | AIM_SKY, true);
			first += Bounded(aimed.Diffuse + Gather(surface, view, false, true, reached));
			if (reached < 0.0) {
				// The way it went is not known, and to count it as dark or bright would show.
				// The frames before and the pixels around answer for it.
				Store(pixel, vec4(0.0, 0.0, 0.0, NO_RAY), vec4(0.0, 0.0, 0.0, NO_RAY));
				return;
			}
			firstReached += min(reached, FAR_AWAY);
		} else if (RAY_JOB == JOB_REFLECT) {
			// A near mirror finds its lights by itself, better than aiming does.
			bool aims = roughness > 0.2;
			vec3 light = aims ? DirectLobes(surface, view, 1u, AIM_EMITTER | AIM_SKY, true).Specular : vec3(0.0);
			if (roughness < job.Surface.x) light += Gather(surface, view, true, aims, reached);
			first += Bounded(light / Reflectance(surface, nv));
			firstReached += min(reached, FAR_AWAY);
		} else {
			// The sun has a shadow of its own, whose edge the noise of the rest would
			// have the filter wash out.
			Lobes aimed = DirectLobes(surface, view, 1u, AIM_ALL & ~AIM_SUN, true);
			// One path a ray, off the layer that matters more. A smooth surface's own
			// gets enough of them to show a clean picture.
			float specular = material.g < 0.99 ? SpecularChance(surface, nv) : 1.0;
			specular = max(specular, 0.5 * (1.0 - smoothstep(0.2, 0.5, roughness)));
			bool shines = Sample(1u + PAIR_LOBE).x < specular;
			vec3 light = Gather(surface, view, shines, true, reached) / (shines ? specular : 1.0 - specular);
			first += Bounded(aimed.Diffuse + (shines ? vec3(0.0) : light));
			second += Bounded((aimed.Specular + (shines ? light : vec3(0.0))) / Reflectance(surface, nv));
			reached = min(reached, FAR_AWAY);
			if (shines) secondReached += reached, ++shone;
			else firstReached += reached;
		}
	}
	// Below zero where no ray went, or nothing stood in its way, so nothing is known
	// of how far.
	if (shadows) firstReached = shaded > 0u ? firstReached / float(shaded) * float(count) : -float(count);
	secondReached = shone > 0u ? secondReached / float(shone) : -1.0;
	Store(pixel, vec4(first, firstReached) / float(count), vec4(second / float(count), secondReached));
}
