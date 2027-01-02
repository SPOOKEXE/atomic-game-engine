#ifndef WEATHER_VORTEX_GLSL
#define WEATHER_VORTEX_GLSL

// An analytic tornado, term for term as `scene::SampleVortex` computes it on the CPU.

// One prepared vortex, packed by `render::VortexUniformOf`.
struct VortexField {
	// Foot of the column, and 1 when anticlockwise or -1.
	vec4 CentreRotation;
	// Core radius, influence radius, top height and tightness.
	vec4 Size;
	// Peak tangential, inflow, updraft and downdraft speeds.
	vec4 Speeds;
	// Peak outflow, turbulence, pressure missing at the centre, ground friction.
	vec4 Flow;
	// Horizontal upper wind, then its direction.
	vec4 Upper;
	// Travel, and the debris density.
	vec4 TravelDebris;
	// Condensation, wall moisture, streamline scale, height of the cloud base or zero.
	vec4 Cloud;
	// Horizontal way to the top of the column, how far it snakes, and how thick a funnel out of the
	// cloud base is.
	vec4 Bend;
	// How many small whirls go round the foot, the share of the pressure drop each adds, the power of
	// core radii by which the pressure rises outward, and how high the dust goes.
	vec4 Suction;
	vec4 Phases[3];
};

struct VortexSample {
	vec3 Wind;
	float PressureDeficit;
	float Condensation;
	// The two clouds it is the greater of, under a cloud base only: the funnel, and the lump that the storm
	// cloud lets down round it, with how deep that lump is here, 0 to 1.
	float Funnel;
	float Lump;
	float Depth;
	float Debris;
	float Influence;
};

float VortexSmooth(float value) {
	float x = clamp(value, 0.0, 1.0);
	return x * x * (3.0 - 2.0 * x);
}

float VortexWave(float x, float y, vec2 phase) {
	return sin(x * 1.37 + sin(y * 0.73) + phase.x) * cos(phase.y - x * 0.29 + y * 0.53);
}

float VortexRing(float radius, float centre, float width) {
	float ratio = (radius - centre) / width;
	return exp(-ratio * ratio);
}

// Where the middle of the column is at a height above its foot, from above the foot.
vec2 VortexCentreline(VortexField field, float above) {
	float share = clamp(above / field.Size.z, 0.0, 1.0);
	float loose = field.Bend.z * 4.0 * share * (1.0 - share);
	return field.Bend.xy * (share * (2.0 - share)) +
		loose * vec2(sin(share * 9.5 - field.Phases[1].w), cos(share * 7.3 - field.Phases[2].x));
}

