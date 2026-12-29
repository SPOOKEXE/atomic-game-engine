// What `Scattering` adds to the light of a cloud or a fog volume. It is the same rule for the
// sun and for lamps, so a cloud and a volume beside each other glow alike.
//
// Two things happen to light in a real cloud that a single bounce does not show. Droplets send
// most of it on nearly straight ahead, so a thin edge in front of the light shines. And what
// bounces many times goes on far deeper than the straight beam, so a lamp lights the whole
// body around it.

#ifndef MEDIUM_SCATTER_GLSL
#define MEDIUM_SCATTER_GLSL

// How much more than an even share goes straight on, at the cosine between the view ray and the
// way to the light. One on average over all directions.
float ForwardGlow(float cosine) {
	const float forward = 0.6;
	float shape = 1.0 + forward * forward - 2.0 * forward * cosine;
	return (1.0 - forward * forward) / (shape * sqrt(shape));
}

// The light `Scattering` adds of an even share, where `through` of the straight beam arrives. The
// forward part has to come through what is ahead of it, so it lives in the edges.
float MediumGlow(float through, float cosine) {
	float soft = sqrt(max(through, 0.0));
	return 0.17 * soft * ForwardGlow(cosine) + 0.55 * sqrt(soft);
}

// How much of the sky's light is left where `through` of the sun's beam arrives. The sky does not
// reach the thick middle either, so that turns dark.
float MediumSky(float through) {
	return mix(0.22, 1.0, sqrt(max(through, 0.0)));
}

#endif
