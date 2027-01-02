// Adds this frame's rays to what the frames before found (R08), the first half of
// the denoiser. Schied et al., "Spatiotemporal Variance-Guided Filtering": a
// pixel follows its surface back to the last frame, averages with it, and keeps
// how much the average still varies for `ray-filter.comp` to filter by.
//
// Three things keep an old picture from trailing behind a new one: a history that
// belongs to another surface is dropped, one the pixels around no longer agree with
// is pulled to them, and where the light itself changes by less than its noise, two
// averages that remember for longer and for shorter drift apart and say so.

#include "camera-rays.glsl"
#include "ray-guide.glsl"
#include "ray-signal.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = 0) uniform sampler2D lightImage;
layout(set = 0, binding = 1) uniform sampler2D guideImage;
layout(set = 0, binding = 2) uniform sampler2D guideBefore;
layout(set = 0, binding = 3) uniform sampler2D velocityImage;
layout(set = 0, binding = 4) uniform sampler2D lightBefore;
layout(set = 0, binding = 5) uniform sampler2D momentsBefore;
layout(set = 1, binding = 0, RAY_SIGNAL_FORMAT) uniform writeonly image2D light;
layout(set = 1, binding = 1, RAY_SIGNAL_FORMAT) uniform writeonly image2D moments;
#ifndef RAY_SHADOW
// The light of the pixels around, warm and cold: xy over the last few frames, and zw
// over as many as the history has.
layout(set = 0, binding = 6) uniform sampler2D trendBefore;
layout(set = 1, binding = 2, rgba16f) uniform writeonly image2D trend;
#endif

layout(set = 2, binding = 0) uniform AccumulateValues {
	mat4 PreviousViewProjection;
	vec4 Eye, Right, Up, Forward;
	vec4 PreviousDepth; // a point's distance from the last camera is its dot with this
	vec4 PreviousEye;	// where that camera stood
	ivec4 Size;			// the traced image, then the scene
	vec4 Values;		// x scale, y one when the last frame holds, z most frames, w how far history may stray
	// x one for reflections, y most frames while the pixel moves over the image, z
	// most while it does not, w one when rare bright rays bring the light
	vec4 Kind;
	// x one when the signal has a trend, y one when the velocity is of what lies behind these
	// surfaces, which are then followed by the camera's motion alone
	vec4 Trend;
} values;

float Luminance(vec3 colour) {
	return dot(colour, vec3(0.2126, 0.7152, 0.0722));
}

// The warm and the cold part of a colour, so that a change of colour alone shows.
vec2 Tones(vec3 colour) {
	return vec2(colour.r, colour.b) + 0.5 * colour.g;
}

// Whether two distances light came are to the same thing.
bool SameReach(float a, float b, float slack) {
	return max(a, b) <= 1.25 * min(a, b) + slack;
}

struct History {
	vec3 Light;
	vec3 Moments; // and the frames in them
	float Reached;
	float Weight;
	vec4 Trend;
};
const History NOTHING = History(vec3(0.0), vec3(0.0), 0.0, 0.0, vec4(0.0));

// What the last frame held at a traced position, from the pixels around it that
// were the same surface.
//
// @param around Whether one from the ring around those will do. A pixel on an edge sees
//               one side and then the other as the picture jitters, and would start over
//               every time.
// @param reach How far off the thing is that a mirror shows here, for only pixels that showed
//              it to count, or 0 for any.
History Recall(vec2 position, vec3 normal, float roughness, float distance, float slack, bool around, float reach) {
	const ivec2 ring[12] = ivec2[12](
		ivec2(-1, 0), ivec2(-1, 1), ivec2(2, 0), ivec2(2, 1), ivec2(0, -1), ivec2(1, -1), ivec2(0, 2), ivec2(1, 2),
		ivec2(-1, -1), ivec2(2, -1), ivec2(-1, 2), ivec2(2, 2)
	);
	History found = NOTHING;
	vec2 low = floor(position), part = position - low;
	for (int index = 0; index < (around ? 16 : 4); ++index) {
		if (index == 4 && found.Weight >= 0.05) break;
		ivec2 step = index < 4 ? ivec2(index & 1, index >> 1) : ring[index - 4], at = ivec2(low) + step;
		if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, values.Size.xy))) continue;
		vec4 guide = texelFetch(guideBefore, at, 0);
		if (guide.w <= 0.0 || abs(guide.w - distance) > slack) continue;
		if (dot(UnfoldNormal(guide.xy), normal) < 0.85) continue;
		if (values.Kind.x > 0.5 && abs(guide.z - roughness) > 0.15) continue;
		vec4 moment = UnpackMoments(texelFetch(momentsBefore, at, 0));
		if (reach > 0.0 && !SameReach(moment.w, reach, slack)) continue;
		vec2 sides = mix(1.0 - part, part, vec2(step));
		float weight = index < 4 ? sides.x * sides.y : 0.1;
		found.Light += texelFetch(lightBefore, at, 0).rgb * weight;
		found.Moments += moment.xyz * weight;
		found.Reached += moment.w * weight;