VortexSample SampleVortex(VortexField field, vec3 position) {
	const float PI = 3.14159265358979;
	float rotation = field.CentreRotation.w;
	vec3 offset = position - field.CentreRotation.xyz;
	float above = max(offset.y, 0.0);
	offset.xz -= VortexCentreline(field, above);
	float radius = length(offset.xz);
	vec3 radial = radius > 0.00001 ? vec3(offset.x / radius, 0.0, offset.z / radius) : vec3(1.0, 0.0, 0.0);
	vec3 tangent = vec3(-radial.z * rotation, 0.0, radial.x * rotation);
	// `pow` of zero is undefined, and at the axis the term is zero.
	float amount = 1.0 / (1.0 + pow(max(radius / field.Size.y, 1e-8), field.Size.w));
	float core = radius / field.Size.x;
	float eye = exp(-(core / 0.34) * (core / 0.34));
	float outside = 1.0 - eye;
	float height = above / field.Size.z;
	float share = min(height, 1.0);
	float column = clamp(1.0 - height * height * height, 0.0, 1.0);
	float surface = clamp(above / 18.0, 0.0, 1.0);

	float tangential = field.Speeds.x * 2.0 * core / (1.0 + core * core) * amount;
	float reach = core / 2.15;
	float inflow = field.Speeds.y * reach * exp(1.0 - reach) * amount;
	float updraft = field.Speeds.z * exp(-(core / 1.9) * (core / 1.9)) * outside * (0.22 + 0.78 * surface) * column;
	float flank = 1.0;
	if (any(notEqual(field.Upper.zw, vec2(0.0)))) {
		float downshear = clamp(dot(radial.xz, field.Upper.zw) * 0.5 + 0.5, 0.0, 1.0);
		flank = 0.08 + 0.92 * downshear * downshear;
	}
	float downdraft = field.Speeds.w * VortexRing(core, 4.2, 1.7) * amount *
		(0.35 + 0.65 * clamp((share - 0.16) / 0.56, 0.0, 1.0)) * surface * flank +
		field.Speeds.w * 0.18 * eye * clamp((above - 12.0) / 45.0, 0.0, 1.0) * column;
	float outflow = field.Flow.x * VortexRing(core, 4.2, 1.9) * amount *
		(1.0 - clamp((above - 4.0) / 34.0, 0.0, 1.0)) * flank;
	float vertical = updraft - downdraft;
	float upperOutflow = field.Speeds.z * 0.65 * VortexSmooth((share - 0.72) / 0.22) * amount * (0.35 + 0.65 * outside);
	vec3 lean = vec3(field.Upper.x, 0.0, field.Upper.y) * VortexSmooth((share - 0.18) / 0.64);

	vec3 point = position * 0.026;
	vec3 turbulence = vec3(
		VortexWave(point.z, point.y, field.Phases[0].xy),
		VortexWave(point.x + 11.0, point.z, field.Phases[0].zw),
		VortexWave(point.y, point.x - 7.0, field.Phases[1].xy));
	float ground = 1.0 - field.Flow.w * (1.0 - clamp(offset.y / 22.0, 0.0, 1.0));
	float variation = sin(position.x * 0.031 + field.Phases[1].z) * cos(position.z * 0.027 - field.Phases[1].w);
	float roll = radius * 0.075 - field.Phases[2].x + variation * 1.4;
	float rollSpeed = (field.Flow.y * amount * 1.10 + outflow * 0.65) * (1.0 - surface) * (1.0 - surface);
	float slip = VortexSmooth(above / max(field.Flow.w * 8.0, 0.05));

	// The small whirl nearest by: how near its middle this is, 0 to 1, and its own swirl.
	float suction = 0.0;
	float swirl = 0.0;
	vec3 whirl = vec3(0.0);
	if (field.Suction.x > 0.0 && field.Suction.y > 0.0) {
		float turn = 2.0 * PI / field.Suction.x;
		float first = rotation * (field.Phases[2].w - 0.5 * above / field.Size.x);
		float index = floor((atan(radial.z, radial.x) - first) / turn + 0.5);
		float number = index - field.Suction.x * floor(index / field.Suction.x);
		float angle = first + index * turn;
		vec2 way = offset.xz - vec2(cos(angle), sin(angle)) * (field.Size.x * 0.9);
		float wide = field.Size.x * 0.2;
		float apart = length(way) / wide;
		float near = 1.0 / (1.0 + apart * apart);
		suction = field.Suction.y * near * near *
			VortexSmooth(0.65 + 0.6 * sin(field.Phases[2].y * 3.0 + number * 2.4)) * (1.0 - VortexSmooth(height / 0.7));
		swirl = field.Speeds.x * suction * 2.0 * apart;
		whirl = vec3(-way.y, 0.0, way.x) * (rotation / max(apart * wide, 0.00001));
	}

	VortexSample result;
	vec3 horizontal = (tangent * tangential - radial * inflow + whirl * swirl) * ground +
		radial * (outflow + sin(roll) * cos(surface * PI) * rollSpeed + upperOutflow);
	result.Wind = horizontal * slip + vec3(0.0, vertical - cos(roll) * sin(surface * PI) * rollSpeed * 1.25, 0.0) +
		lean + turbulence * (field.Flow.y * amount * (0.12 + 0.88 * outside)) + field.TravelDebris.xyz;
	result.Influence = amount * (1.0 - clamp((height - 1.0) * 4.0, 0.0, 1.0));
	result.PressureDeficit = field.Flow.z * (exp(-(core / 1.25) * (core / 1.25)) + suction) * result.Influence;
	float destructive = tangential * tangential + inflow * inflow + swirl * swirl;
	result.Debris = field.TravelDebris.w * clamp(destructive / 3600.0, 0.0, 1.0) *
		max(exp(-above / field.Suction.w), clamp(suction * 2.0, 0.0, 1.0) * exp(-above / (field.Suction.w * 3.0)));

	result.Condensation = 0.0;
	result.Funnel = 0.0;
	result.Lump = 0.0;
	result.Depth = 0.0;
	if (offset.y < 0.0 || height > 1.16) return result;
	float streamlines = clamp((inflow + max(vertical, 0.0) * 0.75 + tangential * 0.18) * field.Cloud.z, 0.0, 1.0);
	float shape = 0.32 + streamlines * 0.78;
	float around = radius > 0.00001 ? atan(offset.z, offset.x) : 0.0;
	float bands = 0.81 + 0.19 * sin(around * 5.0 * rotation + core * 1.45 - share * 5.2 - field.Phases[2].z * rotation);
	float cells = 0.82 + 0.18 * sin(offset.x * 0.043 + offset.y * 0.029 - offset.z * 0.037 + field.Phases[2].y);
	if (field.Cloud.w > 0.0) {
		// Air condenses where the flow has taken as much pressure out of it as the way up to the cloud
		// base would. A tip of it reaches far under the cloud, and near the cloud a wide cone does.
		float missing = field.Flow.z * (1.0 / (1.0 + pow(max(core, 1e-8), field.Suction.z)) + suction);
		float needed = max(field.Cloud.w - above, 0.0) * 0.12;
		float funnel = VortexSmooth((missing - needed) / 4.0) * (1.0 - VortexSmooth((core - 2.6) / 1.9)) *
			clamp((1.16 - height) / 0.16, 0.0, 1.0) * field.Bend.w;
		// Round it the cloud sinks as one lump, deepest over the funnel and thin at its rim.
		result.Depth = clamp(field.Cloud.y * 1.5, 0.0, 1.0) * (1.0 - VortexSmooth(radius / (field.Size.y * 0.95)));
		float sunk = field.Cloud.w * 0.36 * result.Depth;
		float wall = clamp((above - field.Cloud.w + sunk) / clamp(sunk, 1.0, 60.0), 0.0, 1.0) * clamp(sunk / 25.0, 0.0, 1.0) *
			field.Bend.w * clamp((1.16 - height) / 0.16, 0.0, 1.0);
		result.Funnel = clamp(funnel * bands * cells, 0.0, 1.0);
		result.Lump = clamp(wall, 0.0, 1.0);
		result.Condensation = max(result.Funnel, result.Lump);
		return result;
	}
	float funnel = clamp(field.Cloud.x * updraft, 0.0, 1.0) * (1.0 - clamp((share - 0.78) / 0.24, 0.0, 1.0)) *
		(shape + 0.06);
	float wall = field.Cloud.y * VortexRing(core, 1.8, 1.7) * VortexRing(share, 0.24, 0.22) * shape;
	result.Condensation = clamp(max(funnel, wall) * bands * cells, 0.0, 1.0);
	return result;
}

#endif
