// What AMD's FidelityFX Super Resolution 2.2 shaders in `fidelityfx/` read and
// write, bound the way SDL_GPU binds: samplers in set 0, storage in set 1 and
// one uniform block in set 2. Each `fsr2-*.comp` names the bindings it has
// before including this.
//
// Three things differ from the SDK's own GLSL callbacks:
//
// - The depth thrown back into last frame is a buffer, because an atomic on a
//   storage image is not something every backend has.
// - New locks are kept for each drawn pixel and found from the output pixel,
//   which needs neither a clear nor an image read and written in one pass.
// - The reactive mask is worked out from the scene before and after its
//   translucent surfaces instead of read from a mask an app fills in.

#define FFX_GPU
#define FFX_GLSL
#define FFX_HALF 0
#define FFX_FSR2_OPTION_HDR_COLOR_INPUT 1
#define FFX_FSR2_OPTION_LOW_RESOLUTION_MOTION_VECTORS 1
#define FFX_FSR2_OPTION_JITTERED_MOTION_VECTORS 0
#define FFX_FSR2_OPTION_INVERTED_DEPTH 1
// Sharpening is `upscale-sharpen.frag`, shared by every method.
#define FFX_FSR2_OPTION_APPLY_SHARPENING 1
#define FFX_FSR2_OPTION_UPSAMPLE_USE_LANCZOS_TYPE 2
#define FFX_FSR2_OPTION_REPROJECT_USE_LANCZOS_TYPE 2

#include "fidelityfx/ffx_core.h"

// `Fsr2Uniforms` in Fsr2.cpp.
layout(set = 2, binding = 0) uniform Fsr2 {
	// xy the drawn size, zw the output size.
	ivec4 Sizes;
	// xy the luminance image's size, z the frames since the history started,
	// w 1 with an opaque image, 2 more with a mark image, 4 more when rays lit the scene, and
	// 8 more with an image of what they found at the glass.
	ivec4 Frame;
	// Device depth to distance, and the tangents of the half angles; see
	// `GetViewSpaceDepth`.
	vec4 DeviceToView;
	// xy the jitter in drawn pixels, z the length of its sequence, w the seconds
	// since the last frame.
	vec4 Jitter;
} fsr2;

ivec2 RenderSize() {
	return fsr2.Sizes.xy;
}
ivec2 MaxRenderSize() {
	return fsr2.Sizes.xy;
}
ivec2 DisplaySize() {
	return fsr2.Sizes.zw;
}
ivec2 InputColorResourceDimensions() {
	return fsr2.Sizes.xy;
}
ivec2 LumaMipDimensions() {
	return fsr2.Frame.xy;
}
// The luminance image holds only this level: one texel for 32 drawn pixels.
int LumaMipLevelToUse() {
	return 4;
}
int FrameIndex() {
	return fsr2.Frame.z;
}
vec4 DeviceToViewSpaceTransformFactors() {
	return fsr2.DeviceToView;
}
vec2 Jitter() {
	return fsr2.Jitter.xy;
}
vec2 DownscaleFactor() {
	return vec2(RenderSize()) / vec2(DisplaySize());
}
// The engine exposes at the tonemap, so the scene arrives as it was lit.
float PreExposure() {
	return 1.0;
}
float PreviousFramePreExposure() {
	return 1.0;
}
float JitterSequenceLength() {
	return fsr2.Jitter.z;
}
float DeltaTime() {
	return fsr2.Jitter.w;
}
float ViewSpaceToMetersFactor() {
	return 1.0;
}

#ifdef FSR2_COLOUR
layout(set = 0, binding = FSR2_COLOUR) uniform sampler2D colourImage;
vec3 LoadInputColor(ivec2 pixel) {
	return min(texelFetch(colourImage, pixel, 0).rgb, vec3(65000.0));
}
#endif

