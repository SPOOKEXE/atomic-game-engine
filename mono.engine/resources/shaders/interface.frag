#version 450

// A compiled interface fragment.
//
// **One pipeline for a filled rectangle, an image and a glyph.** The atlas
// carries a solid white texel that an untextured quad samples, so a rectangle
// and a letter differ only in where they sample - not in which pipeline drew
// them. Two pipelines would be two places for the blend state to be set
// differently, which shows as panels at subtly the wrong opacity and nowhere
// else.

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColour;
layout(location = 2) in vec2 inCanvasPosition;
// How far inside a softened edge this is, in canvas pixels. Constant where a shape
// has no softened edge, which divides to full coverage.
layout(location = 3) in float inInside;
// The command's own clip. The batch's clip below is the union of its commands'
// for the engine's shader, so both are tested.
layout(location = 4) flat in vec4 inClip;

layout(location = 0) out vec4 outColour;

// Fragment sampled textures are set 2 for SPIR-V; uniform buffers are set 3.
layout(set = 2, binding = 0) uniform sampler2D interfaceTexture;

layout(set = 3, binding = 0) uniform Batch {
	// The collector-space scissor. Unlike a GPU scissor this remains correct
	// after a `SurfaceGui` plane is projected into perspective.
	vec4 Clip;

	// The compiler limits `UIMask` nesting to eight. Keeping that same fixed
	// limit here makes malformed lists unable to grow a fragment uniform block.
	vec4 MaskBounds[8];
	vec4 MaskData[8]; // x is the corner radius. Of the first, y says the draw multiplies
					  // what is behind it and z that it has no texture: 1 is a
					  // soft dot and 2 a square, whose edges are where the uv is 0 and 1.
	vec4 MaskCount;	  // x is mask count; y is opacity; z restores sampled sRGB for screen UNORM;
					  // w says the texture is a composited layer, its colour weighted by alpha.
}
batch;

bool insideRoundedRect(vec2 point, vec4 bounds, float radius) {
	if (point.x < bounds.x || point.y < bounds.y || point.x > bounds.z || point.y > bounds.w) {
		return false;
	}
	const float capped = min(max(radius, 0.0), min(bounds.z - bounds.x, bounds.w - bounds.y) * 0.5);
	if (capped <= 0.0) return true;
	const vec2 nearest = clamp(point, bounds.xy + vec2(capped), bounds.zw - vec2(capped));
	return dot(point - nearest, point - nearest) <= capped * capped;
}

// How long each component's own gradient is.
vec2 length2(vec2 across, vec2 down) {
	return sqrt(across * across + down * down);
}

vec3 encodeSRGB(vec3 linear) {
	return mix(
		12.92 * linear,
		1.055 * pow(max(linear, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055,
		greaterThan(linear, vec3(0.0031308))
	);
}

// What the texture has under a fragment that spans `across` and `down` of it. The atlas has no smaller
// copies of itself, and a letter on a far sign that is read at one point a fragment is other noise in every
// frame. Not wider than four texels, past which the next letter in the atlas would show.
const float WIDEST = 4.0;
vec4 textureUnder(vec2 uv, vec2 across, vec2 down) {
	const vec2 size = vec2(textureSize(interfaceTexture, 0));
	const float texels = max(length(across * size), length(down * size));
	if (texels < 1.5) return textureLod(interfaceTexture, uv, 0.0);
	const int taps = int(ceil(min(texels, WIDEST)));
	const float span = min(texels, WIDEST) / texels / float(taps);
	vec4 sum = vec4(0.0);
	for (int row = 0; row < taps; row++) {
		for (int column = 0; column < taps; column++) {
			const vec2 at = (vec2(column, row) + 0.5 - 0.5 * float(taps)) * span;
			sum += textureLod(interfaceTexture, uv + across * at.x + down * at.y, 0.0);
		}
	}
	return sum / float(taps * taps);
}

void main() {
	// Taken before any discard, where the neighbouring fragments still run.
	const vec2 uvAcross = dFdx(inUv), uvDown = dFdy(inUv);
	const float canvasPerFragment = length(vec2(dFdx(inInside), dFdy(inInside)));
	const vec2 uvPerFragment = max(length2(uvAcross, uvDown), vec2(1e-6));
	if (inCanvasPosition.x < batch.Clip.x || inCanvasPosition.y < batch.Clip.y ||
		inCanvasPosition.x > batch.Clip.z || inCanvasPosition.y > batch.Clip.w ||
		inCanvasPosition.x < inClip.x || inCanvasPosition.y < inClip.y || inCanvasPosition.x > inClip.z ||
		inCanvasPosition.y > inClip.w) {
		discard;
	}
	for (int index = 0; index < int(batch.MaskCount.x); index++) {
		if (!insideRoundedRect(inCanvasPosition, batch.MaskBounds[index], batch.MaskData[index].x)) {
			discard;
		}
	}
	vec4 sampled = textureUnder(inUv, uvAcross, uvDown);
	if (batch.MaskData[0].z == 2.0) {
		// How much of this fragment lies between the edges, each way.
		const vec2 from = clamp(inUv / uvPerFragment + 0.5, 0.0, 1.0);
		const vec2 to = clamp((1.0 - inUv) / uvPerFragment + 0.5, 0.0, 1.0);
		const vec2 covered = max(from + to - 1.0, 0.0);
		sampled = vec4(1.0, 1.0, 1.0, covered.x * covered.y);
	} else if (batch.MaskData[0].z != 0.0) {
		// The dot of `particle.frag`.
		sampled = vec4(1.0, 1.0, 1.0, 1.0 - smoothstep(0.42, 1.0, length(inUv - vec2(0.5)) * 2.0));
	}
	// Hardware sRGB sampling is correct for spatial lighting. Screen UNORM
	// blending needs the image's encoded RGB, matching authored interface tints.
	if (batch.MaskCount.z != 0.0) sampled.rgb = encodeSRGB(sampled.rgb);
	// A layer was blended onto nothing, which weighted its colour by its alpha.
	// The blend below weights it again, which would darken every soft edge in it.
	if (batch.MaskCount.w != 0.0 && sampled.a > 0.0) sampled.rgb /= sampled.a;

	// **The atlas is coverage, not colour.** A glyph is one channel of alpha and
	// the colour is the vertex's, which is what lets one sheet serve every
	// colour of text in a frame. An image is RGBA and multiplies through.
	//
	// Both are the same expression because the atlas's white texel is
	// (1,1,1,1): a rectangle multiplies its tint by white and gets its tint,
	// and a glyph multiplies by (1,1,1,coverage) and gets its tint at that
	// coverage. Branching on which would be a divergent branch per fragment to
	// avoid a multiply by one.
	outColour = inColour * sampled;
	outColour.a *= batch.MaskCount.y;

	// The share of this fragment the shape covers: the edge fades over the one
	// fragment it passes through, whatever size the canvas reaches the screen.
	outColour.a *= clamp(inInside / max(canvasPerFragment, 1e-5) + 0.5, 0.0, 1.0);

	// **Discard rather than blend a zero.** The interface is drawn back to
	// front with no depth test, so a fully transparent fragment costs a blend
	// for nothing - and text is mostly transparent by area.
	if (outColour.a <= 0.0) {
		discard;
	}
	// The blend multiplies what is behind by this colour, so no alpha is white.
	if (batch.MaskData[0].y != 0.0) outColour.rgb = mix(vec3(1.0), outColour.rgb, outColour.a);
}
