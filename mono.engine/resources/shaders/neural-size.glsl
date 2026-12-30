// Written by scripts/neural-upscaler/shaders.py from a trained network. Do not edit.

// About how many frames a still pixel averages.
const float MOST_KEPT = 32.0;
// The colour `Weighed` halves.
const float RANGE = 4.0;
// How much of the way the box of the colours lately closes on a frame's, at the most, where
// all is still and where the picture moves.
const float CLOSES_STILL = 0.15;
const float CLOSES_MOVING = 0.5;