#ifndef RAY_SHADOW
		if (values.Trend.x > 0.5) found.Trend += texelFetch(trendBefore, at, 0) * weight;
#endif
		found.Weight += weight;
	}
	if (found.Weight < 0.05) return NOTHING;
	found.Light /= found.Weight;
	found.Moments /= found.Weight;
	found.Reached /= found.Weight;
	found.Trend /= found.Weight;
	return found;
}

vec2 Projected(vec3 world, out bool seen) {
	vec4 clip = values.PreviousViewProjection * vec4(world, 1.0);
	seen = clip.w > 1e-5;
	return vec2(clip.x, -clip.y) / max(clip.w, 1e-5) * 0.5 + 0.5;
}

// The way through the middle of a traced pixel, one further along the camera's axis.
vec3 Along(ivec2 pixel, out vec3 across) {
	vec2 uv = (vec2(ScenePixel(pixel, int(values.Values.x), values.Size.zw)) + 0.5) / vec2(values.Size.zw);
	across = CameraAcross(values.Right, values.Up, uv * 2.0 - 1.0);
	return CameraAlong(values.Eye, values.Forward, across);
}

#ifndef RAY_SHADOW
// A mirror's surface around a place, as a bowl: its normal, two axes in it, and how the normal
// turns along them for a step along them.
struct Bowl {
	vec3 Place, Normal, Right, Up;
	mat2 Turns;
};

void BowlAt(Bowl bowl, vec2 step, out vec3 place, out vec3 normal) {
	vec2 turn = bowl.Turns * step;
	place = bowl.Place + bowl.Right * step.x + bowl.Up * step.y - bowl.Normal * (0.5 * dot(step, turn));
	normal = normalize(bowl.Normal + bowl.Right * turn.x + bowl.Up * turn.y);
}

