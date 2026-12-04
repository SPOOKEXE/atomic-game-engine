// The `ShaderScript` hook particles, GPU particle fields and clouds call.
//
// A script that defines `vec4 Content(ContentInput i)` is compiled into each of
// those programs with `CONTENT_HOOK` defined; the engine's own build of them
// leaves the hook out, so `ApplyContentHook` returns its colour unchanged.
// Colour is straight alpha and the returned value replaces it before fog and
// the `ContentEffect` grade.
#ifndef CONTENT_HOOK_GLSL
#define CONTENT_HOOK_GLSL

#ifdef CONTENT_HOOK
struct ContentInput {
	// Lit colour and coverage so far.
	vec4 Colour;
	// The particle quad's texture coordinate, or the sky direction's xz for clouds.
	vec2 UV;
	// World position of the fragment, or the eye for clouds.
	vec3 WorldPosition;
	// Unit direction from the eye.
	vec3 Direction;
	// Seconds on the content's own clock.
	float Time;
};
vec4 Content(ContentInput i);
#endif

vec4 ApplyContentHook(vec4 colour, vec2 uv, vec3 world, vec3 direction, float time) {
#ifdef CONTENT_HOOK
	ContentInput i;
	i.Colour = colour;
	i.UV = uv;
	i.WorldPosition = world;
	i.Direction = direction;
	i.Time = time;
	return Content(i);
#else
	return colour;
#endif
}

#endif
