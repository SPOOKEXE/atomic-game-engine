#version 450
#extension GL_GOOGLE_include_directive : require

// A billboard, expanded from the vertex index rather than from a vertex buffer.
//
// **No quad geometry is bound at all.** Four corners of a unit square are two bit
// tests, and a vertex fetch is a memory access - at half a million particles the
// difference is half a million cache lines that are never read. `gl_VertexIndex`
// runs 0..3 and the draw is a triangle strip, so one instance is four vertices
// and no index buffer either.
//
// Slot 0 is the per-instance particle. There is no slot 1.

layout(location = 0) in vec3 inPosition;

// Width and height, each 16 bits over a 64-metre ceiling. Unpacked here rather
// than uploaded as floats, because four bytes across half a million particles is
// two megabytes a frame.
layout(location = 1) in uint inSize;

// Rotation in the low 16 bits as a turn over 65536, or the packed direction of the
// velocity when the quad follows it; flipbook cell in the high 16.
layout(location = 2) in uint inRotationAndCell;

layout(location = 3) in uint inColour;

// What the colour is multiplied by: more than one is brighter than white.
layout(location = 4) in float inGlow;

layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;

	// The camera's own axes in world space, so a facing quad is two adds rather
	// than an inverse per particle.
	vec4 CameraRight;
	// w: how many times as wide as its particle a quad is, so that its halo fits.
	vec4 CameraUp;
	vec4 CameraForward;

	// x: how many cells the flipbook has on each side, as a float so the divide
	// is one multiply. y: how many metres nearer to the camera it is drawn. z: the
	// `effects::ParticleOrientation`. w: the share of all particles that is
	// thinned out.
	vec4 Options;

	// xyz: where the camera is. w: how many pixels high a metre is where `w` is one, or 0
	// for a picture whose particles may be smaller than a pixel.
	vec4 Eye;
	// xyz: the way up at the camera.
	vec4 WorldUp;
} frame;

layout(location = 0) out vec2 outTexCoord;
layout(location = 1) out vec4 outColour;
layout(location = 2) out vec3 outWorldPosition;
// xy: where on the quad this is, in halves of the particle's own picture, so 1 is its edge.
// z: the same at the edge of the quad, which is further out if there is a halo.
layout(location = 3) out vec3 outAround;

#include "particle-direction.glsl"
#include "particle-thinning.glsl"
#include "nearer.glsl"

void main() {
	// **The corner comes out of the index, not out of a buffer.** Bit 0 is the
	// right edge and bit 1 is the top, which walks 0,1,2,3 as bottom-left,
	// bottom-right, top-left, top-right - the winding a triangle strip wants.
	vec2 corner = vec2(
		(gl_VertexIndex & 1) == 0 ? -0.5 : 0.5,
		(gl_VertexIndex & 2) == 0 ? -0.5 : 0.5
	);

	// 64 metres over 65535, matching `PackParticleSize`. Spelled as the constant
	// rather than passed in, because a mismatch between the two would be a scene
	// where every particle is the wrong size by a fixed factor - which reads as
	// an authoring mistake rather than as a shader one.
	const float SIZE_SCALE = 64.0 / 65535.0;
	vec2 size = vec2(float(inSize & 0xFFFFu), float(inSize >> 16)) * SIZE_SCALE
		* ParticleKept(uint(gl_InstanceIndex), frame.Options.w);

	// One thinner than this is drawn as thick and that much fainter. Smaller than a pixel
	// it would show up only in those frames where it covers the middle of one.
	const float THINNEST = 1.5;
	float shown = 1.0;
	float away = (frame.ViewProjection * vec4(inPosition, 1.0)).w;
	if (frame.Eye.w > 0.0 && away > 0.0 && size.x > 0.0 && size.y > 0.0) {
		vec2 drawn = max(size, vec2(THINNEST * away / frame.Eye.w));
		shown = size.x / drawn.x * (size.y / drawn.y);
		size = drawn;
	}

	// The quad takes in the halo as well, and the picture stays as big as it was.
	float wide = max(frame.CameraUp.w, 1.0);
	corner *= wide;
	outAround = vec3(corner * 2.0, wide);

	float turn = float(inRotationAndCell & 0xFFFFu) * (6.2831853 / 65536.0);
	float sinTurn = sin(turn);
	float cosTurn = cos(turn);

	vec2 spun = vec2(
		corner.x * cosTurn - corner.y * sinTurn,
		corner.x * sinTurn + corner.y * cosTurn
	) * size;

	// World up rather than the camera's up when asked, so a column of smoke does
	// not roll when the camera does.
	int orientation = int(frame.Options.z + 0.5);
	vec3 up = orientation == 1 ? frame.WorldUp.xyz : frame.CameraUp.xyz;
	vec3 right = normalize(cross(up, frame.CameraForward.xyz));
	vec3 quadUp = cross(frame.CameraForward.xyz, right);
	if (orientation >= 2) {
		// The velocity is in the rotation's place, so there is no spin.
		spun = corner * size;
		vec3 along = UnpackDirection(inRotationAndCell & 0xFFFFu);
		// Along it the quad turns to show the eye its face; across it, any turn will do.
		vec3 side = orientation == 2 ? cross(along, inPosition - frame.Eye.xyz)
			: cross(abs(along.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), along);
		right = dot(side, side) > 1e-10 ? normalize(side) : right;
		quadUp = orientation == 2 ? along : cross(along, right);
	}

	// The Z offset moves the particle towards the eye in *world* space, so it
	// sorts in front of the geometry it is attached to without being moved where
	// its physics happen.
	vec3 world = NearerBy(frame.ViewProjection, frame.Eye.xyz, frame.CameraForward.xyz,
		inPosition + right * spun.x + quadUp * spun.y, frame.Options.y);

	// The flipbook cell picks a rectangle of the texture. A side of 1 - no
	// flipbook - makes this the whole of it, with no branch.
	float side = frame.Options.x;
	uint cell = inRotationAndCell >> 16;
	vec2 cellOrigin = vec2(float(cell % uint(side)), float(cell / uint(side))) / side;

	// A picture's first row is its top. `right` is to the left of who sees the quad's face,
	// save across the velocity, where it is to the right.
	vec2 picture = vec2(orientation == 3 ? corner.x : -corner.x, -corner.y) + 0.5;
	outTexCoord = cellOrigin + picture / side;

	// RGBA8 in one word, little-endian in the order the packer wrote it.
	outColour = vec4(
		float(inColour & 0xFFu),
		float((inColour >> 8) & 0xFFu),
		float((inColour >> 16) & 0xFFu),
		float(inColour >> 24)
	) * (1.0 / 255.0);
	outColour.rgb *= inGlow;
	outColour.a *= shown;
	outWorldPosition = world;

	gl_Position = frame.ViewProjection * vec4(world, 1.0);
}