// Where on a mirror the last camera saw what this one sees at the middle of it. It is not where
// the mirror itself was, nor, on a bent one, where the thing would be if it stood behind the
// glass: a ball shows the world small and close, so its picture hardly moves.
//
// The place is the one whose normal halves the angle between the camera and the thing, found by
// Newton's way. Two steps are enough on a ball that a camera runs past.
//
// @return False where the mirror is bent so that no one place is the answer.
bool SeenBefore(Bowl bowl, vec3 thing, out vec3 place, out vec3 normal) {
	vec2 step = vec2(0.0);
	BowlAt(bowl, step, place, normal);
	for (int turn = 0; turn < 2; ++turn) {
		vec3 eye = values.Eye.w > 0.5 ? values.PreviousEye.xyz - place : -values.PreviousDepth.xyz, off = thing - place;
		float eyeFar = max(length(eye), 1e-4), offFar = max(length(off), 1e-4);
		eye /= eyeFar;
		off /= offFar;
		vec3 middle = eye + off;
		float facing = dot(middle, normal);
		vec3 wrong = middle - normal * facing;
		vec2 a = vec2(dot(eye, bowl.Right), dot(eye, bowl.Up)), b = vec2(dot(off, bowl.Right), dot(off, bowl.Up));
		// Parallel rays come from no nearer when the place moves.
		mat2 slope = (mat2(1.0) - outerProduct(a, a)) * (values.Eye.w / eyeFar) + (mat2(1.0) - outerProduct(b, b)) / offFar + facing * bowl.Turns;
		float size = abs(slope[0][0]) + abs(slope[1][1]) + abs(slope[0][1]);
		if (abs(determinant(slope)) <= 1e-4 * size * size) return false;
		step += inverse(slope) * vec2(dot(wrong, bowl.Right), dot(wrong, bowl.Up));
		BowlAt(bowl, step, place, normal);
	}
	return true;
}
#endif

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, values.Size.xy))) return;
	vec4 guide = texelFetch(guideImage, pixel, 0);
	if (guide.w <= 0.0) {
		imageStore(light, pixel, vec4(0.0));
		imageStore(moments, pixel, vec4(0.0));
		return;
	}
	vec3 normal = UnfoldNormal(guide.xy);
	float sharp = values.Kind.x > 0.5 ? 1.0 - smoothstep(0.15, 0.5, ShownRoughness(guide.z)) : 1.0;
	vec4 here = texelFetch(lightImage, pixel, 0);

	// What the pixels around found on the same surface.
	vec3 sum = vec3(0.0), squares = vec3(0.0);
	bool sent = here.a > NO_RAY;
	float apartMost = CameraSlack(values.Eye, values.Up, guide.w, 0.1);
	float weights = 0.0, slope = 0.0, brightest = 0.0, near = 0.0, nears = 0.0;
	// The brightest of them, this one too, and how bright the next one is.
	vec3 speck = vec3(0.0);
	float first = 0.0, second = 0.0;
	// A mirror that sends its rays one way each. What two of its pixels show may be two things,
	// and light on one says nothing of the other.
	bool exact = values.Kind.x > 0.5 && SeenByReach(guide.z) && here.a > 0.0;
	float reachSlack = CameraSlack(values.Eye, values.Up, guide.w, 0.005);
	vec3 across, along = Along(pixel, across);
#ifndef RAY_SHADOW
	// The mirror's bend is the one its pixels' normals fit best. Glass shows what is behind it,
	// which bends by other laws, and is followed as if it were flat.
	bool bends = values.Kind.x > 0.5 && values.Trend.y < 0.5 && SkinRoughness(guide.z) < 0.4;
	vec3 centre = across * (1.0 - values.Eye.w) + along * guide.w;
	vec3 right = normalize(abs(normal.y) < 0.9 ? vec3(normal.z, 0.0, -normal.x) : vec3(0.0, -normal.z, normal.y)), up = cross(normal, right);
	mat2 steps = mat2(0.0), turns = mat2(0.0);
