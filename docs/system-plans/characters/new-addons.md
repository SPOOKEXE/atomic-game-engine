# Character addons plan

Motion matching and advanced animation

Your character animation architecture already covers tracks, blending, masks, sync groups and IK.

I wouldn't duplicate those systems.

Instead, consider adding:
- Motion matching.
- Pose-search databases.
- Animation inertialisation.
- Foot locking and stride warping.
- Animation retargeting profiles.
- Procedural secondary motion.
- Facial animation and blend shapes.
- Runtime animation compression.
Motion matching would be particularly interesting: instead of manually selecting every locomotion animation state, the engine searches a prepared animation database for the pose and movement that best match the character's current state.

This could significantly improve realistic character movement.
