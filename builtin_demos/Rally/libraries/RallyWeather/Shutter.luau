--!strict
-- What an open shutter does to the picture: every pixel is smeared along the way its place in the world went over the
-- screen since the shutter opened. That way is reckoned from the pixel's depth and from where the eye was then.
--
-- The car goes with the camera, so all that lies in its box stays sharp: seen from the seat that is the cabin and the
-- bonnet, from behind the whole car.
--
-- It is drawn in two parts, and each pixel belongs to one. The ground round the car comes before the spray, or the spray
-- would be smeared along with the road under it into a grey fog. All else comes after the sky and the haze, which are laid
-- over the solid things later than the ground's turn and would cut each smear off at its outline.

return [[
#pragma parameter vec3 back = 0, 0, 0
#pragma parameter vec3 swing = 0, 0, 0
#pragma parameter vec3 seat = 0, 0, 0
#pragma parameter vec3 facing = 0, 0, 0
#pragma parameter float ground = 0

// Pixels from tap to tap along a smear, and how many taps there are at most. The upscaler keeps no history where this pass
// has drawn, so nothing would even out a grain later. Taps this close need none: they stand alike in every pixel.
const float APART = 1.0;
const int MOST_TAPS = 36;
// How often a pixel looks round itself for something that rushes past.
const int LOOKS = 6;
// The longest smear, as a share of the picture's height.
const float LONGEST = 0.048;
// How many pixels wide a smear is made, by taps that lie on its two sides by turns. A line one pixel wide leaves the wood
// combed; taps strewn further to the sides draw every bright gap between twigs as a zigzag of its own.
const float FRAY = 0.8;
// How much more a slow thing in front may count than a tap: it is met by fewer taps, though it stood there as long.
const float STOOD = 8.0;
// Metres to the closest twigs beside the road.
const float CLOSE = 5.0;
// The car's box from its origin on the ground, door mirrors and wing included.
const vec3 LOW = vec3(-0.95, 0.1, -2.12), HIGH = vec3(0.95, 1.65, 2.14);
// The road under the car is held still only between the wheels. Sharp grain behind the bumper beside smeared tar would
// stand out as a patch.
const vec2 SHADE = vec2(0.7, 1.5);
// What counts as the ground round the car: lower than this over its wheels and closer than this, metres.
const float LOW_GROUND = 0.4, NEAR_GROUND = 30.0;

vec3 Turned(vec3 v, vec3 q) {
	float w = sqrt(max(1.0 - dot(q, q), 0.0));
	vec3 twice = 2.0 * cross(q, v);
	return v + w * twice + cross(q, twice);
}

// What a pixel shows, in the camera's own directions, metres.
vec3 Place(vec2 uv, float depth) {
	return vec3(vec2(uv.x - 0.5, 0.5 - uv.y) * lighting.Target.xy / lighting.View.y, -1.0) * depth;
}

// Metres from a place to the car's box, 0 inside. `calm` is how far the place is from what the car keeps still.
float FromCar(vec3 place, out float calm) {
	vec3 at = seat + Turned(place, facing);
	float off = length(max(max(LOW - at, at - HIGH), vec3(0.0)));
	calm = at.y < 0.1 ? length(max(abs(at.xz) - SHADE, vec2(0.0))) + 0.02 : off;
	return off;
}

// Pixels a place went over the screen while the shutter was open, with x to the right and y down. Beside the car the
// smear dies away, or the car's shadow and its picture in the wet road would run out from under it.
vec2 Way(vec3 place, out bool car) {
	float calm, off = FromCar(place, calm);
	car = off <= 0.0;
	if (car) return vec2(0.0);
	vec3 was = back + Turned(place, swing);
	vec2 went = (place.xy / -place.z - was.xy / max(-was.z, 0.25)) * vec2(1.0, -1.0) * lighting.View.y;
	float most = LONGEST * lighting.Target.y, long_ = length(went);
	return went * min(1.0, most / max(long_, 1e-3)) * smoothstep(0.0, 0.35, calm);
}

// The depth of one pixel. Blended between a twig and the sky it would be that of a thing which stands nowhere.
float Solid(vec2 uv) {
	return max(Depth((floor(uv * lighting.Target.xy) + 0.5) * lighting.Target.zw), 0.05);
}

vec4 Pass(PassInput i) {
	float depth = max(i.Depth, 0.05);
	bool car, other;
	vec3 place = Place(i.UV, depth), at = seat + Turned(place, facing);
	bool low = at.y < LOW_GROUND && dot(at.xz, at.xz) < NEAR_GROUND * NEAR_GROUND;
	if (low != (ground > 0.5)) return vec4(0.0);
	vec2 own = Way(place, car);
	if (car) return vec4(0.0);

	// A bush that rushes past also covers what stands still beside it: the fastest smear near by leads the taps. It is
	// looked for only along the way that something close would take here.
	vec2 lead = own;
	vec2 close = Way(Place(i.UV, min(depth, CLOSE)), other);
	for (int k = 0; k < LOOKS; ++k) {
		vec2 uv = i.UV + close * ((float(k) + 0.5) / float(LOOKS) - 0.5) * lighting.Target.zw;
		vec2 way = Way(Place(uv, Solid(uv)), other);
		if (dot(way, way) > dot(lead, lead)) lead = way;
	}
	float longest = length(lead);
	if (longest < 0.4) return vec4(0.0);

	vec3 here = Colour(i.UV).rgb, front = vec3(0.0), behind = vec3(0.0);
	float whole = 0.0, covered = 0.0, held = 0.0, unused;
	// What leads may be the pixel's own surface, and that may stand still: each spares reads.
	bool leads = lead == own, still = dot(own, own) < 0.25;
	// See `FRAY`.
	vec2 aside = vec2(-lead.y, lead.x) / longest * min(longest * 0.16, FRAY) * lighting.Target.zw;
	int taps = clamp(int(longest / APART), 8, MOST_TAPS);
	for (int k = 0; k < taps; ++k) {
		float share = (float(k) + 0.5) / float(taps) - 0.5;
		// The shutter takes its time to open and to close, so a smear has no hard ends.
		float open = 1.0 - smoothstep(0.28, 0.5, abs(share));
		vec2 hair = aside * ((k & 1) == 0 ? 0.5 : -0.5);
		whole += open;
		// Something nearer, whose own smear reaches this pixel, stood before it for this part of the time.
		vec2 uv = i.UV + lead * share * lighting.Target.zw + hair;
		float there = Solid(uv);
		vec2 way = Way(Place(uv, there), other);
		float goes = max(length(way), 1e-3), from = abs(share) * longest / goes;
		if (!other && there < depth * 0.95 && from < 0.5) {
			float stood = (1.0 - smoothstep(0.28, 0.5, from)) * min(longest / goes, STOOD);
			front += Colour(uv).rgb * stood;
			covered += stood;
			continue;
		}
		if (still) continue;
		// Else the pixel's own surface went by, or what it uncovered. Never a nearer thing: its colour, taken for the sky
		// beside it, would leave its sharp outline standing in the smear. The car lends no colour either.
		if (!leads) {
			uv = i.UV + own * share * lighting.Target.zw + hair;
			there = Solid(uv);
		}
		if (there < depth * 0.95 || FromCar(Place(uv, there), unused) <= 0.0) continue;
		behind += Colour(uv).rgb * open;
		held += open;
	}
	front *= min(whole / max(covered, 1e-3), 1.0);
	vec3 sum = front + max(whole - covered, 0.0) * (held > 0.0 ? behind / held : here);
	return vec4(sum / whole, smoothstep(0.4, 1.2, longest));
}
]]