#endif
	for (int y = -2; y <= 2; ++y)
		for (int x = -2; x <= 2; ++x) {
			ivec2 at = clamp(pixel + ivec2(x, y), ivec2(0), values.Size.xy - 1);
			vec4 other = texelFetch(guideImage, at, 0);
			if (other.w <= 0.0) continue;
			float apart = abs(other.w - guide.w);
			if (abs(x) + abs(y) == 1) slope = max(slope, min(apart, apartMost));
			vec3 facing = UnfoldNormal(other.xy);
			if (apart > apartMost || dot(facing, normal) < 0.85) continue;
#ifndef RAY_SHADOW
			if (bends) {
				vec3 aside, way = Along(at, aside), gone = aside * (1.0 - values.Eye.w) + way * other.w - centre, turned = facing - normal;
				vec2 flatly = vec2(dot(gone, right), dot(gone, up));
				steps += outerProduct(flatly, flatly);
				turns += outerProduct(vec2(dot(turned, right), dot(turned, up)), flatly);
			}
#endif
			vec4 tap = texelFetch(lightImage, at, 0);
			if (tap.a <= NO_RAY || (exact && !SameReach(tap.a, here.a, reachSlack))) continue;
			vec3 seen = tap.rgb;
			if (tap.a >= 0.0) near += tap.a, nears += 1.0;
			float shines = Luminance(seen);
			if (x != 0 || y != 0) brightest = max(brightest, shines);
			second = max(second, min(first, shines));
			if (shines > first) first = shines, speck = seen;
			sum += seen;
			squares += seen * seen;
			weights += 1.0;
		}
	// A pixel that found nothing in a ray's way goes by the ones around it.
	if (here.a < 0.0 && nears > 0.0) here.a = near / nears;

	History before = NOTHING;
	// Each frame of a moving pixel blurs its history a little more, so what has
	// sharp edges keeps fewer of them.
	float most = values.Kind.z;
	if (values.Values.y > 0.5) {
		ivec2 at = ScenePixel(pixel, int(values.Values.x), values.Size.zw);
		vec2 scene = vec2(values.Size.zw), uv = (vec2(at) + 0.5) / scene;
		vec3 world = CameraStart(values.Eye, across) + along * guide.w;
		float distance = dot(values.PreviousDepth, vec4(world, 1.0));
		bool seen;
		vec2 still = Projected(world, seen);
		vec2 moved = values.Trend.y > 0.5 && seen ? still : uv - texelFetch(velocityImage, at, 0).xy;
		if (length((moved - uv) * scene) > 0.05) most = min(most, mix(values.Values.z, values.Kind.y, sharp));
		// A surface that moved by itself may have come nearer by some amount no one
		// wrote down.
		bool moves = !seen || length((still - moved) * scene) > 0.75;
		float slack = CameraSlack(values.Eye, values.Up, guide.w, 0.005) + 2.0 * slope + (moves ? apartMost : 0.0);
		bool follows = values.Kind.x > 0.5 && !moves && SkinRoughness(guide.z) < 0.4 && here.a > 0.0;
		// Where the surface itself was, a mirror showed something else.
		if (!exact || !follows)
			before = Recall(TracedPosition(moved * scene, values.Values.x), normal, guide.z, distance, slack, exact || (values.Kind.w > 0.5 && values.Kind.x < 0.5), exact ? here.a : 0.0);
		if (follows) {
			// What glass shows moves as if it stood behind the glass.
			vec3 place = world + normalize(along) * here.a, facing = normal;
			float depth = distance, reach = 0.0;
			bool known = true;
#ifndef RAY_SHADOW
			if (bends) {
				float spread = steps[0][0] + steps[1][1];
				steps += mat2(1e-4 * spread + 1e-12);
				turns = turns * inverse(steps);
				turns = 0.5 * (turns + transpose(turns));
				vec3 thing = world + reflect(normalize(along), normal) * here.a;
				known = SeenBefore(Bowl(world, normal, right, up, turns), thing, place, facing);
				depth = dot(values.PreviousDepth, vec4(place, 1.0));
				if (exact) reach = length(thing - place);
			}
#endif
			vec2 shown = Projected(place, seen);
			if (known && seen) {
				History behind = Recall(TracedPosition(shown * scene, values.Values.x), facing, guide.z, depth, slack + 0.2 * apartMost, exact, reach);
				float share = 1.0 - smoothstep(0.15, 0.4, SkinRoughness(guide.z));
				if (behind.Weight > 0.0) {
					if (before.Weight <= 0.0) share = 1.0;
					before.Light = mix(before.Light, behind.Light, share);
					before.Moments = mix(before.Moments, behind.Moments, share);
					before.Reached = mix(before.Reached, behind.Reached, share);
					before.Weight = 1.0;
				}
			}
		}
	}

	// One that sent none stays as it was, and a new one is as the pixels around it.
	if (!sent && weights > 0.0) here.rgb = sum / weights;
	weights = max(weights, 1.0);
	// One that found nothing this time goes by what it knows.
	if (here.a < 0.0) here.a = before.Reached;
	// How much this pixel's light was seen to vary. The pixels around are often all
	// dark where a rare ray brings most of the light, and only this remembers it.
	float swings = values.Kind.w > 0.5 && before.Weight > 0.0 && before.Moments.z >= 4.0
		? sqrt(max(before.Moments.y - before.Moments.x * before.Moments.x, 0.0)) : 0.0;
	// In a near mirror it varied as things went by, and to hold on to what was there before
	// draws them where they were.
	if (values.Kind.x > 0.5) swings *= 1.0 - sharp;
	// A speck brighter than all around it and than it ever was is one lucky ray.
	float usual = swings > 0.0 ? before.Moments.x + 4.0 * swings : 0.0;
	float bright = Luminance(here.rgb), bound = max(brightest, usual);
	if (sent && weights > 4.0 && bright > bound) {
		sum -= here.rgb;
		squares -= here.rgb * here.rgb;
		here.rgb *= bound / bright;
		sum += here.rgb;
		squares += here.rgb * here.rgb;
		bright = bound;
	}
	// What a speck loses is shared by the pixels that have it around them. It is most of the light
	// in a room lit through a small opening. A mirror's picture is too sharp to take it.
	float held = max(second, usual);
	if (sent && !exact && weights > 4.0 && first > held) {
		vec3 rest = speck * ((1.0 - held / first) / weights);
		here.rgb += rest;
		bright += Luminance(rest);
	}
	vec3 mean = sum / weights, spread = sqrt(max(squares / weights - mean * mean, vec3(0.0)));

	float frames = before.Weight > 0.0 ? min(before.Moments.z + (sent ? 1.0 : 0.0), most) : 1.0;