#ifdef FSR2_OPAQUE
layout(set = 0, binding = FSR2_OPAQUE) uniform sampler2D opaqueImage;
// The SDK's `ffx_fsr2_autogen_reactive_pass`, with a slope in place of its
// threshold: a hard one flickers where smoke thins out. A mark image adds to it.
layout(set = 0, binding = FSR2_MARKS) uniform sampler2D markImage;
layout(set = 0, binding = FSR2_GLASS) uniform sampler2D glassImage;
float LoadReactiveMask(ivec2 pixel) {
	float marked = (fsr2.Frame.w & 2) != 0 ? clamp(texelFetch(markImage, pixel, 0).r, 0.0, 0.9) : 0.0;
	if ((fsr2.Frame.w & 1) == 0) return marked;
	vec3 all = LoadInputColor(pixel);
	vec3 solid = texelFetch(opaqueImage, pixel, 0).rgb;
	// Traced glass is as solid a picture as what it covers, so only smoke before it counts.
	if ((fsr2.Frame.w & 8) != 0) {
		vec4 glass = texelFetch(glassImage, pixel, 0);
		if (glass.a > 0.0) solid = glass.rgb;
	}
	all /= 1.0 + max(all.r, max(all.g, all.b));
	solid /= 1.0 + max(solid.r, max(solid.g, solid.b));
	vec3 change = abs(all - solid);
	return max(min(max(change.r, max(change.g, change.b)) * 4.0, 0.9), marked);
}
// FSR 2 takes brightness that comes and goes for something thinner than a pixel and holds on
// to what it had. With the noise of traced light that is a speck that stays, so there this is
// just over the 0.1 from which it no longer looks. More would trim still pictures harder.
float LoadTransparencyAndCompositionMask(ivec2 pixel) {
	return (fsr2.Frame.w & 4) != 0 ? 0.125 : 0.0;
}
#endif

#ifdef FSR2_DEPTH
layout(set = 0, binding = FSR2_DEPTH) uniform sampler2D depthImage;
float LoadInputDepth(ivec2 pixel) {
	return texelFetch(depthImage, clamp(pixel, ivec2(0), RenderSize() - 1), 0).r;
}
#endif

#ifdef FSR2_VELOCITY
layout(set = 0, binding = FSR2_VELOCITY) uniform sampler2D velocityImage;
// FSR 2 adds a motion vector to find last frame, `velocity` holds how far a
// surface came.
vec2 LoadInputMotionVector(ivec2 pixel) {
	return -texelFetch(velocityImage, pixel, 0).rg;
}
#endif

#ifdef FSR2_EXPOSURE
layout(set = 0, binding = FSR2_EXPOSURE) uniform sampler2D exposureImage;
float Exposure() {
	float exposure = texelFetch(exposureImage, ivec2(0), 0).x;
	return exposure == 0.0 ? 1.0 : exposure;
}
#endif

#ifdef FSR2_DILATED_VELOCITY
layout(set = 0, binding = FSR2_DILATED_VELOCITY) uniform sampler2D dilatedVelocity;
vec2 LoadDilatedMotionVector(ivec2 pixel) {
	return texelFetch(dilatedVelocity, pixel, 0).rg;
}
#endif

#ifdef FSR2_PREVIOUS_VELOCITY
layout(set = 0, binding = FSR2_PREVIOUS_VELOCITY) uniform sampler2D previousVelocity;
vec2 SamplePreviousDilatedMotionVector(vec2 uv) {
	return FrameIndex() == 0 ? vec2(0.0) : textureLod(previousVelocity, uv, 0.0).rg;
}
#endif

#ifdef FSR2_DILATED_DEPTH
layout(set = 0, binding = FSR2_DILATED_DEPTH) uniform sampler2D dilatedDepth;
float LoadDilatedDepth(ivec2 pixel) {
	return texelFetch(dilatedDepth, clamp(pixel, ivec2(0), RenderSize() - 1), 0).r;
}
#endif

#ifdef FSR2_LOCK_LUMA
layout(set = 0, binding = FSR2_LOCK_LUMA) uniform sampler2D lockLuma;
float LoadLockInputLuma(ivec2 pixel) {
	return texelFetch(lockLuma, pixel, 0).r;
}
#endif

