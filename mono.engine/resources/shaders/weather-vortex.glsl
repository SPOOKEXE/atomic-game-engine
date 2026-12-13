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
	// Condensation, wall moisture, streamline scale.
	vec4 Cloud;
	vec4 Phases[3];
};

struct VortexSample {
	vec3 Wind;
	float PressureDeficit;
	float Condensation;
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

VortexSample SampleVortex(VortexField field, vec3 position) {
	const float PI = 3.14159265358979;
	float rotation = field.CentreRotation.w;
	vec3 offset = position - field.CentreRotation.xyz;
	float radius = length(offset.xz);
	vec3 radial = radius > 0.00001 ? vec3(offset.x / radius, 0.0, offset.z / radius) : vec3(1.0, 0.0, 0.0);
	vec3 tangent = vec3(-radial.z * rotation, 0.0, radial.x * rotation);
	// `pow` of zero is undefined, and at the axis the term is zero.
	float amount = 1.0 / (1.0 + pow(max(radius / field.Size.y, 1e-8), field.Size.w));
	float core = radius / field.Size.x;
	float eye = exp(-(core / 0.34) * (core / 0.34));
	float outside = 1.0 - eye;
	float above = max(offset.y, 0.0);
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

	VortexSample result;
	vec3 horizontal = (tangent * tangential - radial * inflow) * ground +
		radial * (outflow + sin(roll) * cos(surface * PI) * rollSpeed + upperOutflow);
	result.Wind = horizontal * slip + vec3(0.0, vertical - cos(roll) * sin(surface * PI) * rollSpeed * 1.25, 0.0) +
		lean + turbulence * (field.Flow.y * amount * (0.12 + 0.88 * outside)) + field.TravelDebris.xyz;
	result.Influence = amount * (1.0 - clamp((height - 1.0) * 4.0, 0.0, 1.0));
	result.PressureDeficit = field.Flow.z * exp(-(core / 1.25) * (core / 1.25)) * result.Influence;
	float destructive = tangential * tangential + inflow * inflow;
	result.Debris = field.TravelDebris.w * clamp(destructive / 3600.0, 0.0, 1.0) * exp(-above / (field.Size.z * 0.06));

	result.Condensation = 0.0;
	if (offset.y < 0.0 || height > 1.16) return result;
	float streamlines = clamp((inflow + max(vertical, 0.0) * 0.75 + tangential * 0.18) * field.Cloud.z, 0.0, 1.0);
	float shape = 0.32 + streamlines * 0.78;
	float funnel = clamp(field.Cloud.x * updraft, 0.0, 1.0) * (1.0 - clamp((share - 0.78) / 0.24, 0.0, 1.0)) *
		(shape + 0.06);
	float wall = field.Cloud.y * VortexRing(core, 1.8, 1.7) * VortexRing(share, 0.24, 0.22) * shape;
	float around = radius > 0.00001 ? atan(offset.z, offset.x) : 0.0;
	float bands = 0.81 + 0.19 * sin(around * 5.0 * rotation + core * 1.45 - share * 5.2 - field.Phases[2].z * rotation);
	float cells = 0.82 + 0.18 * sin(offset.x * 0.043 + offset.y * 0.029 - offset.z * 0.037 + field.Phases[2].y);
	result.Condensation = clamp(max(funnel, wall) * bands * cells, 0.0, 1.0);
	return result;
}

#endif