#ifndef RAY_SHADOW
	if (values.Trend.x > 0.5) {
		// Frames the short average goes back, and that are left of a history that is over.
		const float SHORT = 8.0, LEFT = 4.0;
		// How many times what chance does, and what part of the light, a change is.
		const float SURE = 2.5, SEEN = 0.04;
		vec2 tones = Tones(mean);
		vec4 drift = before.Weight > 0.0 ? before.Trend : tones.xyxy;
		if (sent && before.Weight > 0.0) {
			drift.xy = mix(drift.xy, tones, 1.0 / min(frames, SHORT));
			drift.zw = mix(drift.zw, tones, 1.0 / frames);
		}
		if (frames > SHORT) {
			// Beyond what chance moves the short one by, and beyond what can be seen. An
			// average that forgets like this one is worth twice the frames it goes back.
			vec2 chance = max(Tones(spread), vec2(swings)) / sqrt(weights * 2.0 * SHORT);
			vec2 apart = abs(drift.xy - drift.zw) / (SURE * chance + SEEN * drift.zw + 1e-4);
			float over = smoothstep(0.75, 1.5, max(apart.x, apart.y));
			vec2 grown = clamp(drift.xy / max(drift.zw, vec2(1e-4)), 0.1, 4.0);
			vec3 light = mix(vec3(1.0), vec3(grown.x, 0.5 * (grown.x + grown.y), grown.y), over);
			before.Light *= light;
			before.Moments.xy *= vec2(light.g, light.g * light.g);
			frames = mix(frames, LEFT, over);
			drift.zw = mix(drift.zw, drift.xy, over);
		}
		imageStore(trend, pixel, Fair(drift, uvec2(pixel) + 8192u));
	}
#endif
	float share = 1.0 / frames;
	if (before.Weight > 0.0) {
		vec3 reach = max(spread, vec3(swings)) * values.Values.w + 0.01 * mean + 1e-4;
		vec3 kept = clamp(before.Light, mean - reach, mean + reach);
		// History that had to be pulled a long way counts for less.
		float pulled = Luminance(abs(kept - before.Light)) / max(Luminance(before.Light) + Luminance(mean), 1e-4);
		frames = max(frames * (1.0 - clamp(pulled * 2.0, 0.0, 0.75)), 1.0);
		share = sent ? 1.0 / frames : 0.0;
		before.Light = kept;
	}
	vec2 moment = mix(before.Moments.xy, vec2(bright, bright * bright), share);
	// A pixel on the edge of a thing in a mirror shows it one frame and what is past it the
	// next, and a distance between the two would be to neither.
	float reached = exact ? here.a : mix(before.Reached, here.a, share);
	vec3 shown = mix(before.Light, here.rgb, share);
	float around = Luminance(spread);
	// Too few frames say little of how much they vary, so the pixels around do.
	float varies = max(moment.y - moment.x * moment.x, 0.0);
	varies = mix(around * around, varies, clamp((frames - 2.0) / 4.0, 0.0, 1.0)) / frames;
	imageStore(light, pixel, PackLight(vec4(shown, varies), uvec2(pixel)));
	imageStore(moments, pixel, PackMoments(vec4(moment, frames, reached), uvec2(pixel) + 4096u));
}