#ifdef FSR2_PREPARED
layout(set = 0, binding = FSR2_PREPARED) uniform sampler2D preparedColour;
vec3 LoadPreparedInputColor(ivec2 pixel) {
	return texelFetch(preparedColour, pixel, 0).xyz;
}
float SampleDepthClip(vec2 uv) {
	return textureLod(preparedColour, uv, 0.0).w;
}
#endif

#ifdef FSR2_REACTIVE
layout(set = 0, binding = FSR2_REACTIVE) uniform sampler2D reactiveMasks;
vec2 SampleDilatedReactiveMasks(vec2 uv) {
	return textureLod(reactiveMasks, uv, 0.0).rg;
}
#endif

#ifdef FSR2_LUMINANCE
layout(set = 0, binding = FSR2_LUMINANCE) uniform sampler2D luminanceImage;
float LoadMipLuma(ivec2 pixel, int level) {
	return texelFetch(luminanceImage, pixel, 0).r;
}
float SampleMipLuma(vec2 uv, int level) {
	return textureLod(luminanceImage, uv, 0.0).r;
}
#endif

#ifdef FSR2_HISTORY
layout(set = 0, binding = FSR2_HISTORY) uniform sampler2D historyImage;
vec4 LoadHistory(ivec2 pixel) {
	return texelFetch(historyImage, pixel, 0);
}
#endif

#ifdef FSR2_LOCK_STATUS
layout(set = 0, binding = FSR2_LOCK_STATUS) uniform sampler2D lockStatus;
vec2 LoadLockStatus(ivec2 pixel) {
	return texelFetch(lockStatus, pixel, 0).rg;
}
vec2 SampleLockStatus(vec2 uv) {
	return textureLod(lockStatus, uv, 0.0).rg;
}
#endif

#ifdef FSR2_LUMA_HISTORY
layout(set = 0, binding = FSR2_LUMA_HISTORY) uniform sampler2D lumaHistory;
vec4 SampleLumaHistory(vec2 uv) {
	return textureLod(lumaHistory, uv, 0.0);
}
#endif

#ifdef FSR2_NEW_LOCKS
layout(set = 0, binding = FSR2_NEW_LOCKS) uniform sampler2D newLocks;
// The one drawn pixel whose sample fell in this output pixel, if any did.
float LoadRwNewLocks(ivec2 pixel) {
	vec2 scale = DownscaleFactor();
	ivec2 drawn = ivec2(ceil(vec2(pixel) * scale + Jitter() - 0.5));
	vec2 end = vec2(drawn) + 0.5 - Jitter();
	if (any(greaterThanEqual(end, vec2(pixel + 1) * scale))) return 0.0;
	if (any(lessThan(drawn, ivec2(0))) || any(greaterThanEqual(drawn, RenderSize()))) return 0.0;
	return texelFetch(newLocks, drawn, 0).r;
}
void StoreNewLocks(ivec2 pixel, float lock) {}
#endif

#ifdef FSR2_READ_PREVIOUS_DEPTH
layout(set = 0, binding = FSR2_READ_PREVIOUS_DEPTH, std430) readonly buffer PreviousDepth {
	uint depths[];
}
previousDepth;
float LoadReconstructedPrevDepth(ivec2 pixel) {
	if (any(lessThan(pixel, ivec2(0))) || any(greaterThanEqual(pixel, RenderSize()))) return 0.0;
	return uintBitsToFloat(previousDepth.depths[pixel.y * RenderSize().x + pixel.x]);
}
#endif

#ifdef FSR2_WRITE_PREVIOUS_DEPTH
layout(set = 1, binding = FSR2_WRITE_PREVIOUS_DEPTH, std430) buffer PreviousDepth {
	uint depths[];
}
previousDepth;
void StoreReconstructedDepth(ivec2 pixel, float depth) {
	atomicMax(previousDepth.depths[pixel.y * RenderSize().x + pixel.x], floatBitsToUint(depth));
}
void SetReconstructedDepth(ivec2 pixel, uint value) {
	previousDepth.depths[pixel.y * RenderSize().x + pixel.x] = value;
}
#endif

// Only the table lookup kernel asks for it, and both kernels here are computed.
float SampleLanczos2Weight(float x) {
	return 0.0;
}

#include "fidelityfx/ffx_fsr2_common.h"
