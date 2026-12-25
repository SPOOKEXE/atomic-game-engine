// The top bit of the last word of a device body's instance row: the slot held
// another body, or none, in the rows written before. `body-pose.comp` sets it.
#ifndef BODY_ROW
#define BODY_ROW
const uint BODY_ARRIVED = 0x80000000u;
#endif
