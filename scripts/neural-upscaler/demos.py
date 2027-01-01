"""Which demos the network learns from, which choose between networks and which test the chosen one.

The split was made before any network was trained. Nothing learns from CHOOSE or TEST.
"""

import os
import pathlib

DATA = pathlib.Path(os.environ.get("NEURAL_UPSCALER_DATA", "~/.cache/neural-upscaler")).expanduser()
REPOSITORY = pathlib.Path(__file__).resolve().parents[2]

DRAWN = (640, 360)
TARGET = (1280, 720)

TEST = ["IceThrone", "Rally", "ForestVillage", "Lighting", "Slide", "RainYard", "Portals-1-world", "Workshop"]
TEST += ["Reef", "MidairCollision"]
CHOOSE = ["Tuft", "Materials", "SecurityCameras", "ViewModes", "NonEuclidean"]
CHOOSE += ["RenderFeaturesDemo", "StressParticles", "CollisionModes"]
TRAIN = """
Arena Assets Biomes BlockValley Cloth Decals Demolition DrivingRange Effects Fur Hallway InputActions Interface Island
Magic MeshGrid Mirrors-1-world MixedForest MotionMatching Oasis Particles Playground RenderGraphStation Rubble
ScatterStress ShaderGallery SkinBench SkyGrid SoftBodies StreamedTown SurfaceMasks Terrain Water WormholeHub
PaintedMeadow VegetationClimates LightScattering CrowdStress ContactRules JointChainStress WaterRipples
Rings Tunnels StressPhysics Weather
""".split()

# Frames a demo spends loading before it shows its scene. Everything else counts from there.
LOADING = {"Rally": 300}

# Frames of one run to learn from.
LENGTH = 16
# A judged demo is upscaled from the first of these frames on, for that many.
JUDGED = (45, 230)
# The frames looked at, as first and count. `motion.luau` stands still in the first and third, and
# zooms in the last.
LOOKS = [(66, 4), (96, 4), (138, 4), (160, 4), (196, 4), (268, 4)]
STILL = {*range(66, 70), *range(138, 142)}


def looked_at():
    return [first + step for first, count in LOOKS for step in range(count)]


def runs(demo):
    """Where the five runs of a training demo start: two where the eye stands still, for what moves then
    has only its own colours to tell of it, one of each other kind of motion in turn, and the zoom."""
    index = TRAIN.index(demo)
    return [50, 130, [92, 192][index // 2 % 2], [150, 226][index // 4 % 2], 260]
