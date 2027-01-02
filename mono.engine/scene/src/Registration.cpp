#include "editable/ImageGraphRegistration.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Chat.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/ContactReporting.hpp>
#include <engine/scene/LocalWelds.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/QueryPassThrough.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/UpdateCadence.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/Wire.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraContinuation.hpp>
#include <engine/scene/cameras/CameraGround.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/cameras/ViewEye.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Accessories.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterOutfits.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/InputAutomation.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/characters/MotionMatching.hpp>
#include <engine/scene/characters/MotorRigs.hpp>
#include <engine/scene/characters/Ragdoll.hpp>
#include <engine/scene/characters/Retargeting.hpp>
#include <engine/scene/characters/RootMotion.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/characters/Tools.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/PublishedCatalogue.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeformCollider.hpp>
#include <engine/scene/deform/FootLock.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/deform/MeshTracker.hpp>
#include <engine/scene/deform/SoftBody.hpp>
#include <engine/scene/devices/VirtualDeviceTrace.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/environment/GlobalWind.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/BodyRate.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/environment/TimeVolume.hpp>
#include <engine/scene/environment/LightEmitter.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/environment/PlayerGraphics.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/scene/environment/RenderingFallback.hpp>
#include <engine/scene/environment/SunShadows.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/environment/UpscaleOptions.hpp>
#include <engine/scene/environment/VectorField.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/environment/WeatherClock.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/scene/meshes/InstanceGroup.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/portals/BodyIdentity.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/scene/vehicles/Vehicles.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>
#include <vector>

namespace engine::scene {

	namespace {
		void WriteSurfaceBounces(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *values = static_cast<const SurfaceBounces *>(source);
			for (size_t index = 0; index < count; ++index) {
				writer.WriteInt32(values[index].Levels);
			}
		}

		void ReadSurfaceBounces(core::ByteReader &reader, void *destination, size_t count) {
			auto *values = static_cast<SurfaceBounces *>(destination);
			for (size_t index = 0; index < count; ++index) {
				values[index].Levels = reader.ReadInt32();
				if (values[index].Levels < 0) {
					reader.Fail();
				}
			}
		}

		void WriteSurfaceLimits(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *values = static_cast<const SurfaceLimit *>(source);
			for (size_t index = 0; index < count; ++index) {
				writer.WriteInt32(values[index].Panes);
			}
		}

		void ReadSurfaceLimits(core::ByteReader &reader, void *destination, size_t count) {
			auto *values = static_cast<SurfaceLimit *>(destination);
			for (size_t index = 0; index < count; ++index) {
				values[index].Panes = reader.ReadInt32();
				if (values[index].Panes < 0) {
					reader.Fail();
				}
			}
		}

		void WriteGpuParticleFields(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *fields = static_cast<const GpuParticleField *>(source);
			for (size_t index = 0; index < count; ++index) {
				const auto &field = fields[index];
				// A marker refuses the previous specialized field layout instead of
				// silently treating its weather controls as generic initial conditions.
				writer.WriteUInt32(0x32465047);
				writer.WriteBool(field.Enabled);
				writer.WriteUInt8(field.Layers);
				writer.WriteUInt32(field.RequestedCount);
				writer.WriteUInt32(field.Seed);
				writer.WriteFloat(field.HalfExtent.X);
				writer.WriteFloat(field.HalfExtent.Y);
				writer.WriteFloat(field.HalfExtent.Z);
				writer.WriteFloat(field.VelocityResponse);
				writer.WriteString(GpuParticleDefinition(field));
			}
		}
		void ReadGpuParticleFields(core::ByteReader &reader, void *destination, size_t count) {
			if (count > reader.Remaining() / 34) {
				reader.Fail();
				return;
			}
			auto *fields = static_cast<GpuParticleField *>(destination);
			std::vector<GpuParticleField> candidate;
			candidate.reserve(count);
			for (size_t index = 0; index < count; ++index) {
				if (reader.ReadUInt32() != 0x32465047) {
					reader.Fail();
					return;
				}
				GpuParticleField field;
				const uint8_t enabled = reader.ReadUInt8();
				field.Enabled = enabled != 0;
				field.Layers = reader.ReadUInt8();
				field.RequestedCount = reader.ReadUInt32();
				field.Seed = reader.ReadUInt32();
				field.HalfExtent = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				field.VelocityResponse = reader.ReadFloat();
				const auto definition = reader.ReadString();
				if (enabled > 1 || reader.Failed() || !ReadGpuParticleDefinition(definition, field) ||
					!ValidGpuParticleField(field)) {
					reader.Fail();
					return;
				}
				candidate.push_back(std::move(field));
			}
			for (size_t index = 0; index < count; ++index)
				fields[index] = std::move(candidate[index]);
		}

		// `Surface`, `Visual` and `SurfaceTable` all hold a `core::Name`, and a
		// name's id is a counter this process assigned in first-seen order. The
		// raw object representation would write that counter, and a reading
		// process would resolve it to whatever string happened to take the same
		// number - which is not a corrupt file, it is a file that loads and is
		// wrong. So each of them is written as text.

		void WriteSurfaces(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *surfaces = static_cast<const Surface *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(surfaces[index].Material);
			}
		}

		void ReadSurfaces(core::ByteReader &reader, void *destination, size_t count) {
			auto *surfaces = static_cast<Surface *>(destination);
			for (size_t index = 0; index < count; index++) {
				surfaces[index].Material = reader.ReadName();
			}
		}

		void WriteAuthoredAffordances(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *affordances = static_cast<const AuthoredAffordance *>(source);
			for (size_t index = 0; index < count; ++index) {
				writer.WriteName(affordances[index].Id);
				writer.WriteUInt8(static_cast<uint8_t>(affordances[index].Kind));
				writer.WriteBool(affordances[index].Enabled);
			}
		}
		void ReadAuthoredAffordances(core::ByteReader &reader, void *destination, size_t count) {
			auto *affordances = static_cast<AuthoredAffordance *>(destination);
			for (size_t index = 0; index < count; ++index) {
				affordances[index].Id = reader.ReadName();
				const uint8_t kind = reader.ReadUInt8();
				if (kind > static_cast<uint8_t>(AuthoredAffordanceKind::Cover)) reader.Fail();
				affordances[index].Kind = static_cast<AuthoredAffordanceKind>(kind);
				affordances[index].Enabled = reader.ReadBool();
				affordances[index].Reserved[0] = 0;
				affordances[index].Reserved[1] = 0;
			}
		}

		// What a written `Tool` starts with. A saved row carries no version, and
		// the unmarked form is the bare grip, whose first word is the X of a
		// position. This word is a NaN, so no grip begins with it.
		constexpr uint32_t TOOL_ROW_MARK = 0xFFFFFFFFu;

		void WriteTools(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *tools = static_cast<const Tool *>(source);
			for (size_t index = 0; index < count; ++index) {
				writer.WriteUInt32(TOOL_ROW_MARK);
				writer.WriteRaw(&tools[index].Grip, sizeof(core::CFrame));
				writer.WriteBool(tools[index].Enabled);
				writer.WriteBool(tools[index].ManualActivationOnly);
			}
		}

		void ReadTools(core::ByteReader &reader, void *destination, size_t count) {
			auto *tools = static_cast<Tool *>(destination);
			for (size_t index = 0; index < count; ++index) {
				Tool tool;
				const uint32_t first = reader.ReadUInt32();
				const bool marked = first == TOOL_ROW_MARK;
				tool.Grip.Position.X = marked ? reader.ReadFloat() : std::bit_cast<float>(first);
				tool.Grip.Position.Y = reader.ReadFloat();
				tool.Grip.Position.Z = reader.ReadFloat();
				tool.Grip.QuaternionX = reader.ReadFloat();
				tool.Grip.QuaternionY = reader.ReadFloat();
				tool.Grip.QuaternionZ = reader.ReadFloat();
				tool.Grip.QuaternionW = reader.ReadFloat();
				if (marked) {
					tool.Enabled = reader.ReadBool();
					tool.ManualActivationOnly = reader.ReadBool();
				}
				tools[index] = tool;
			}
		}

		void WriteShaderLenses(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *lenses = static_cast<const ShaderLens *>(source);
			for (size_t index = 0; index < count; index++) {
				const ShaderLens &lens = lenses[index];
				writer.WriteName(lens.Shader);
				writer.WriteFloat(lens.Radius);
				writer.WriteFloat(lens.InnerRadius);
				writer.WriteFloat(lens.Falloff);
				writer.WriteFloat(lens.Strength);
				writer.WriteFloat(lens.Spin);
				writer.WriteInt32(lens.Priority);
				writer.WriteUInt8(static_cast<uint8_t>(lens.Shape));
				writer.WriteBool(lens.Enabled);
			}
		}

		void ReadShaderLenses(core::ByteReader &reader, void *destination, size_t count) {
			auto *lenses = static_cast<ShaderLens *>(destination);
			for (size_t index = 0; index < count; index++) {
				ShaderLens &lens = lenses[index];
				lens.Shader = reader.ReadName();
				lens.Radius = reader.ReadFloat();
				lens.InnerRadius = reader.ReadFloat();
				lens.Falloff = reader.ReadFloat();
				lens.Strength = reader.ReadFloat();
				lens.Spin = reader.ReadFloat();
				lens.Priority = reader.ReadInt32();
				reader.ReadUInt8();
				lens.Shape = LensShape::Sphere;
				lens.Enabled = reader.ReadBool();
				lens.Reserved[0] = 0;
				lens.Reserved[1] = 0;
			}
		}

		// The four forward-API types that hold a `core::Name`, each written as
		// text for the reason this file opens with. A rig, a clip, a level ladder
		// and a terrain recipe all cross a save file and a wire, and a name's id
		// is a counter this process assigned in first-seen order.

		void WriteSkeletons(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rigs = static_cast<const Skeleton *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(rigs[index].Rig);
				writer.WriteUInt16(rigs[index].JointCount);
				writer.WriteFloat(rigs[index].PoseScale);
			}
		}

		void ReadSkeletons(core::ByteReader &reader, void *destination, size_t count) {
			auto *rigs = static_cast<Skeleton *>(destination);
			for (size_t index = 0; index < count; index++) {
				rigs[index].Rig = reader.ReadName();
				rigs[index].JointCount = reader.ReadUInt16();
				rigs[index].PoseScale = reader.ReadFloat();
				// A joint mask has one bit for each joint a rig may hold.
				if (rigs[index].JointCount > MAX_JOINTS) reader.Fail();
				if (!std::isfinite(rigs[index].PoseScale) || rigs[index].PoseScale <= 0) reader.Fail();
			}
		}

		void WriteRigKeypoints(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *keypoints = static_cast<const RigKeypoint *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(keypoints[index].Keypoint);
				writer.WriteRaw(&keypoints[index].Frame, sizeof(core::CFrame));
				writer.WriteUInt16(keypoints[index].Joint);
			}
		}

		void ReadRigKeypoints(core::ByteReader &reader, void *destination, size_t count) {
			auto *keypoints = static_cast<RigKeypoint *>(destination);
			for (size_t index = 0; index < count; index++) {
				keypoints[index].Keypoint = reader.ReadName();
				reader.ReadRaw(&keypoints[index].Frame, sizeof(core::CFrame));
				keypoints[index].Joint = reader.ReadUInt16();
				keypoints[index].Reserved[0] = 0;
				keypoints[index].Reserved[1] = 0;
			}
		}

		// The row as it lies in memory: it holds no name and has no padding.
		void WriteAnimationTracks(core::ByteWriter &writer, const void *source, size_t count) {
			writer.WriteRaw(source, count * sizeof(AnimationTrack));
		}

		// A priority picks one of a few layers and a flag is a `bool`, so a byte that is
		// neither is refused before it becomes one.
		void ReadAnimationTracks(core::ByteReader &reader, void *destination, size_t count) {
			auto *tracks = static_cast<AnimationTrack *>(destination);
			for (size_t index = 0; index < count; index++) {
				std::array<uint8_t, sizeof(AnimationTrack)> bytes{};
				reader.ReadRaw(bytes.data(), bytes.size());
				bool valid =
					bytes[offsetof(AnimationTrack, Priority)] <= uint8_t(AnimationPriority::Override) &&
					bytes[offsetof(AnimationTrack, BlendMode)] <= uint8_t(AnimationBlendMode::Additive);
				for (const size_t flag :
					 {offsetof(AnimationTrack, Looped),
					  offsetof(AnimationTrack, Playing),
					  offsetof(AnimationTrack, Stopping),
					  offsetof(AnimationTrack, InPlace),
					  offsetof(AnimationTrack, Inertial)})
					valid = valid && bytes[flag] <= 1;
				if (!valid) reader.Fail();
				if (reader.Failed()) return;
				tracks[index] = std::bit_cast<AnimationTrack>(bytes);
			}
		}

		void WriteAnimationClips(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *clips = static_cast<const AnimationClip *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(clips[index].Asset);
				writer.WriteName(clips[index].Rig);
				writer.WriteUInt64(clips[index].Buffer.Id);
			}
		}

		void ReadAnimationClips(core::ByteReader &reader, void *destination, size_t count) {
			auto *clips = static_cast<AnimationClip *>(destination);
			for (size_t index = 0; index < count; index++) {
				clips[index].Asset = reader.ReadName();
				clips[index].Rig = reader.ReadName();
				clips[index].Buffer = ecs::Entity{reader.ReadUInt64()};
			}
		}

		// A resource a running world holds and a save leaves empty. It needs a codec
		// all the same: a world holding a resource with none cannot be saved.
		template <class Resource> void RegisterUnsaved(const char *name) {
			ecs::Components::Register<Resource>(
				name,
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *rows = static_cast<Resource *>(destination);
					for (size_t index = 0; index < count; index++)
						rows[index] = {};
				}
			);
		}

		void WriteAnimationBuffers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *buffers = static_cast<const AnimationBuffer *>(source);
			for (size_t index = 0; index < count; index++) {
				const AnimationBuffer &buffer = buffers[index];
				writer.WriteUInt32(static_cast<uint32_t>(buffer.Data.size()));
				writer.WriteRaw(buffer.Data.data(), buffer.Data.size());
				writer.WriteUInt32(buffer.Revision);
			}
		}

		void ReadAnimationBuffers(core::ByteReader &reader, void *destination, size_t count) {
			auto *buffers = static_cast<AnimationBuffer *>(destination);
			for (size_t index = 0; index < count; index++) {
				AnimationBuffer &buffer = buffers[index];
				const uint32_t bytes = reader.ReadUInt32();
				if (bytes > AnimationBuffer::MAXIMUM_BYTES || reader.Remaining() < sizeof(uint32_t) ||
					bytes > reader.Remaining() - sizeof(uint32_t)) {
					reader.Fail();
					buffer = {};
					return;
				}
				buffer.Data.resize(bytes);
				reader.ReadRaw(buffer.Data.data(), buffer.Data.size());
				buffer.Revision = reader.ReadUInt32();
			}
		}

		void WriteAnimationTrackLayers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *layers = static_cast<const AnimationTrackLayer *>(source);
			for (size_t index = 0; index < count; index++) {
				const AnimationTrackLayer &layer = layers[index];
				writer.WriteName(layer.SyncGroup);
				writer.WriteUInt32(static_cast<uint32_t>(layer.Mask.size()));
				for (const core::Name &bone : layer.Mask) {
					writer.WriteName(bone);
				}
				writer.WriteUInt8(layer.MaskDescendants ? 1u : 0u);
				writer.WriteUInt32(layer.MaskRevision);
			}
		}

		void ReadAnimationTrackLayers(core::ByteReader &reader, void *destination, size_t count) {
			auto *layers = static_cast<AnimationTrackLayer *>(destination);
			for (size_t index = 0; index < count; index++) {
				AnimationTrackLayer &layer = layers[index];
				layer.SyncGroup = reader.ReadName();
				const uint32_t bones = reader.ReadUInt32();
				if (bones > AnimationTrackLayer::MAXIMUM_MASK_BONES) {
					reader.Fail();
					layer = {};
					return;
				}
				layer.Mask.clear();
				for (uint32_t bone = 0; bone < bones && !reader.Failed(); bone++) {
					layer.Mask.push_back(reader.ReadName());
				}
				layer.MaskDescendants = reader.ReadUInt8() != 0;
				layer.MaskRevision = reader.ReadUInt32();
			}
		}

		void WriteAutoMeshLods(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *ladders = static_cast<const LODAuto *>(source);
			for (size_t index = 0; index < count; index++) {
				const LODAuto &ladder = ladders[index];
				for (size_t level = 0; level < LOD_LEVELS - 1; level++) {
					writer.WriteName(ladder.Meshes[level]);
					writer.WriteFloat(ladder.Ratios[level]);
				}
				writer.WriteFloat(ladder.TargetQuadArea);
				writer.WriteName(ladder.Billboard);
				writer.WriteUInt8(static_cast<uint8_t>(ladder.Strategy));
				writer.WriteUInt8(ladder.Levels);
			}
		}

		void WriteCustomMeshLods(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *ladders = static_cast<const LODCustom *>(source);
			for (size_t index = 0; index < count; index++) {
				const LODCustom &ladder = ladders[index];
				for (size_t level = 0; level < LOD_LEVELS - 1; level++) {
					writer.WriteName(ladder.Meshes[level]);
					writer.WriteFloat(ladder.Ratios[level]);
				}
				writer.WriteFloat(ladder.TargetQuadArea);
				writer.WriteName(ladder.Billboard);
				writer.WriteUInt8(ladder.Levels);
			}
		}

		void WriteLodSettings(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *settings = static_cast<const LODSettings *>(source);
			for (size_t index = 0; index < count; index++) {
				for (const float distance : settings[index].MinimumDistances) {
					writer.WriteFloat(distance);
				}
			}
		}

		// The largest `FogEffect` row, which is one with haze.
		constexpr uint32_t FOG_BYTES = 28;

		// A row without haze has the bytes it had before there was any. The byte after
		// `Enabled`, which was always zero, says that a haze distance follows.
		void WriteFogEffects(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const FogEffect *>(source);
			for (size_t index = 0; index < count; index++) {
				const FogEffect &row = rows[index];
				const bool haze = row.HazeDistance != 0.0f;
				for (const float value : {row.Color.R, row.Color.G, row.Color.B, row.Start, row.End})
					writer.WriteFloat(value);
				writer.WriteUInt32((row.Enabled ? 1u : 0u) | (haze ? 0x100u : 0u));
				if (haze) writer.WriteFloat(row.HazeDistance);
			}
		}

		void ReadFogEffects(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<FogEffect *>(destination);
			for (size_t index = 0; index < count; index++) {
				FogEffect &row = rows[index];
				for (float *value : {&row.Color.R, &row.Color.G, &row.Color.B, &row.Start, &row.End})
					*value = reader.ReadFloat();
				const uint32_t flags = reader.ReadUInt32();
				row.Enabled = (flags & 0xffu) != 0;
				row.HazeDistance = (flags & 0xff00u) != 0 ? reader.ReadFloat() : 0.0f;
			}
		}

		// The word a `Constraint` row opens with. A row from before the actuator
		// fields opens with its first attachment's id instead, and no entity has
		// this one.
		constexpr uint64_t CONSTRAINT_ROW = 0xffffffff434f4e31ull;

		// The smallest `Constraint` row that can be read, which is the older one.
		constexpr size_t CONSTRAINT_BYTES = 120;

		void WriteConstraints(core::ByteWriter &writer, const void *source, size_t count) {
			const Constraint *rows = static_cast<const Constraint *>(source);
			for (size_t index = 0; index < count; index++) {
				const Constraint &row = rows[index];
				writer.WriteUInt64(CONSTRAINT_ROW);
				writer.WriteUInt64(row.Attachment0.Id);
				writer.WriteUInt64(row.Attachment1.Id);
				for (const float value :
					 {row.Target.Position.X,
					  row.Target.Position.Y,
					  row.Target.Position.Z,
					  row.Target.QuaternionX,
					  row.Target.QuaternionY,
					  row.Target.QuaternionZ,
					  row.Target.QuaternionW})
					writer.WriteFloat(value);
				for (const ConstraintMotion mode : row.Linear)
					writer.WriteUInt8(static_cast<uint8_t>(mode));
				for (const ConstraintMotion mode : row.Angular)
					writer.WriteUInt8(static_cast<uint8_t>(mode));
				writer.WriteBool(row.Enabled);
				writer.WriteUInt8(static_cast<uint8_t>(row.LinearActuator));
				writer.WriteUInt8(static_cast<uint8_t>(row.AngularActuator));
				writer.WriteBool(row.DisableCollisions);
				writer.WriteBool(row.Broken);
				writer.WriteUInt8(0);
				for (const auto *limits :
					 {&row.LinearLower, &row.LinearUpper, &row.AngularLower, &row.AngularUpper})
					for (const float limit : *limits)
						writer.WriteFloat(limit);
				for (const float value :
					 {row.Stiffness,
					  row.Damping,
					  row.MaxForce,
					  row.MaxTorque,
					  row.LinearVelocity,
					  row.AngularVelocity,
					  row.BreakForce,
					  row.BreakTorque})
					writer.WriteFloat(value);
			}
		}

		// Reads either row. They are one layout, except that the older one has
		// neither the opening word nor the last four floats, and zeros where the
		// actuators and flags are, which is their default.
		void ReadConstraints(core::ByteReader &reader, void *destination, size_t count) {
			if (count > reader.Remaining() / CONSTRAINT_BYTES) {
				reader.Fail();
				return;
			}
			Constraint *rows = static_cast<Constraint *>(destination);
			for (size_t index = 0; index < count; index++) {
				Constraint row;
				const uint64_t opening = reader.ReadUInt64();
				const bool current = opening == CONSTRAINT_ROW;
				row.Attachment0 = ecs::Entity{current ? reader.ReadUInt64() : opening};
				row.Attachment1 = ecs::Entity{reader.ReadUInt64()};
				for (float *value :
					 {&row.Target.Position.X,
					  &row.Target.Position.Y,
					  &row.Target.Position.Z,
					  &row.Target.QuaternionX,
					  &row.Target.QuaternionY,
					  &row.Target.QuaternionZ,
					  &row.Target.QuaternionW})
					*value = reader.ReadFloat();
				uint8_t modes[CONSTRAINT_AXES * 2] = {};
				bool known = true;
				for (uint8_t &mode : modes) {
					mode = reader.ReadUInt8();
					known = known && mode <= static_cast<uint8_t>(ConstraintMotion::Free);
				}
				for (size_t axis = 0; axis < CONSTRAINT_AXES; axis++) {
					row.Linear[axis] = static_cast<ConstraintMotion>(modes[axis]);
					row.Angular[axis] = static_cast<ConstraintMotion>(modes[CONSTRAINT_AXES + axis]);
				}
				row.Enabled = reader.ReadUInt8() != 0;
				const uint8_t linear = reader.ReadUInt8();
				const uint8_t angular = reader.ReadUInt8();
				known = known && linear <= static_cast<uint8_t>(ConstraintActuator::Servo) &&
						angular <= static_cast<uint8_t>(ConstraintActuator::Servo);
				row.LinearActuator = static_cast<ConstraintActuator>(linear);
				row.AngularActuator = static_cast<ConstraintActuator>(angular);
				row.DisableCollisions = reader.ReadUInt8() != 0;
				row.Broken = reader.ReadUInt8() != 0;
				reader.ReadUInt8();
				if (!known) {
					reader.Fail();
					return;
				}
				for (auto *limits :
					 {&row.LinearLower, &row.LinearUpper, &row.AngularLower, &row.AngularUpper})
					for (float &limit : *limits)
						limit = reader.ReadFloat();
				for (float *value : {&row.Stiffness, &row.Damping, &row.MaxForce, &row.MaxTorque})
					*value = reader.ReadFloat();
				if (current)
					for (float *value :
						 {&row.LinearVelocity, &row.AngularVelocity, &row.BreakForce, &row.BreakTorque})
						*value = reader.ReadFloat();
				rows[index] = row;
			}
		}

		void WriteRenderEffects(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *effects = static_cast<const RenderEffects *>(source);
			for (size_t index = 0; index < count; index++) {
				for (const RenderEffectAttachment &attachment : effects[index].Attachments) {
					writer.WriteName(attachment.Node);
					writer.WriteUInt32(attachment.SelectionMask);
					writer.WriteUInt32(attachment.Order);
					writer.WriteUInt32(attachment.Revision);
					writer.WriteUInt8(static_cast<uint8_t>(attachment.Stage));
					writer.WriteBool(attachment.Enabled);
				}
				writer.WriteUInt8(effects[index].Count);
			}
		}

		void ReadRenderEffects(core::ByteReader &reader, void *destination, size_t count) {
			auto *effects = static_cast<RenderEffects *>(destination);
			for (size_t index = 0; index < count; index++) {
				for (RenderEffectAttachment &attachment : effects[index].Attachments) {
					attachment.Node = reader.ReadName();
					attachment.SelectionMask = reader.ReadUInt32();
					attachment.Order = reader.ReadUInt32();
					attachment.Revision = reader.ReadUInt32();
					const uint8_t stage = reader.ReadUInt8();
					attachment.Stage = stage <= static_cast<uint8_t>(RenderEffectStage::PostProcess)
										   ? static_cast<RenderEffectStage>(stage)
										   : RenderEffectStage::PostProcess;
					attachment.Enabled = reader.ReadBool();
				}
				effects[index].Count = std::min<uint8_t>(
					reader.ReadUInt8(), static_cast<uint8_t>(MAX_RENDER_EFFECT_ATTACHMENTS)
				);
			}
		}

		void ReadAutoMeshLods(core::ByteReader &reader, void *destination, size_t count) {
			auto *ladders = static_cast<LODAuto *>(destination);
			for (size_t index = 0; index < count; index++) {
				LODAuto &ladder = ladders[index];
				for (size_t level = 0; level < LOD_LEVELS - 1; level++) {
					ladder.Meshes[level] = reader.ReadName();
					ladder.Ratios[level] = reader.ReadFloat();
				}
				ladder.TargetQuadArea = reader.ReadFloat();
				ladder.Billboard = reader.ReadName();

				// Clamped on read rather than trusted, because a strategy past the
				// end of the enum is a `switch` falling through to whatever the
				// compiler chose. `SelectLevel` clamps `Levels` itself for the
				// same reason, so this only has to keep the enum honest.
				const uint8_t strategy = reader.ReadUInt8();
				ladder.Strategy = strategy <= static_cast<uint8_t>(LodStrategy::Reduced)
									  ? static_cast<LodStrategy>(strategy)
									  : LodStrategy::None;
				ladder.Levels = reader.ReadUInt8();
			}
		}

		void ReadCustomMeshLods(core::ByteReader &reader, void *destination, size_t count) {
			auto *ladders = static_cast<LODCustom *>(destination);
			for (size_t index = 0; index < count; index++) {
				LODCustom &ladder = ladders[index];
				for (size_t level = 0; level < LOD_LEVELS - 1; level++) {
					ladder.Meshes[level] = reader.ReadName();
					ladder.Ratios[level] = reader.ReadFloat();
				}
				ladder.TargetQuadArea = reader.ReadFloat();
				ladder.Billboard = reader.ReadName();
				ladder.Levels = reader.ReadUInt8();
			}
		}

		void ReadLodSettings(core::ByteReader &reader, void *destination, size_t count) {
			auto *settings = static_cast<LODSettings *>(destination);
			for (size_t index = 0; index < count; index++) {
				for (float &distance : settings[index].MinimumDistances) {
					distance = reader.ReadFloat();
				}
			}
		}

		void WriteTerrains(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *recipes = static_cast<const Terrain *>(source);
			for (size_t index = 0; index < count; index++) {
				const Terrain &recipe = recipes[index];
				writer.WriteUInt64(recipe.Seed);
				writer.WriteName(recipe.Generator);
				writer.WriteFloat(recipe.ChunkExtent);
				writer.WriteFloat(recipe.VerticalExtent);
				writer.WriteFloat(recipe.ViewDistance);
				writer.WriteUInt16(recipe.ChunkResolution);
				writer.WriteBool(recipe.Enabled);
			}
		}

		void ReadTerrains(core::ByteReader &reader, void *destination, size_t count) {
			auto *recipes = static_cast<Terrain *>(destination);
			for (size_t index = 0; index < count; index++) {
				Terrain &recipe = recipes[index];
				recipe.Seed = reader.ReadUInt64();
				recipe.Generator = reader.ReadName();
				recipe.ChunkExtent = reader.ReadFloat();
				recipe.VerticalExtent = reader.ReadFloat();
				recipe.ViewDistance = reader.ReadFloat();
				recipe.ChunkResolution = reader.ReadUInt16();
				recipe.Enabled = reader.ReadBool();
			}
		}

		void WriteSkyboxTextures(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *skyboxes = static_cast<const SkyboxTextures *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(skyboxes[index].Front);
				writer.WriteName(skyboxes[index].Back);
				writer.WriteName(skyboxes[index].Left);
				writer.WriteName(skyboxes[index].Right);
				writer.WriteName(skyboxes[index].Up);
				writer.WriteName(skyboxes[index].Down);
				writer.WriteBool(skyboxes[index].Enabled);
			}
		}

		void ReadSkyboxTextures(core::ByteReader &reader, void *destination, size_t count) {
			auto *skyboxes = static_cast<SkyboxTextures *>(destination);
			for (size_t index = 0; index < count; index++) {
				skyboxes[index].Front = reader.ReadName();
				skyboxes[index].Back = reader.ReadName();
				skyboxes[index].Left = reader.ReadName();
				skyboxes[index].Right = reader.ReadName();
				skyboxes[index].Up = reader.ReadName();
				skyboxes[index].Down = reader.ReadName();
				skyboxes[index].Enabled = reader.ReadBool();
			}
		}

		void WriteSkyboxCompute(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *skies = static_cast<const SkyboxCompute *>(source);
			for (size_t index = 0; index < count; index++) {
				const SkyboxCompute &sky = skies[index];
				writer.WriteFloat(sky.Zenith.R);
				writer.WriteFloat(sky.Zenith.G);
				writer.WriteFloat(sky.Zenith.B);
				writer.WriteFloat(sky.Horizon.R);
				writer.WriteFloat(sky.Horizon.G);
				writer.WriteFloat(sky.Horizon.B);
				writer.WriteFloat(sky.Ground.R);
				writer.WriteFloat(sky.Ground.G);
				writer.WriteFloat(sky.Ground.B);
				// Retired star density slot; stars are a separate StarsEffect.
				writer.WriteFloat(0.0f);
				writer.WriteFloat(sky.SunSize);
				writer.WriteUInt32(sky.Seed);
				writer.WriteName(core::Name(Describe(sky.Shader)));
				writer.WriteBool(sky.Enabled);
			}
		}

		void ReadSkyboxCompute(core::ByteReader &reader, void *destination, size_t count) {
			auto *skies = static_cast<SkyboxCompute *>(destination);
			for (size_t index = 0; index < count; index++) {
				SkyboxCompute &sky = skies[index];
				sky.Zenith = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				sky.Horizon = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				sky.Ground = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				reader.ReadFloat();
				sky.SunSize = reader.ReadFloat();
				sky.Seed = reader.ReadUInt32();
				sky.Shader = SkyboxComputeShaderFromName(reader.ReadName());
				sky.Enabled = reader.ReadBool();
			}
		}

		void WriteWeatherCompute(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *layers = static_cast<const WeatherCompute *>(source);
			for (size_t index = 0; index < count; ++index) {
				const auto &layer = layers[index];
				writer.WriteUInt32(5);
				writer.WriteFloat(layer.CellSizeMetres);
				writer.WriteFloat(layer.BaseHeightMetres);
				writer.WriteFloat(layer.ThicknessMetres);
				writer.WriteFloat(layer.ExtentMetres.X);
				writer.WriteFloat(layer.ExtentMetres.Y);
				writer.WriteFloat(layer.ExtentMetres.Z);
				writer.WriteUInt32(layer.Seed);
				writer.WriteUInt32(layer.AlgorithmVersion);
				writer.WriteUInt32(layer.DefinitionRevision);
				writer.WriteName(core::Name(Describe(layer.Mode)));
				writer.WriteFloat(layer.Coverage);
				writer.WriteFloat(layer.CondensateScale);
				writer.WriteFloat(layer.VapourMixingRatio);
				writer.WriteFloat(layer.VapourScale);
				writer.WriteFloat(layer.BaseTemperatureCelsius);
				writer.WriteFloat(layer.BasePressureHectopascals);
				writer.WriteFloat(layer.TemperatureLapseCelsiusPerKilometre);
				writer.WriteFloat(layer.TemperatureVariationCelsius);
				writer.WriteFloat(layer.PressureVariationHectopascals);
				writer.WriteFloat(layer.WindMetresPerSecond.X);
				writer.WriteFloat(layer.WindMetresPerSecond.Y);
				writer.WriteFloat(layer.WindMetresPerSecond.Z);
				writer.WriteFloat(layer.TurbulenceMetresPerSecond);
				writer.WriteFloat(layer.ShearMetresPerSecond);
				writer.WriteFloat(layer.LiftMetresPerSecond);
				writer.WriteUInt32(layer.FeatureCells);
				writer.WriteFloat(layer.FrontContrast);
				writer.WriteFloat(layer.GrowthRate);
				writer.WriteUInt32(layer.TickRate);
				writer.WriteFloat(layer.TimeScale);
				writer.WriteBool(layer.Paused);
				writer.WriteFloat(layer.MaintenanceSeconds);
				writer.WriteUInt32(layer.MaximumResidentBricks);
				writer.WriteUInt32(layer.MaximumLod);
				writer.WriteFloat(layer.LodError);
				writer.WriteBool(layer.ShadowsEnabled);
				writer.WriteFloat(layer.ShadowStrength);
				writer.WriteFloat(layer.ShadowDistanceMetres);
				writer.WriteUInt32(layer.ShadowResolution);
				writer.WriteUInt32(layer.ShadowCascades);
				writer.WriteFloat(layer.ShadowUpdateSeconds);
				writer.WriteFloat(layer.AtmosphereDensityStrength);
				writer.WriteFloat(layer.AtmosphereHazeStrength);
				writer.WriteFloat(layer.AtmosphereGlareSuppression);
				writer.WriteFloat(layer.FogStrength);
				writer.WriteFloat(layer.PrecipitationRate);
				writer.WriteFloat(layer.IceFraction);
				writer.WriteFloat(layer.StormIntensity);
				writer.WriteFloat(layer.HailIntensity);
				writer.WriteFloat(layer.LightningRate);
				writer.WriteName(layer.LayerName);
				writer.WriteBool(layer.Enabled);
				writer.WriteName(core::Name(Describe(layer.BoundaryX)));
				writer.WriteName(core::Name(Describe(layer.BoundaryZ)));
				writer.WriteName(core::Name(Describe(layer.TopBoundary)));
				writer.WriteUInt32(layer.TerrainRevision);
				writer.WriteFloat(layer.GroundVapourFluxKilogramsPerSquareMetreSecond);
				writer.WriteFloat(layer.RainFallSpeedMetresPerSecond);
				// Version 3: the presentation domain and its horizon distance.
				writer.WriteName(core::Name(Describe(layer.Domain)));
				writer.WriteFloat(layer.HorizonDistanceMetres);
				// Version 4: ambient dimming under cloud.
				writer.WriteFloat(layer.AmbientDimming);
				// Version 5: the sounding, storm cells, cold pool, front and rain evaporation.
				writer.WriteUInt32(layer.SoundingLevels);
				for (const WeatherLevel &level : layer.Levels) {
					writer.WriteFloat(level.AltitudeMetres);
					writer.WriteFloat(level.TemperatureCelsius);
					writer.WriteFloat(level.VapourMixingRatio);
					writer.WriteFloat(level.WindMetresPerSecond.X);
					writer.WriteFloat(level.WindMetresPerSecond.Y);
					writer.WriteFloat(level.WindMetresPerSecond.Z);
				}
				writer.WriteFloat(layer.CellStrength);
				writer.WriteFloat(layer.CellSpacingMetres);
				writer.WriteFloat(layer.CellLifetimeSeconds);
				writer.WriteFloat(layer.CellUpdraftMetresPerSecond);
				writer.WriteFloat(layer.ColdPoolCelsius);
				writer.WriteFloat(layer.ColdPoolDepthMetres);
				writer.WriteFloat(layer.FrontDropCelsius);
				writer.WriteFloat(layer.FrontHeadingDegrees);
				writer.WriteFloat(layer.FrontOffsetMetres);
				writer.WriteFloat(layer.FrontSpeedMetresPerSecond);
				writer.WriteFloat(layer.FrontWidthMetres);
				writer.WriteFloat(layer.RainEvaporation);
			}
		}

		void ReadWeatherCompute(core::ByteReader &reader, void *destination, size_t count) {
			if (count > reader.Remaining() / 203) {
				reader.Fail();
				return;
			}
			std::vector<WeatherCompute> candidate;
			candidate.reserve(count);
			for (size_t index = 0; index < count; ++index) {
				// An older version ends before the fields later ones append, which keep their defaults.
				const uint32_t version = reader.ReadUInt32();
				if (version < 2 || version > 5) {
					reader.Fail();
					return;
				}
				WeatherCompute layer;
				layer.CellSizeMetres = reader.ReadFloat();
				layer.BaseHeightMetres = reader.ReadFloat();
				layer.ThicknessMetres = reader.ReadFloat();
				layer.ExtentMetres = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				layer.Seed = reader.ReadUInt32();
				layer.AlgorithmVersion = reader.ReadUInt32();
				layer.DefinitionRevision = reader.ReadUInt32();
				if (!WeatherModeFromName(reader.ReadName(), layer.Mode)) {
					reader.Fail();
					return;
				}
				layer.Coverage = reader.ReadFloat();
				layer.CondensateScale = reader.ReadFloat();
				layer.VapourMixingRatio = reader.ReadFloat();
				layer.VapourScale = reader.ReadFloat();
				layer.BaseTemperatureCelsius = reader.ReadFloat();
				layer.BasePressureHectopascals = reader.ReadFloat();
				layer.TemperatureLapseCelsiusPerKilometre = reader.ReadFloat();
				layer.TemperatureVariationCelsius = reader.ReadFloat();
				layer.PressureVariationHectopascals = reader.ReadFloat();
				layer.WindMetresPerSecond = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				layer.TurbulenceMetresPerSecond = reader.ReadFloat();
				layer.ShearMetresPerSecond = reader.ReadFloat();
				layer.LiftMetresPerSecond = reader.ReadFloat();
				layer.FeatureCells = reader.ReadUInt32();
				layer.FrontContrast = reader.ReadFloat();
				layer.GrowthRate = reader.ReadFloat();
				layer.TickRate = reader.ReadUInt32();
				layer.TimeScale = reader.ReadFloat();
				const uint8_t paused = reader.ReadUInt8();
				if (paused > 1) {
					reader.Fail();
					return;
				}
				layer.Paused = paused != 0;
				layer.MaintenanceSeconds = reader.ReadFloat();
				layer.MaximumResidentBricks = reader.ReadUInt32();
				layer.MaximumLod = reader.ReadUInt32();
				layer.LodError = reader.ReadFloat();
				const uint8_t shadowsEnabled = reader.ReadUInt8();
				if (shadowsEnabled > 1) {
					reader.Fail();
					return;
				}
				layer.ShadowsEnabled = shadowsEnabled != 0;
				layer.ShadowStrength = reader.ReadFloat();
				layer.ShadowDistanceMetres = reader.ReadFloat();
				layer.ShadowResolution = reader.ReadUInt32();
				layer.ShadowCascades = reader.ReadUInt32();
				layer.ShadowUpdateSeconds = reader.ReadFloat();
				layer.AtmosphereDensityStrength = reader.ReadFloat();
				layer.AtmosphereHazeStrength = reader.ReadFloat();
				layer.AtmosphereGlareSuppression = reader.ReadFloat();
				layer.FogStrength = reader.ReadFloat();
				layer.PrecipitationRate = reader.ReadFloat();
				layer.IceFraction = reader.ReadFloat();
				layer.StormIntensity = reader.ReadFloat();
				layer.HailIntensity = reader.ReadFloat();
				layer.LightningRate = reader.ReadFloat();
				const auto layerName = reader.ReadString();
				if (layerName.empty() || layerName.size() > MAX_WEATHER_LAYER_NAME_BYTES) {
					reader.Fail();
					return;
				}
				layer.LayerName = core::Name(layerName);
				const uint8_t enabled = reader.ReadUInt8();
				if (enabled > 1) {
					reader.Fail();
					return;
				}
				layer.Enabled = enabled != 0;
				if (!WeatherBoundaryFromName(reader.ReadName(), layer.BoundaryX) ||
					!WeatherBoundaryFromName(reader.ReadName(), layer.BoundaryZ) ||
					!WeatherTopBoundaryFromName(reader.ReadName(), layer.TopBoundary)) {
					reader.Fail();
					return;
				}
				layer.TerrainRevision = reader.ReadUInt32();
				layer.GroundVapourFluxKilogramsPerSquareMetreSecond = reader.ReadFloat();
				layer.RainFallSpeedMetresPerSecond = reader.ReadFloat();
				if (version >= 3) {
					if (!WeatherDomainFromName(reader.ReadName(), layer.Domain)) {
						reader.Fail();
						return;
					}
					layer.HorizonDistanceMetres = reader.ReadFloat();
				}
				if (version >= 4) layer.AmbientDimming = reader.ReadFloat();
				if (version >= 5) {
					layer.SoundingLevels = reader.ReadUInt32();
					for (WeatherLevel &level : layer.Levels) {
						level.AltitudeMetres = reader.ReadFloat();
						level.TemperatureCelsius = reader.ReadFloat();
						level.VapourMixingRatio = reader.ReadFloat();
						level.WindMetresPerSecond = {
							reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()
						};
					}
					layer.CellStrength = reader.ReadFloat();
					layer.CellSpacingMetres = reader.ReadFloat();
					layer.CellLifetimeSeconds = reader.ReadFloat();
					layer.CellUpdraftMetresPerSecond = reader.ReadFloat();
					layer.ColdPoolCelsius = reader.ReadFloat();
					layer.ColdPoolDepthMetres = reader.ReadFloat();
					layer.FrontDropCelsius = reader.ReadFloat();
					layer.FrontHeadingDegrees = reader.ReadFloat();
					layer.FrontOffsetMetres = reader.ReadFloat();
					layer.FrontSpeedMetresPerSecond = reader.ReadFloat();
					layer.FrontWidthMetres = reader.ReadFloat();
					layer.RainEvaporation = reader.ReadFloat();
				}
				if (reader.Failed() || !ValidWeatherCompute(layer)) {
					reader.Fail();
					return;
				}
				candidate.push_back(layer);
			}
			auto *layers = static_cast<WeatherCompute *>(destination);
			std::copy(candidate.begin(), candidate.end(), layers);
		}

		void WriteWeatherAcceptedDefinitions(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *definitions = static_cast<const WeatherAcceptedDefinition *>(source);
			for (size_t index = 0; index < count; ++index) {
				writer.WriteUInt32(2);
				WriteWeatherCompute(writer, &definitions[index].Controls, 1);
				writer.WriteString(definitions[index].Layer);
			}
		}

		void ReadWeatherAcceptedDefinitions(core::ByteReader &reader, void *destination, size_t count) {
			if (count > reader.Remaining() / 211) {
				reader.Fail();
				return;
			}
			std::vector<WeatherAcceptedDefinition> candidate(count);
			for (auto &definition : candidate) {
				if (reader.ReadUInt32() != 2) {
					reader.Fail();
					return;
				}
				ReadWeatherCompute(reader, &definition.Controls, 1);
				const auto layer = reader.ReadString();
				if (reader.Failed() || layer.size() > MAX_WEATHER_STREAM_LAYER_BYTES) {
					reader.Fail();
					return;
				}
				definition.Layer = layer;
			}
			auto *definitions = static_cast<WeatherAcceptedDefinition *>(destination);
			std::copy(candidate.begin(), candidate.end(), definitions);
		}

		// Starts a cloud or volume row that ends with how light spreads through it. The first
		// word of an older row is a cell size or a colour, which is never this not-a-number.
		constexpr uint32_t MEDIUM_SCATTER_ROW_MARK = 0xFFFFFFFEu;

		void WriteCloudCompute(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *clouds = static_cast<const CloudCompute *>(source);
			for (size_t index = 0; index < count; index++) {
				const CloudCompute &cloud = clouds[index];
				writer.WriteUInt32(MEDIUM_SCATTER_ROW_MARK);
				writer.WriteFloat(cloud.CellSize);
				writer.WriteFloat(cloud.Detail);
				writer.WriteFloat(cloud.Height);
				writer.WriteFloat(cloud.Thickness);
				writer.WriteUInt32(cloud.Seed);
				writer.WriteUInt32(cloud.Steps);
				writer.WriteName(core::Name(Describe(cloud.Shader)));
				// Retired compute switch slot; the cloud's one `Enabled` is on `Clouds`.
				writer.WriteBool(true);
				writer.WriteFloat(cloud.Scattering);
			}
		}

		void ReadCloudCompute(core::ByteReader &reader, void *destination, size_t count) {
			auto *clouds = static_cast<CloudCompute *>(destination);
			for (size_t index = 0; index < count; index++) {
				CloudCompute &cloud = clouds[index];
				const uint32_t first = reader.ReadUInt32();
				const bool scatters = first == MEDIUM_SCATTER_ROW_MARK;
				cloud.CellSize = scatters ? reader.ReadFloat() : std::bit_cast<float>(first);
				cloud.Detail = reader.ReadFloat();
				cloud.Height = reader.ReadFloat();
				cloud.Thickness = reader.ReadFloat();
				cloud.Seed = reader.ReadUInt32();
				cloud.Steps = reader.ReadUInt32();
				cloud.Shader = CloudComputeShaderFromName(reader.ReadName());
				reader.ReadBool();
				cloud.Scattering = scatters ? reader.ReadFloat() : 0.0f;
			}
		}

		// The words of a `Volume` row before its spread of light, which are the whole of an
		// older row, saved as it lay in memory.
		constexpr size_t VOLUME_ROW_WORDS = offsetof(Volume, Scattering) / sizeof(uint32_t);
		static_assert(sizeof(Volume) == (VOLUME_ROW_WORDS + 1) * sizeof(uint32_t));

		void WriteVolumes(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *volumes = static_cast<const Volume *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt32(MEDIUM_SCATTER_ROW_MARK);
				writer.WriteRaw(&volumes[index], sizeof(Volume));
			}
		}

		void ReadVolumes(core::ByteReader &reader, void *destination, size_t count) {
			auto *volumes = static_cast<Volume *>(destination);
			for (size_t index = 0; index < count; index++) {
				std::array<uint32_t, VOLUME_ROW_WORDS + 1> words{};
				words[0] = reader.ReadUInt32();
				const bool scatters = words[0] == MEDIUM_SCATTER_ROW_MARK;
				if (scatters) words[0] = reader.ReadUInt32();
				const size_t held = scatters ? words.size() : VOLUME_ROW_WORDS;
				reader.ReadRaw(words.data() + 1, (held - 1) * sizeof(uint32_t));
				// Of an unknown row only the switch could be a value its type does not have.
				auto &enabled = reinterpret_cast<uint8_t *>(words.data())[offsetof(Volume, Enabled)];
				enabled = enabled != 0 ? 1 : 0;
				std::memcpy(static_cast<void *>(&volumes[index]), words.data(), sizeof(Volume));
			}
		}

		void WriteGpuParticleSource(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *sources = static_cast<const GpuParticleSource *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt64(sources[index].Source.Id);
				writer.WriteFloat(sources[index].Scale);
			}
		}

		void ReadGpuParticleSource(core::ByteReader &reader, void *destination, size_t count) {
			auto *sources = static_cast<GpuParticleSource *>(destination);
			for (size_t index = 0; index < count; index++) {
				sources[index].Source = ecs::Entity{reader.ReadUInt64()};
				sources[index].Scale = reader.ReadFloat();
			}
		}

		void WriteVolumeSource(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *sources = static_cast<const VolumeSource *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt64(sources[index].Source.Id);
				writer.WriteFloat(sources[index].Scale);
				writer.WriteUInt8(static_cast<uint8_t>(sources[index].Channel));
			}
		}

		void ReadVolumeSource(core::ByteReader &reader, void *destination, size_t count) {
			auto *sources = static_cast<VolumeSource *>(destination);
			for (size_t index = 0; index < count; index++) {
				sources[index].Source = ecs::Entity{reader.ReadUInt64()};
				sources[index].Scale = reader.ReadFloat();
				const uint8_t channel = reader.ReadUInt8();
				sources[index].Channel = channel <= static_cast<uint8_t>(VolumeChannel::Debris)
											 ? static_cast<VolumeChannel>(channel)
											 : VolumeChannel::Fog;
			}
		}

		void WritePhysicalParticleSource(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *sources = static_cast<const PhysicalParticleSource *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt64(sources[index].Source.Id);
				writer.WriteFloat(sources[index].Scale);
				writer.WriteFloat(sources[index].WindResponse);
				writer.WriteUInt8(static_cast<uint8_t>(sources[index].Channel));
			}
		}

		void ReadPhysicalParticleSource(core::ByteReader &reader, void *destination, size_t count) {
			auto *sources = static_cast<PhysicalParticleSource *>(destination);
			for (size_t index = 0; index < count; index++) {
				sources[index].Source = ecs::Entity{reader.ReadUInt64()};
				sources[index].Scale = reader.ReadFloat();
				sources[index].WindResponse = reader.ReadFloat();
				const uint8_t channel = reader.ReadUInt8();
				sources[index].Channel = channel <= static_cast<uint8_t>(ParticleChannel::Debris)
											 ? static_cast<ParticleChannel>(channel)
											 : ParticleChannel::Hail;
			}
		}

		void WriteCloudSource(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *sources = static_cast<const CloudSource *>(source);
			for (size_t index = 0; index < count; index++)
				writer.WriteUInt64(sources[index].Source.Id);
		}

		void ReadCloudSource(core::ByteReader &reader, void *destination, size_t count) {
			auto *sources = static_cast<CloudSource *>(destination);
			for (size_t index = 0; index < count; index++)
				sources[index].Source = ecs::Entity{reader.ReadUInt64()};
		}

		void WriteCloudShadows(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *shadows = static_cast<const CloudShadows *>(source);
			for (size_t index = 0; index < count; index++) {
				const CloudShadows &shadow = shadows[index];
				writer.WriteFloat(shadow.Strength);
				writer.WriteFloat(shadow.DistanceMetres);
				writer.WriteUInt32(shadow.Resolution);
				writer.WriteUInt32(shadow.Cascades);
				writer.WriteFloat(shadow.UpdateSeconds);
				writer.WriteBool(shadow.Enabled);
			}
		}

		void ReadCloudShadows(core::ByteReader &reader, void *destination, size_t count) {
			auto *shadows = static_cast<CloudShadows *>(destination);
			for (size_t index = 0; index < count; index++) {
				CloudShadows shadow;
				shadow.Strength = reader.ReadFloat();
				shadow.DistanceMetres = reader.ReadFloat();
				shadow.Resolution = reader.ReadUInt32();
				shadow.Cascades = reader.ReadUInt32();
				shadow.UpdateSeconds = reader.ReadFloat();
				shadow.Enabled = reader.ReadBool();
				shadows[index] = Clamped(shadow);
			}
		}

		void WriteCloudRain(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rains = static_cast<const CloudRain *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteFloat(rains[index].Strength);
				writer.WriteBool(rains[index].Enabled);
			}
		}

		void ReadCloudRain(core::ByteReader &reader, void *destination, size_t count) {
			auto *rains = static_cast<CloudRain *>(destination);
			for (size_t index = 0; index < count; index++) {
				CloudRain rain;
				rain.Strength = reader.ReadFloat();
				rain.Enabled = reader.ReadBool();
				rains[index] = Clamped(rain);
			}
		}

		void WriteAtmosphereProcedural(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *atmospheres = static_cast<const AtmosphereProcedural *>(source);
			for (size_t index = 0; index < count; index++) {
				const AtmosphereProcedural &atmosphere = atmospheres[index];
				writer.WriteFloat(atmosphere.PlanetRadius);
				writer.WriteFloat(atmosphere.Height);
				writer.WriteFloat(atmosphere.Rayleigh);
				writer.WriteFloat(atmosphere.Mie);
				writer.WriteUInt32(atmosphere.Samples);
				writer.WriteName(core::Name(Describe(atmosphere.Shader)));
				writer.WriteBool(atmosphere.Enabled);
			}
		}

		void ReadAtmosphereProcedural(core::ByteReader &reader, void *destination, size_t count) {
			auto *atmospheres = static_cast<AtmosphereProcedural *>(destination);
			for (size_t index = 0; index < count; index++) {
				AtmosphereProcedural &atmosphere = atmospheres[index];
				atmosphere.PlanetRadius = reader.ReadFloat();
				atmosphere.Height = reader.ReadFloat();
				atmosphere.Rayleigh = reader.ReadFloat();
				atmosphere.Mie = reader.ReadFloat();
				atmosphere.Samples = reader.ReadUInt32();
				atmosphere.Shader = AtmosphereProceduralShaderFromName(reader.ReadName());
				atmosphere.Enabled = reader.ReadBool();
			}
		}

		void WriteTexts(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *texts = static_cast<const TextContent *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteString(texts[index].Value);
			}
		}

		void ReadTexts(core::ByteReader &reader, void *destination, size_t count) {
			auto *texts = static_cast<TextContent *>(destination);
			for (size_t index = 0; index < count; index++) {
				texts[index].Value = std::string(reader.ReadString());
			}
		}

		// `PlayerIdentity::DisplayName` is a `core::Name`, so this pair exists
		// for the reason the paragraph at the top of this file gives: the raw
		// object representation would write the id this process happened to
		// assign, and a reading process would resolve it to whatever string took
		// the same number. A player called somebody else is a file that loads
		// and is wrong.
		// A tick's worth of arrivals and departures, drained by whoever fires
		// signals - so a saved world holding last session's list would deliver a
		// `CharacterAdded` for a body that no longer exists. Written as nothing
		// and read back empty, which is `RenderedSignature`'s pair.
		void WriteCharacterChanges(core::ByteWriter &, const void *, size_t) {}

		void ReadCharacterChanges(core::ByteReader &, void *destination, size_t count) {
			auto *changes = static_cast<CharacterChanges *>(destination);
			for (size_t index = 0; index < count; index++) {
				changes[index] = CharacterChanges{};
			}
		}

		// A preset name crosses as text, never as its process-local id.
		void WriteCharacterOutfits(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *outfits = static_cast<const CharacterOutfit *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(outfits[index].Preset);
			}
		}

		void ReadCharacterOutfits(core::ByteReader &reader, void *destination, size_t count) {
			auto *outfits = static_cast<CharacterOutfit *>(destination);
			for (size_t index = 0; index < count; index++) {
				outfits[index].Preset = reader.ReadName();
			}
		}

		// Names as text, counts bounded on read so a hostile row cannot index
		// past either array.
		void WriteCharacterStates(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *states = static_cast<const CharacterState *>(source);
			for (size_t index = 0; index < count; index++) {
				const CharacterState &state = states[index];
				writer.WriteName(state.Name);
				writer.WriteName(state.Previous);
				writer.WriteFloat(state.Elapsed);
				writer.WriteUInt32(state.Revision);
				writer.WriteUInt8(state.RequestCount);
				for (size_t at = 0; at < state.RequestCount; at++)
					writer.WriteName(state.Requests[at]);
				writer.WriteUInt8(state.DisabledCount);
				for (size_t at = 0; at < state.DisabledCount; at++)
					writer.WriteName(state.Disabled[at]);
			}
		}

		void ReadCharacterStates(core::ByteReader &reader, void *destination, size_t count) {
			auto *states = static_cast<CharacterState *>(destination);
			for (size_t index = 0; index < count; index++) {
				CharacterState state;
				state.Name = reader.ReadName();
				state.Previous = reader.ReadName();
				state.Elapsed = reader.ReadFloat();
				state.Revision = reader.ReadUInt32();
				const uint8_t requests = reader.ReadUInt8();
				for (size_t at = 0; at < requests; at++) {
					const core::Name name = reader.ReadName();
					if (at < MAXIMUM_STATE_REQUESTS) state.Requests[state.RequestCount++] = name;
				}
				const uint8_t disabled = reader.ReadUInt8();
				for (size_t at = 0; at < disabled; at++) {
					const core::Name name = reader.ReadName();
					if (at < MAXIMUM_DISABLED_STATES) state.Disabled[state.DisabledCount++] = name;
				}
				if (!std::isfinite(state.Elapsed) || state.Elapsed < 0.0f) state.Elapsed = 0.0f;
				states[index] = state;
			}
		}

		void WritePlayerIdentities(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *identities = static_cast<const PlayerIdentity *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteInt64(identities[index].UserId);
				writer.WriteName(identities[index].DisplayName);
				writer.WriteFloat(identities[index].RespawnTime);
			}
		}

		void ReadPlayerIdentities(core::ByteReader &reader, void *destination, size_t count) {
			auto *identities = static_cast<PlayerIdentity *>(destination);
			for (size_t index = 0; index < count; index++) {
				identities[index].UserId = reader.ReadInt64();
				identities[index].DisplayName = reader.ReadName();
				identities[index].RespawnTime = reader.ReadFloat();
			}
		}

		void WriteVisuals(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *visuals = static_cast<const Visual *>(source);
			for (size_t index = 0; index < count; index++) {
				const Visual &visual = visuals[index];
				writer.WriteFloat(visual.Tint.R);
				writer.WriteFloat(visual.Tint.G);
				writer.WriteFloat(visual.Tint.B);
				writer.WriteName(visual.Mesh);
				writer.WriteBool(visual.Visible);

				// **Written, and forgetting to would be this function's own
				// documented failure mode repeating.** See the paragraph below:
				// two fields added to `Visual` crossed for free everywhere except
				// here and silently reset on every load. A part whose `Fitted`
				// reset would be reshaped the next time its mesh arrived.
				writer.WriteName(visual.Fitted);
				writer.WriteUInt32(visual.RenderFeatures.Enable);
				writer.WriteUInt32(visual.RenderFeatures.Disable);

				// **Added at v0.7, and the reason it was missing is the reason
				// a custom serialiser is dangerous.** A field added to a type
				// with a generated serialiser crosses for free; a field added to
				// one with a hand-written pair crosses only if somebody
				// remembers, and nothing in the build checks. `Transparency` and
				// `Surface` both landed after this function was written and
				// both silently reset to their defaults on every load -
				// invisible for a part that was opaque anyway, and a glass pane
				// that turned solid the first time a world was saved and
				// reopened. `mono.client/tests/Presentation.cpp` is the check
				// that would have caught it, and now does.
				writer.WriteFloat(visual.Transparency);

				// **Sixteen bits, because the field is sixteen bits.** It was
				// written and read as an `int8_t` from v0.7 to v0.19, and
				// `Visual::Surface` was widened to `int16_t` at v0.17
				// *expressly* to lift a ceiling of a hundred and twenty-seven
				// mirrors - so every slot index from 128 up was silently
				// truncated on the way into a file and read back as some other
				// pane, or as -1. The paragraph above is about a field that
				// crosses only if somebody remembers; this is the same failure
				// one step further on, where somebody remembered the field and
				// not its width.
				writer.WriteInt16(visual.Surface);

				// Added at v0.7 beside the shadow pass that reads it, and
				// written here in the same breath rather than a release later -
				// which is the whole lesson of the paragraph above.
				writer.WriteBool(visual.CastShadow);

				// Added at v0.12, in the same breath, for the same reason. A
				// part somebody locked and then saved would otherwise come back
				// grabbable, which is the one thing locking it was for.
				writer.WriteBool(visual.Locked);
			}
		}

		void ReadVisuals(core::ByteReader &reader, void *destination, size_t count) {
			auto *visuals = static_cast<Visual *>(destination);
			for (size_t index = 0; index < count; index++) {
				Visual &visual = visuals[index];
				visual.Tint.R = reader.ReadFloat();
				visual.Tint.G = reader.ReadFloat();
				visual.Tint.B = reader.ReadFloat();
				visual.Mesh = reader.ReadName();
				visual.Visible = reader.ReadBool();
				visual.Fitted = reader.ReadName();
				visual.RenderFeatures.Enable = reader.ReadUInt32();
				visual.RenderFeatures.Disable = reader.ReadUInt32();
				visual.Transparency = reader.ReadFloat();
				visual.Surface = reader.ReadInt16();
				visual.CastShadow = reader.ReadBool();
				visual.Locked = reader.ReadBool();
			}
		}

		// **A `LocalTransparency` is a fact about this viewer, and its
		// serialisation says so by writing nothing.**
		//
		// A saved world holding last session's camera-occlusion fade would
		// reopen with a wall standing there permanently half-transparent, for
		// a poppercam that has not run a single frame yet - the same shape of
		// bug `RenderedSignature`'s own comment warns against, one row up. The
		// reader resets every row to the default rather than reading any bytes
		// at all, so a fresh load always starts from "nothing is faded" and
		// the very next camera pass decides the truth from there.
		// A fit box is the writing machine's own; a save holds none.
		void WriteEditableMeshFits(core::ByteWriter &, const void *, size_t) {}

		void ReadEditableMeshFits(core::ByteReader &, void *destination, size_t count) {
			auto *values = static_cast<EditableMeshFit *>(destination);
			for (size_t index = 0; index < count; index++)
				values[index] = EditableMeshFit{};
		}

		// A chunk record is the writing machine's own; a restored one reads as
		// stale, so `StreamTerrain` rebuilds it from the recipe.
		void WriteTerrainChunks(core::ByteWriter &, const void *, size_t) {}

		void ReadTerrainChunks(core::ByteReader &, void *destination, size_t count) {
			auto *values = static_cast<TerrainChunk *>(destination);
			for (size_t index = 0; index < count; index++)
				values[index] = TerrainChunk{};
		}

		// **A camera, in the form old snapshots hold.** The first forty bytes are what
		// `Camera` was before it had a projection and tag filters. The first reserved
		// byte was always zero there, so a one says the rest follows. A plain
		// perspective camera is still written as it always was.
		constexpr size_t PLAIN_CAMERA_BYTES = offsetof(Camera, ShowTags);
		constexpr size_t LENS_BYTES = sizeof(Camera) - PLAIN_CAMERA_BYTES;
		static_assert(PLAIN_CAMERA_BYTES == 40);

		void WriteCameras(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *cameras = static_cast<const Camera *>(source);
			static const Camera PLAIN;
			for (size_t index = 0; index < count; index++) {
				Camera camera = cameras[index];
				const std::byte *lens = reinterpret_cast<const std::byte *>(&camera) + PLAIN_CAMERA_BYTES;
				const bool whole =
					std::memcmp(
						lens, reinterpret_cast<const std::byte *>(&PLAIN) + PLAIN_CAMERA_BYTES, LENS_BYTES
					) != 0;
				camera.Reserved[0] = whole ? 1 : 0;
				writer.WriteRaw(&camera, whole ? sizeof(Camera) : PLAIN_CAMERA_BYTES);
			}
		}

		void ReadCameras(core::ByteReader &reader, void *destination, size_t count) {
			auto *cameras = static_cast<Camera *>(destination);
			for (size_t index = 0; index < count; index++) {
				Camera camera;
				auto *bytes = reinterpret_cast<std::byte *>(&camera);
				reader.ReadRaw(bytes, PLAIN_CAMERA_BYTES);
				if (camera.Reserved[0] == 1) reader.ReadRaw(bytes + PLAIN_CAMERA_BYTES, LENS_BYTES);
				if (camera.Reserved[0] > 1 || camera.Projection > CameraProjection::Oblique) reader.Fail();
				camera.Reserved[0] = 0;
				// The height and the slant have a range for scripts too. The others have
				// none, so what arrives there only has to be a number.
				constexpr float ANY = std::numeric_limits<float>::max();
				const Camera usual;
				const auto hold = [](float &value, float low, float high, float otherwise) {
					value = std::isfinite(value) ? std::clamp(value, low, high) : otherwise;
				};
				hold(camera.FieldOfViewRadians, -ANY, ANY, usual.FieldOfViewRadians);
				hold(camera.NearPlane, -ANY, ANY, usual.NearPlane);
				hold(camera.FarPlane, -ANY, ANY, usual.FarPlane);
				hold(camera.OrthographicSize, 0.001f, 1.0e6f, usual.OrthographicSize);
				hold(camera.ObliqueAngleRadians, -ANY, ANY, usual.ObliqueAngleRadians);
				hold(camera.ObliqueDepth, 0.0f, 4.0f, usual.ObliqueDepth);
				hold(camera.ObliqueDistance, -ANY, ANY, usual.ObliqueDistance);
				cameras[index] = reader.Failed() ? Camera{} : camera;
			}
		}

		void WriteLocalTransparencies(core::ByteWriter &, const void *, size_t) {}

		void ReadLocalTransparencies(core::ByteReader &, void *destination, size_t count) {
			auto *values = static_cast<LocalTransparency *>(destination);
			for (size_t index = 0; index < count; index++) {
				values[index] = LocalTransparency{};
			}
		}

		void WriteLocalReveals(core::ByteWriter &, const void *, size_t) {}

		// A restored world has no viewer yet, so nothing is revealed: a share of 0.
		void ReadLocalReveals(core::ByteReader &, void *destination, size_t count) {
			std::fill_n(static_cast<LocalReveal *>(destination), count, LocalReveal{0.0f});
		}

		// **A `RenderedSignature` is derived state, and its serialisation says
		// so by writing nothing.**
		//
		// It is not merely redundant to save - it is dangerous. The stamp says
		// "the walk has already been run against a tree that folds to this",
		// and a world restored from a snapshot has had no walk run against it
		// at all. Carrying a live value across a load would let the very first
		// `SyncRendered` match, skip, and leave the tag as whatever the file
		// happened to hold. The symptom is a loaded game that renders wrong
		// once, and nothing in the frame it renders wrong in explains why.
		//
		// So the reader zeroes the whole thing rather than reading anything:
		// `Fresh` back to zero is what forces the first sync after a load to be
		// a real one. `engine::render::DrawList` writes nothing for the related but
		// weaker reason that its value is recomputed before anybody looks.
		void WriteRenderedSignatures(core::ByteWriter &, const void *, size_t) {}

		// `WorldMembershipMemo` is derived for the same reason and resets the
		// same way: the first `SyncWorldMembership` after a load must walk.
		void WriteWorldMembershipMemos(core::ByteWriter &, const void *, size_t) {}
		void ReadWorldMembershipMemos(core::ByteReader &, void *destination, size_t count) {
			auto *memos = static_cast<WorldMembershipMemo *>(destination);
			for (size_t index = 0; index < count; index++) {
				memos[index] = WorldMembershipMemo{};
			}
		}

		void ReadRenderedSignatures(core::ByteReader &, void *destination, size_t count) {
			auto *memos = static_cast<RenderedSignature *>(destination);
			for (size_t index = 0; index < count; index++) {
				memos[index] = RenderedSignature{};
			}
		}

		// Derived resource: do not persist stale mesh counts.
		void WriteMeshCatalogues(core::ByteWriter &, const void *, size_t) {}

		void ReadMeshCatalogues(core::ByteReader &, void *destination, size_t count) {
			auto *catalogues = static_cast<MeshCatalogue *>(destination);
			for (size_t index = 0; index < count; index++) {
				catalogues[index].Triangles.clear();
				catalogues[index].Textures.clear();
				catalogues[index].Skinning.clear();
			}
		}

		// Derived resource, the same as the mesh one above and for the same
		// reason: the frame counts came from whatever registered the textures
		// this run, and a save file carrying last run's would be numbers that
		// agree with nothing on disk.
		void WriteTextureCatalogues(core::ByteWriter &, const void *, size_t) {}

		void ReadTextureCatalogues(core::ByteReader &, void *destination, size_t count) {
			auto *catalogues = static_cast<TextureCatalogue *>(destination);
			for (size_t index = 0; index < count; index++) {
				catalogues[index].Flipbooks.clear();
				catalogues[index].Revision = 0;
			}
		}

		// Derived resource, the same as the ones above. **And the most obviously
		// so of the four**: this list came from a manifest a publisher signed and
		// a client verified *this run*, so a save file carrying last run's would
		// offer a scene names that nothing in the store answers to.
		void WritePublishedCatalogues(core::ByteWriter &, const void *, size_t) {}

		void ReadPublishedCatalogues(core::ByteReader &, void *destination, size_t count) {
			auto *catalogues = static_cast<PublishedCatalogue *>(destination);
			for (size_t index = 0; index < count; index++) {
				catalogues[index].Meshes.clear();
			}
		}

		// Derived resource, the same as the two above and for the same reason:
		// the texture names came from whatever registered the materials this run,
		// and a save file carrying last run's would be names that resolve to
		// nothing on a machine with different content.
		void WriteRenderPasses(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *passes = static_cast<const RenderPass *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(passes[index].Shader);
				writer.WriteName(passes[index].Demand);
				writer.WriteName(passes[index].Output);
				writer.WriteUInt8(static_cast<uint8_t>(passes[index].Stage));
				writer.WriteFloat(passes[index].Scale);
				writer.WriteInt32(passes[index].Order);
				for (const float value : passes[index].Parameters)
					writer.WriteFloat(value);
				writer.WriteUInt16(passes[index].ParameterMask);
				writer.WriteBool(passes[index].Composite);
				writer.WriteBool(passes[index].Enabled);
				writer.WriteBool(passes[index].ScreenFixed);
			}
		}

		void ReadRenderPasses(core::ByteReader &reader, void *destination, size_t count) {
			auto *passes = static_cast<RenderPass *>(destination);
			for (size_t index = 0; index < count; index++) {
				passes[index].Shader = reader.ReadName();
				passes[index].Demand = reader.ReadName();
				passes[index].Output = reader.ReadName();
				passes[index].Stage = reader.ReadUInt8() == 0 ? PassStage::Lighting : PassStage::Transparent;
				passes[index].Scale = reader.ReadFloat();
				passes[index].Order = reader.ReadInt32();
				for (float &value : passes[index].Parameters)
					value = reader.ReadFloat();
				passes[index].ParameterMask = reader.ReadUInt16();
				passes[index].Composite = reader.ReadBool();
				passes[index].Enabled = reader.ReadBool();
				passes[index].ScreenFixed = reader.ReadBool();
			}
		}

		void WriteMaterialLayers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *layers = static_cast<const MaterialLayer *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(layers[index].Shader);
				writer.WriteName(layers[index].Mask);
				writer.WriteFloat(layers[index].Opacity);
				writer.WriteInt32(layers[index].Order);
				writer.WriteUInt8(static_cast<uint8_t>(layers[index].Blend));
				writer.WriteUInt8(layers[index].Channels);
				writer.WriteBool(layers[index].Enabled);
			}
		}

		void ReadMaterialLayers(core::ByteReader &reader, void *destination, size_t count) {
			auto *layers = static_cast<MaterialLayer *>(destination);
			for (size_t index = 0; index < count; index++) {
				layers[index].Shader = reader.ReadName();
				layers[index].Mask = reader.ReadName();
				layers[index].Opacity = reader.ReadFloat();
				layers[index].Order = reader.ReadInt32();
				const uint8_t blend = reader.ReadUInt8();
				layers[index].Blend = blend <= static_cast<uint8_t>(LayerBlend::Height)
										  ? static_cast<LayerBlend>(blend)
										  : LayerBlend::Over;
				layers[index].Channels = static_cast<uint8_t>(reader.ReadUInt8() & LAYER_ALL);
				layers[index].Enabled = reader.ReadBool();
			}
		}

		// Derived by `ResolveMaterials`.
		void WriteLayeredShaders(core::ByteWriter &, const void *, size_t) {}

		void ReadLayeredShaders(core::ByteReader &, void *destination, size_t count) {
			auto *shaders = static_cast<LayeredShaders *>(destination);
			for (size_t index = 0; index < count; index++)
				shaders[index] = {};
		}

		// A cache of compiled material graphs, rebuilt on demand.
		void WriteCompiledGraphs(core::ByteWriter &, const void *, size_t) {}

		void ReadCompiledGraphs(core::ByteReader &, void *destination, size_t count) {
			auto *graphs = static_cast<CompiledGraphs *>(destination);
			for (size_t index = 0; index < count; index++)
				graphs[index] = {};
		}

		// Derived by the shader library, so a save holds none of it.
		void WriteShaderDiagnostics(core::ByteWriter &, const void *, size_t) {}

		void ReadShaderDiagnostics(core::ByteReader &, void *destination, size_t count) {
			auto *diagnostics = static_cast<ShaderDiagnostics *>(destination);
			for (size_t index = 0; index < count; index++)
				diagnostics[index].Errors.clear();
		}

		void WriteMaterialCatalogues(core::ByteWriter &, const void *, size_t) {}

		void ReadMaterialCatalogues(core::ByteReader &, void *destination, size_t count) {
			auto *catalogues = static_cast<MaterialCatalogue *>(destination);
			for (size_t index = 0; index < count; index++) {

				// **The dressed parts have to go with it, and that is not
				// merely tidy.** It holds entity handles, and a load replaces
				// the whole directory - so a handle kept across it names
				// whatever now sits at that index, and the next pass would
				// clear the colour map of an unrelated part exactly once,
				// immediately after loading.
				catalogues[index] = {};
			}
		}

		// A name, so a hand-written pair. The grade crosses as its ordinal,
		// which `SurfaceEffect` keeps append-only.
		void WriteContentEffects(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *effects = static_cast<const ContentEffect *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(effects[index].Shader);
				writer.WriteUInt8(static_cast<uint8_t>(effects[index].Effect));
			}
		}

		void ReadContentEffects(core::ByteReader &reader, void *destination, size_t count) {
			auto *effects = static_cast<ContentEffect *>(destination);
			for (size_t index = 0; index < count; index++) {
				effects[index] = {};
				effects[index].Shader = reader.ReadName();
				const uint8_t effect = reader.ReadUInt8();
				effects[index].Effect =
					effect < SURFACE_EFFECT_COUNT ? static_cast<SurfaceEffect>(effect) : SurfaceEffect::None;
			}
		}

		// A name, so a hand-written pair.
		void WriteBakedShaders(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *baked = static_cast<const BakedShader *>(source);
			for (size_t index = 0; index < count; index++)
				writer.WriteName(baked[index].Asset);
		}

		void ReadBakedShaders(core::ByteReader &reader, void *destination, size_t count) {
			auto *baked = static_cast<BakedShader *>(destination);
			for (size_t index = 0; index < count; index++)
				baked[index].Asset = reader.ReadName();
		}

		// Starts a row that holds maps. No name is this long, so a row written
		// before they existed still reads.
		constexpr uint32_t MATERIAL_ROW_MARK = 0xFFFFFFFFu;

		// Starts a row that also holds what the material scatters.
		constexpr uint32_t MATERIAL_SCATTER_ROW_MARK = 0xFFFFFFFEu;

		// A name, so a hand-written pair. The rule this file opens with.
		void WriteMaterialRefs(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *refs = static_cast<const MaterialRef *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt32(MATERIAL_SCATTER_ROW_MARK);
				writer.WriteName(refs[index].Asset);

				// Written the day it was added, which is `WriteVisuals`' lesson:
				// a material whose shader reset on every load would be a part
				// that came back drawn by the engine's default and nothing in
				// the file saying why.
				writer.WriteName(refs[index].Shader);
				writer.WriteName(refs[index].Keywords);
				writer.WriteName(refs[index].MaterialTexture0);
				writer.WriteName(refs[index].MaterialTexture1);
				writer.WriteUInt16(refs[index].ParameterMask);
				for (const float value : refs[index].Parameters)
					writer.WriteFloat(value);
				writer.WriteName(refs[index].ColourMap);
				writer.WriteName(refs[index].NormalMap);
				writer.WriteName(refs[index].RoughnessMap);
				writer.WriteName(refs[index].OcclusionMap);
				writer.WriteName(refs[index].HeightMap);
				writer.WriteName(refs[index].MetalnessMap);
				writer.WriteName(refs[index].EmissiveMap);
				writer.WriteName(refs[index].PackedPbrMap);
				writer.WriteUInt8(refs[index].RoughnessChannel);
				writer.WriteUInt8(refs[index].OcclusionChannel);
				writer.WriteUInt8(refs[index].HeightChannel);
				writer.WriteUInt8(refs[index].MetalnessChannel);
				writer.WriteFloat(refs[index].SpecularFactor);
				writer.WriteFloat(refs[index].TransmissionFactor);
				writer.WriteFloat(refs[index].IndexOfRefraction);
				writer.WriteFloat(refs[index].Thickness);
				writer.WriteName(refs[index].ScatterMap);
				writer.WriteFloat(refs[index].Scattering);
				writer.WriteFloat(refs[index].Sparkle);
				writer.WriteFloat(refs[index].SparkleGrains);
			}
		}

		void ReadMaterialRefs(core::ByteReader &reader, void *destination, size_t count) {
			auto *refs = static_cast<MaterialRef *>(destination);
			for (size_t index = 0; index < count; index++) {
				refs[index] = {};
				const uint32_t first = reader.ReadUInt32();
				const bool scatters = first == MATERIAL_SCATTER_ROW_MARK;
				const bool marked = scatters || first == MATERIAL_ROW_MARK;
				if (marked) {
					refs[index].Asset = reader.ReadName();
				} else {
					// The length of the asset's name, which opened an older row.
					const std::span<const std::byte> text = reader.ReadRawView(first);
					if (!text.empty())
						refs[index].Asset = core::Name(
							std::string_view(reinterpret_cast<const char *>(text.data()), text.size())
						);
				}
				refs[index].Shader = reader.ReadName();
				refs[index].Keywords = reader.ReadName();
				refs[index].MaterialTexture0 = reader.ReadName();
				refs[index].MaterialTexture1 = reader.ReadName();
				refs[index].ParameterMask = reader.ReadUInt16();
				for (float &value : refs[index].Parameters)
					value = reader.ReadFloat();
				if (!marked) continue;
				refs[index].ColourMap = reader.ReadName();
				refs[index].NormalMap = reader.ReadName();
				refs[index].RoughnessMap = reader.ReadName();
				refs[index].OcclusionMap = reader.ReadName();
				refs[index].HeightMap = reader.ReadName();
				refs[index].MetalnessMap = reader.ReadName();
				refs[index].EmissiveMap = reader.ReadName();
				refs[index].PackedPbrMap = reader.ReadName();
				const auto channel = [&reader] {
					const uint8_t value = reader.ReadUInt8();
					return value <= 3 ? value : uint8_t{255};
				};
				refs[index].RoughnessChannel = channel();
				refs[index].OcclusionChannel = channel();
				refs[index].HeightChannel = channel();
				refs[index].MetalnessChannel = channel();
				refs[index].SpecularFactor = reader.ReadFloat();
				refs[index].TransmissionFactor = reader.ReadFloat();
				refs[index].IndexOfRefraction = reader.ReadFloat();
				refs[index].Thickness = reader.ReadFloat();
				if (!scatters) continue;
				refs[index].ScatterMap = reader.ReadName();
				refs[index].Scattering = reader.ReadFloat();
				refs[index].Sparkle = reader.ReadFloat();
				refs[index].SparkleGrains = reader.ReadFloat();
			}
		}

		// **A written pair rather than the generated one**, for `WriteTexts`'
		// reason: `ShaderSource` holds a `std::string` and is therefore not
		// trivially copyable, so there is no object representation to write.
		void WriteShaderSources(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *sources = static_cast<const ShaderSource *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteString(sources[index].Code);

				// **The revision travels with the code.** A library that
				// restored the text and reset the counter would believe a
				// reloaded world's shaders were the ones it had already
				// compiled, and would draw last session's.
				writer.WriteUInt32(sources[index].Revision);
			}
		}

		void ReadShaderSources(core::ByteReader &reader, void *destination, size_t count) {
			auto *sources = static_cast<ShaderSource *>(destination);
			for (size_t index = 0; index < count; index++) {
				sources[index].Code = std::string(reader.ReadString());
				sources[index].Revision = reader.ReadUInt32();
			}
		}

		// Replication's content key for one mesh. See `EditableMeshContentKey`.
		uint64_t EditableMeshContentRevision(const void *value) {
			return EditableMeshContentKey(*static_cast<const EditableMesh *>(value));
		}

		// **A written pair for `WriteShaderSources`' reason**: arrays
		// on the heap hold no object representation a raw copy could
		// write. The vertex count is written once and read back to size
		// every array the same way, rather than once per array, because the
		// four are parallel by construction - `EditableMesh`'s own header
		// carries that invariant. A `SplitCollisionCell`'s mesh holds positions
		// alone; its missing arrays are written as a new vertex's values.
		//
		// **In blocks and not a word at a time.** A world that builds its own
		// ground saves and sends millions of these words. The bytes are the ones
		// `WriteFloat` and `WriteUInt32` write.
		static_assert(std::endian::native == std::endian::little);
		constexpr size_t MESH_VERTEX_WORDS = 12;
		constexpr uint32_t MESH_BLOCK_VERTICES = 256;

		// Appends the object bytes of a run of packed 32-bit values.
		template <class T> void WriteWords(core::ByteWriter &writer, const core::SharedArray<T> &values) {
			static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % sizeof(uint32_t) == 0);
			writer.WriteRaw(values.data(), values.size() * sizeof(T));
		}

		// Reads `count` values `WriteWords` wrote, after checking that the bytes
		// for them are there. Fails the reader and leaves none when they are not.
		template <class T>
		void ReadWords(core::ByteReader &reader, core::SharedArray<T> &into, uint32_t count) {
			static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % sizeof(uint32_t) == 0);
			std::vector<T> &values = into.Edit();
			values.clear();
			if (count > reader.Remaining() / sizeof(T)) {
				reader.Fail();
				return;
			}
			values.resize(count);
			if (!reader.ReadRaw(values.data(), count * sizeof(T))) values.clear();
		}

		void WriteEditableMeshes(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *meshes = static_cast<const EditableMesh *>(source);
			for (size_t index = 0; index < count; index++) {
				const EditableMesh &mesh = meshes[index];
				const auto vertices = static_cast<uint32_t>(mesh.Positions.size());
				writer.WriteUInt32(vertices);
				const auto at = [](const auto &values, uint32_t vertex, auto absent) {
					return vertex < values.size() ? values[vertex] : absent;
				};
				std::array<float, MESH_VERTEX_WORDS * MESH_BLOCK_VERTICES> block;
				for (uint32_t first = 0; first < vertices; first += MESH_BLOCK_VERTICES) {
					const uint32_t last = std::min(vertices, first + MESH_BLOCK_VERTICES);
					float *out = block.data();
					for (uint32_t vertex = first; vertex < last; vertex++, out += MESH_VERTEX_WORDS) {
						const core::Vector3 position = mesh.Positions[vertex];
						const core::Vector3 normal =
							at(mesh.Normals, vertex, core::Vector3{0.0f, 1.0f, 0.0f});
						const core::Vector2 uv = at(mesh.UVs, vertex, core::Vector2{});
						const core::Color3 colour = at(mesh.Colours, vertex, core::Color3{1.0f, 1.0f, 1.0f});
						out[0] = position.X;
						out[1] = position.Y;
						out[2] = position.Z;
						out[3] = normal.X;
						out[4] = normal.Y;
						out[5] = normal.Z;
						out[6] = uv.X;
						out[7] = uv.Y;
						out[8] = colour.R;
						out[9] = colour.G;
						out[10] = colour.B;
						out[11] = at(mesh.Alphas, vertex, 0.0f);
					}
					writer.WriteRaw(block.data(), (last - first) * MESH_VERTEX_WORDS * sizeof(float));
				}

				const auto indices = static_cast<uint32_t>(mesh.Indices.size());
				writer.WriteUInt32(indices);
				WriteWords(writer, mesh.Indices);
				writer.WriteString(EditablePackingFormatName(mesh.Packing.Format));
				writer.WriteUInt8(mesh.Packing.Attributes);
				writer.WriteFloat(mesh.Packing.Minimum);
				writer.WriteFloat(mesh.Packing.Maximum);
				writer.WriteUInt32(mesh.Packing.Revision);

				// The revision travels with the geometry, for
				// `WriteShaderSources`' identical reason: a reader that reset
				// it would believe a reloaded mesh was one already uploaded.
				writer.WriteUInt32(mesh.Revision);

				// Optional arrays, each a vertex count of zero or of `vertices`.
				const bool skinned = mesh.Joints.size() == vertices && mesh.Weights.size() == vertices;
				writer.WriteUInt32(skinned ? vertices : 0);
				if (skinned) {
					for (uint32_t vertex = 0; vertex < vertices; vertex++) {
						writer.WriteRaw(&mesh.Joints[vertex], sizeof(EditableJoints));
						writer.WriteRaw(&mesh.Weights[vertex], sizeof(EditableWeights));
					}
				}
				for (const auto &channel : mesh.Attributes) {
					const bool present = channel.size() == vertices;
					writer.WriteUInt32(present ? vertices : 0);
					if (present) WriteWords(writer, channel);
				}
				const bool welded = mesh.Welds.size() == vertices;
				writer.WriteUInt32(welded ? vertices : 0);
				if (welded) WriteWords(writer, mesh.Welds);
			}
		}

		void ReadEditableMeshes(core::ByteReader &reader, void *destination, size_t count) {
			auto *meshes = static_cast<EditableMesh *>(destination);
			for (size_t index = 0; index < count; index++) {
				EditableMesh &mesh = meshes[index];
				mesh.Positions.clear();
				mesh.Normals.clear();
				mesh.UVs.clear();
				mesh.Colours.clear();
				mesh.Alphas.clear();
				mesh.Indices.clear();

				// Counts are checked against the bytes left before anything is
				// sized by them: a row a server sent is not a row this wrote.
				constexpr size_t VERTEX_BYTES = MESH_VERTEX_WORDS * sizeof(float);
				const uint32_t vertices = reader.ReadUInt32();
				if (vertices > reader.Remaining() / VERTEX_BYTES) {
					reader.Fail();
					return;
				}
				std::vector<core::Vector3> &positions = mesh.Positions.Edit(), &normals = mesh.Normals.Edit();
				std::vector<core::Vector2> &uvs = mesh.UVs.Edit();
				std::vector<core::Color3> &colours = mesh.Colours.Edit();
				std::vector<float> &alphas = mesh.Alphas.Edit();
				positions.resize(vertices);
				normals.resize(vertices);
				uvs.resize(vertices);
				colours.resize(vertices);
				alphas.resize(vertices);
				const std::byte *from = reader.ReadRawView(vertices * VERTEX_BYTES).data();
				for (uint32_t vertex = 0; vertex < vertices; vertex++, from += VERTEX_BYTES) {
					float in[MESH_VERTEX_WORDS];
					std::memcpy(in, from, sizeof(in));
					positions[vertex] = {in[0], in[1], in[2]};
					normals[vertex] = {in[3], in[4], in[5]};
					uvs[vertex] = {in[6], in[7]};
					colours[vertex] = {in[8], in[9], in[10]};
					alphas[vertex] = in[11];
				}

				ReadWords(reader, mesh.Indices, reader.ReadUInt32());
				// Every consumer indexes the arrays above with these.
				if (std::ranges::any_of(mesh.Indices, [&](uint32_t entry) { return entry >= vertices; }))
					reader.Fail();
				if (reader.Failed()) {
					mesh.Indices.clear();
					return;
				}
				const std::string_view format = reader.ReadString();
				EditablePacking packing;
				const bool knownPacking = ParseEditablePackingFormat(format, packing.Format);
				packing.Attributes = reader.ReadUInt8();
				packing.Minimum = reader.ReadFloat();
				packing.Maximum = reader.ReadFloat();
				packing.Revision = reader.ReadUInt32();
				mesh.Packing = knownPacking ? packing : EditablePacking{};

				mesh.Revision = reader.ReadUInt32();

				// A count that is neither zero nor the vertex count is a corrupt
				// row; the reader is left failed rather than sized from it.
				const auto optionalCount = [&reader, vertices] {
					const uint32_t count = reader.ReadUInt32();
					if (count != 0 && count != vertices) reader.Fail();
					return reader.Failed() ? 0u : count;
				};
				mesh.Joints.clear();
				mesh.Weights.clear();
				const uint32_t skinned = optionalCount();
				if (skinned != 0) {
					std::vector<EditableJoints> &joints = mesh.Joints.Edit();
					std::vector<EditableWeights> &weights = mesh.Weights.Edit();
					joints.resize(skinned);
					weights.resize(skinned);
					for (uint32_t vertex = 0; vertex < skinned; vertex++) {
						reader.ReadRaw(&joints[vertex], sizeof(EditableJoints));
						reader.ReadRaw(&weights[vertex], sizeof(EditableWeights));
					}
				}
				for (auto &channel : mesh.Attributes) {
					ReadWords(reader, channel, optionalCount());
				}
				ReadWords(reader, mesh.Welds, optionalCount());
				if (std::ranges::any_of(mesh.Welds, [&](uint32_t weld) { return weld >= vertices; }))
					reader.Fail();
				if (reader.Failed()) mesh.Welds.clear();
				// Describes edits to the row this one replaced, not to these arrays.
				mesh.StreamChanges = {};
				// Derived and deliberately absent from the snapshot. The first bulk
				// comparison recomputes it from the exact geometry just read.
				mesh.Signature = 0;
			}
		}

		// Replication's content key for one image. Every call that changes a pixel
		// or the policy bumps `Revision`, and a loaded store has a new identity, so
		// the pixels themselves are not read.
		uint64_t EditableImageContentRevision(const void *value) {
			const auto &image = *static_cast<const EditableImage *>(value);
			uint64_t key = image.Revision;
			const auto mix = [&key](uint64_t part) {
				key = (key ^ part) * 0x9E3779B97F4A7C15ull;
				key ^= key >> 32;
			};
			mix((uint64_t{image.Width} << 32) | image.Height);
			mix(image.Pixels.size());
			mix(static_cast<uint64_t>(image.Space));
			mix((uint64_t{image.Packing.Revision} << 32) | image.Packing.Attributes);
			mix(static_cast<uint64_t>(image.Packing.Format));
			mix((uint64_t{std::bit_cast<uint32_t>(image.Packing.Minimum)} << 32) |
				std::bit_cast<uint32_t>(image.Packing.Maximum));
			return key;
		}

		// **A written pair for `WriteEditableMeshes`' identical reason.**
		// Width and height are written explicitly rather than derived from
		// the buffer's length, so a corrupt file that lied about one is
		// caught the moment the two disagree with `Pixels.size()` rather
		// than read past the end of a shorter buffer.
		void WriteEditableImages(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *images = static_cast<const EditableImage *>(source);
			for (size_t index = 0; index < count; index++) {
				const EditableImage &image = images[index];
				writer.WriteUInt32(image.Width);
				writer.WriteUInt32(image.Height);
				writer.WriteUInt32(static_cast<uint32_t>(image.Pixels.size()));
				if (!image.Pixels.empty()) {
					writer.WriteRaw(image.Pixels.data(), image.Pixels.size());
				}
				writer.WriteString(EditablePackingFormatName(image.Packing.Format));
				writer.WriteUInt8(image.Packing.Attributes);
				writer.WriteFloat(image.Packing.Minimum);
				writer.WriteFloat(image.Packing.Maximum);
				writer.WriteUInt32(image.Packing.Revision);
				writer.WriteUInt32(image.Revision);
				writer.WriteString(
					image.Space == EditableImageSpace::Linear ? "linear"
					: image.Space == EditableImageSpace::SRGB ? "srgb"
															  : "invalid"
				);
			}
		}

		void ReadEditableImages(core::ByteReader &reader, void *destination, size_t count) {
			auto *images = static_cast<EditableImage *>(destination);
			for (size_t index = 0; index < count; index++) {
				const uint32_t width = reader.ReadUInt32();
				const uint32_t height = reader.ReadUInt32();
				const uint32_t bytes = reader.ReadUInt32();
				const uint64_t pixels = static_cast<uint64_t>(width) * height;
				if (reader.Failed() || !IsEditableImageSize(width, height) || bytes != pixels * 4 ||
					bytes > reader.Remaining()) {
					reader.Fail();
					return;
				}
				// Validate the declaration before allocating, then publish only a complete image.
				EditableImage image{
					.Width = width,
					.Height = height,
					.Space = EditableImageSpace::Linear,
					.Pixels = {},
					.Packing = {},
					.Revision = 0
				};
				image.Pixels.resize(bytes);
				reader.ReadRaw(image.Pixels.data(), bytes);
				const std::string_view format = reader.ReadString();
				EditablePacking packing;
				const bool knownPacking = ParseEditablePackingFormat(format, packing.Format);
				packing.Attributes = reader.ReadUInt8();
				packing.Minimum = reader.ReadFloat();
				packing.Maximum = reader.ReadFloat();
				packing.Revision = reader.ReadUInt32();
				image.Packing = knownPacking ? packing : EditablePacking{};
				image.Revision = reader.ReadUInt32();
				const auto space = reader.ReadString();
				if (reader.Failed() || (space != "linear" && space != "srgb")) {
					reader.Fail();
					return;
				}
				image.Space = space == "linear" ? EditableImageSpace::Linear : EditableImageSpace::SRGB;
				images[index] = std::move(image);
			}
		}

		// A written pair for `WriteMaterialRefs`' reason: `PostProcessing`
		// holds a `core::Name`, and the raw object representation is a
		// process-local id rather than the text it names.
		void WritePostProcessing(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *settings = static_cast<const PostProcessing *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(settings[index].Shader);
			}
		}

		void ReadPostProcessing(core::ByteReader &reader, void *destination, size_t count) {
			auto *settings = static_cast<PostProcessing *>(destination);
			for (size_t index = 0; index < count; index++) {
				settings[index].Shader = reader.ReadName();
			}
		}

		// Only what a part authors: the fields a `Material` gives are worked out
		// by whoever reads the row. An earlier row opened with a name, whose
		// length is never the mark.
		constexpr uint32_t APPEARANCE_ROW_MARK = 0xFFFFFFFFu;

		void WriteSurfaceAppearances(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *appearances = static_cast<const SurfaceAppearance *>(source);
			for (size_t index = 0; index < count; index++) {
				const SurfaceAppearance &row = appearances[index];
				writer.WriteUInt32(APPEARANCE_ROW_MARK);
				writer.WriteFloat(row.AlphaCutoff);
				writer.WriteUInt8(static_cast<uint8_t>(row.Mode));
				for (const core::Color3 &colour : {row.Colour, row.EmissiveTint}) {
					writer.WriteFloat(colour.R);
					writer.WriteFloat(colour.G);
					writer.WriteFloat(colour.B);
				}
				writer.WriteFloat(row.EmissiveStrength);
				writer.WriteUInt8(static_cast<uint8_t>(row.Resample));
				writer.WriteName(row.MaterialTexture0);
				writer.WriteName(row.MaterialTexture1);
				writer.WriteUInt16(row.MaterialParameterMask);
				for (const float value : row.MaterialParameters)
					writer.WriteFloat(value);
			}
		}

		// **A hand-written pair, because it holds a name**, and every field is
		// written the day it is added rather than a release later - the lesson
		// `WriteVisuals` records above, applied from this function's first line.
		void WriteSounds(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *sounds = static_cast<const Sound *>(source);
			for (size_t index = 0; index < count; index++) {
				const Sound &sound = sounds[index];
				writer.WriteUInt64(sound.Group.Id);
				writer.WriteName(sound.SoundId);
				writer.WriteFloat(sound.Volume);
				writer.WriteFloat(sound.Pan);
				writer.WriteFloat(sound.RollOffMinDistance);
				writer.WriteFloat(sound.RollOffMaxDistance);
				writer.WriteBool(sound.Looped);
			}
		}

		void ReadSounds(core::ByteReader &reader, void *destination, size_t count) {
			auto *sounds = static_cast<Sound *>(destination);
			for (size_t index = 0; index < count; index++) {
				Sound &sound = sounds[index];
				sound.Group = ecs::Entity{reader.ReadUInt64()};
				sound.SoundId = reader.ReadName();
				sound.Volume = reader.ReadFloat();
				sound.Pan = reader.ReadFloat();
				sound.RollOffMinDistance = reader.ReadFloat();
				sound.RollOffMaxDistance = reader.ReadFloat();
				sound.Looped = reader.ReadBool();
			}
		}

		void WriteColliders(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *colliders = static_cast<const Collider *>(source);
			for (size_t index = 0; index < count; index++) {
				const Collider &collider = colliders[index];
				writer.WriteFloat(collider.Extent.X);
				writer.WriteFloat(collider.Extent.Y);
				writer.WriteFloat(collider.Extent.Z);
				writer.WriteUInt32(collider.Layer.Bits);
				writer.WriteUInt32(collider.Mask.Bits);
				writer.WriteName(collider.Geometry);
				writer.WriteUInt8(static_cast<uint8_t>(collider.Shape));
				writer.WriteBool(collider.Trigger);
				writer.WriteBool(collider.CanQuery);
				writer.WriteBool(collider.TouchDisabled);
			}
		}

		void ReadColliders(core::ByteReader &reader, void *destination, size_t count) {
			auto *colliders = static_cast<Collider *>(destination);
			for (size_t index = 0; index < count; index++) {
				Collider &collider = colliders[index];
				collider.Extent.X = reader.ReadFloat();
				collider.Extent.Y = reader.ReadFloat();
				collider.Extent.Z = reader.ReadFloat();
				collider.Layer.Bits = reader.ReadUInt32();
				collider.Mask.Bits = reader.ReadUInt32();
				collider.Geometry = reader.ReadName();
				collider.Shape = static_cast<ShapeKind>(reader.ReadUInt8());
				collider.Trigger = reader.ReadBool();
				collider.CanQuery = reader.ReadBool();
				collider.TouchDisabled = reader.ReadBool();
			}
		}

		void WriteAwakeWorlds(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const AwakeWorld *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteName(rows[index].Reason);
			}
		}

		void ReadAwakeWorlds(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<AwakeWorld *>(destination);
			for (size_t index = 0; index < count; index++) {
				rows[index].Reason = reader.ReadName();
			}
		}

		void ReadSurfaceAppearances(core::ByteReader &reader, void *destination, size_t count) {
			auto *appearances = static_cast<SurfaceAppearance *>(destination);
			for (size_t index = 0; index < count; index++) {
				SurfaceAppearance &row = appearances[index];
				row = {};
				const uint32_t first = reader.ReadUInt32();
				const bool marked = first == APPEARANCE_ROW_MARK;
				const auto skipNames = [&reader](int names) {
					for (int name = 0; name < names; ++name)
						(void)reader.ReadString();
				};
				if (!marked) {
					// The colour map's text, five more maps and the shader.
					(void)reader.ReadRawView(first);
					skipNames(6);
				}
				row.AlphaCutoff = reader.ReadFloat();
				// Range-checked before the cast: an out-of-range byte is a value
				// no switch handles.
				const uint8_t mode = reader.ReadUInt8();
				row.Mode = mode <= static_cast<uint8_t>(AlphaMode::Opaque) ? static_cast<AlphaMode>(mode)
																		   : AlphaMode::Opaque;
				// Metalness.
				if (!marked) skipNames(1);
				row.Colour = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				row.EmissiveTint = {reader.ReadFloat(), reader.ReadFloat(), reader.ReadFloat()};
				row.EmissiveStrength = reader.ReadFloat();
				const uint8_t resample = reader.ReadUInt8();
				row.Resample = resample <= static_cast<uint8_t>(SurfaceResampleMode::Pixelated)
								   ? static_cast<SurfaceResampleMode>(resample)
								   : SurfaceResampleMode::Default;
				if (!marked) {
					// The packed map, its four channels and the four factors.
					skipNames(1);
					(void)reader.ReadRawView(4 + 4 * sizeof(float));
				}
				row.MaterialTexture0 = reader.ReadName();
				row.MaterialTexture1 = reader.ReadName();
				row.MaterialParameterMask = reader.ReadUInt16();
				for (float &value : row.MaterialParameters)
					value = reader.ReadFloat();
				// The effect.
				if (!marked) (void)reader.ReadUInt8();
			}
		}

		// **The tag names, and they have to travel with the masks.** A `Tags`
		// component is a bare integer whose bits mean whatever this table says
		// they mean, so a world restored with the masks and without the table
		// would have every tagged object in a group with no name - and a surface
		// camera filtering by name would match nothing, silently.
		//
		// One pair for `TagTable` and `LocalTagNames`, which both hold a name per
		// bit in `Names`.
		template <typename Table>
		void WriteTagNames(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *tables = static_cast<const Table *>(source);
			for (size_t index = 0; index < count; index++) {
				writer.WriteUInt32(static_cast<uint32_t>(tables[index].Names.size()));

				// In registration order, because the index *is* the bit. Sorting
				// here would renumber every mask already stored on a row -
				// `WriteSurfaceTables` says the same about its own.
				for (const core::Name &name : tables[index].Names) {
					writer.WriteName(name);
				}
			}
		}

		template <typename Table>
		void ReadTagNames(core::ByteReader &reader, void *destination, size_t count) {
			auto *tables = static_cast<Table *>(destination);
			for (size_t index = 0; index < count; index++) {
				tables[index].Names.clear();

				const uint32_t names = reader.ReadUInt32();
				for (uint32_t at = 0; at < names && !reader.Failed(); at++) {
					if (tables[index].Names.size() >= TagTable::MAXIMUM) {
						// A file claiming more tags than a mask has bits. Dropped
						// rather than read, because a bit past the mask cannot be
						// referenced by any mask anyway.
						break;
					}
					tables[index].Names.push_back(reader.ReadName());
				}
			}
		}

		// Every slot, free ones included, because the index is the bit the
		// colliders beside this table hold.
		void WriteCollisionGroups(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *tables = static_cast<const spatial::CollisionGroups *>(source);
			for (size_t index = 0; index < count; index++) {
				for (uint32_t slot = 0; slot < spatial::LayerMask::LAYER_COUNT; slot++) {
					writer.WriteName(tables[index].NameOf(slot));
					writer.WriteUInt32(tables[index].MaskFor(slot).Bits);
				}
			}
		}

		void ReadCollisionGroups(core::ByteReader &reader, void *destination, size_t count) {
			auto *tables = static_cast<spatial::CollisionGroups *>(destination);
			for (size_t index = 0; index < count; index++) {
				std::array<core::Name, spatial::LayerMask::LAYER_COUNT> names;
				std::array<spatial::LayerMask, spatial::LayerMask::LAYER_COUNT> matrix;
				for (uint32_t slot = 0; slot < spatial::LayerMask::LAYER_COUNT; slot++) {
					names[slot] = reader.ReadName();
					matrix[slot] = spatial::LayerMask(reader.ReadUInt32());
				}
				const auto restored = spatial::CollisionGroups::Restore(names, matrix);
				if (reader.Failed() || !restored) {
					reader.Fail();
					return;
				}
				tables[index] = *restored;
			}
		}

		void WriteOptionalFloat(core::ByteWriter &writer, const std::optional<float> &value) {
			writer.WriteBool(value.has_value());
			if (value) writer.WriteFloat(*value);
		}

		std::optional<float> ReadOptionalFloat(core::ByteReader &reader) {
			if (!reader.ReadBool()) return std::nullopt;
			return reader.ReadFloat();
		}

		void WriteCombineRule(core::ByteWriter &writer, const CombineRule &rule) {
			writer.WriteUInt8(static_cast<uint8_t>(rule.Mode));
			writer.WriteUInt8(rule.Priority);
		}

		CombineRule ReadCombineRule(core::ByteReader &reader) {
			const auto mode = static_cast<CombineMode>(reader.ReadUInt8());
			return CombineRule{mode, reader.ReadUInt8()};
		}

		void WriteSurfaceTables(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *tables = static_cast<const SurfaceTable *>(source);
			for (size_t index = 0; index < count; index++) {
				const SurfaceTable &table = tables[index];
				writer.WriteUInt32(static_cast<uint32_t>(table.Rows.size()));

				// In stored order rather than sorted. The order is program
				// order - the sequence the scene registered materials in - so
				// two runs of one scene write identical bytes, and sorting here
				// would only hide a table that had been built differently.
				for (const SurfaceRow &row : table.Rows) {
					const SurfaceProperties &properties = row.Properties;
					writer.WriteName(row.Material);
					writer.WriteFloat(properties.Friction);
					writer.WriteFloat(properties.Restitution);
					WriteOptionalFloat(writer, properties.StaticFriction);
					writer.WriteFloat(properties.RollingResistance);
					WriteCombineRule(writer, properties.FrictionCombine);
					WriteCombineRule(writer, properties.RestitutionCombine);
					WriteCombineRule(writer, properties.RollingCombine);
					writer.WriteFloat(properties.SurfaceVelocity.X);
					writer.WriteFloat(properties.SurfaceVelocity.Y);
					writer.WriteFloat(properties.SurfaceVelocity.Z);
				}
				writer.WriteUInt32(static_cast<uint32_t>(table.Rules.size()));
				for (const ContactRule &rule : table.Rules) {
					writer.WriteUInt8(static_cast<uint8_t>(rule.Match));
					writer.WriteName(rule.First);
					writer.WriteName(rule.Second);
					WriteOptionalFloat(writer, rule.Friction);
					WriteOptionalFloat(writer, rule.Restitution);
					writer.WriteBool(rule.Enabled);
					writer.WriteBool(rule.OneWay);
				}
			}
		}

		// Reads through `Set` and `SetRule`, so a value out of range, a repeated
		// name or a count past the cap fails the read instead of reaching a
		// contact.
		void ReadSurfaceTables(core::ByteReader &reader, void *destination, size_t count) {
			auto *tables = static_cast<SurfaceTable *>(destination);
			for (size_t index = 0; index < count; index++) {
				SurfaceTable table;
				const uint32_t rows = reader.ReadUInt32();
				for (uint32_t at = 0; at < rows && !reader.Failed(); at++) {
					const core::Name material = reader.ReadName();
					SurfaceProperties properties;
					properties.Friction = reader.ReadFloat();
					properties.Restitution = reader.ReadFloat();
					properties.StaticFriction = ReadOptionalFloat(reader);
					properties.RollingResistance = reader.ReadFloat();
					properties.FrictionCombine = ReadCombineRule(reader);
					properties.RestitutionCombine = ReadCombineRule(reader);
					properties.RollingCombine = ReadCombineRule(reader);
					properties.SurfaceVelocity.X = reader.ReadFloat();
					properties.SurfaceVelocity.Y = reader.ReadFloat();
					properties.SurfaceVelocity.Z = reader.ReadFloat();
					if (!table.Set(material, properties) || table.Rows.size() != at + 1) reader.Fail();
				}
				const uint32_t rules = reader.ReadUInt32();
				for (uint32_t at = 0; at < rules && !reader.Failed(); at++) {
					ContactRule rule;
					rule.Match = static_cast<ContactMatch>(reader.ReadUInt8());
					rule.First = reader.ReadName();
					rule.Second = reader.ReadName();
					rule.Friction = ReadOptionalFloat(reader);
					rule.Restitution = ReadOptionalFloat(reader);
					rule.Enabled = reader.ReadBool();
					rule.OneWay = reader.ReadBool();
					if (!table.SetRule(rule) || table.Rules.size() != at + 1) reader.Fail();
				}
				if (reader.Failed()) return;
				tables[index] = std::move(table);
			}
		}
	}

	// What each component is for, shown on hover in Studio and written into
	// `docs/engine/ECS_COMPONENTS.md` by `just components`. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc SCENE_COMPONENT_DOCS[] = {
		{"scene.ClothStrand",
		 "A thread, strap, cable or fringe under a part or bone: up to 64 points in the parent's frame, "
		 "how "
		 "many lead points it holds, radius, bending, angle limit, mass, wind, damping, tear stretch and "
		 "how "
		 "it draws. Its particles live in the deform runtime."},
		{"scene.Tension",
		 "Makes its parent part's drawn mesh report stretch and squash each frame: the attribute channel "
		 "it "
		 "writes, what it measures against (rest shape or a pattern attribute), slack, smoothing and "
		 "memory."},
		{"scene.WrinkleMesh",
		 "Draws its parent part's mesh split up to three times and solves fine folds where the coarse "
		 "surface is squashed: fold radius, pre-stretch, bending, wavelength and crest sharpness."},
		{"scene.ContactField",
		 "`MeshPart.ContactField`: the resolution of the signed distance brick a mesh part presses "
		 "SkinContacts with instead of its box."},
		{"scene.SkinContact",
		 "Makes its parent part's skin dent where contactors press it: softness, falloff, rim bulge, "
		 "recovery, self contact and the pressure and memory channels it writes."},
		{"scene.MeshDeformer",
		 "Runs a ComputeService graph, named by Program, over its parent part's deformed mesh each "
		 "frame, in "
		 "Order with the other deformers."},
		{"scene.ContactFieldBrick",
		 "A mesh part's baked signed distance brick, keyed by the rest shape and Size it came from. Not "
		 "saved: baked again on first use.",
		 true},
		{"scene.DeformReadback",
		 "When a script last asked for a part's deformed positions and the positions the presenting side "
		 "last read back. Not saved.",
		 true},
		{"scene.SkinContactState",
		 "A SkinContact's contacts as the presenting side last read them back, and the contactors then "
		 "in "
		 "touch, for `GetContacts`. Not saved.",
		 true},
		{"scene.SkinContactLog",
		 "Resource: contactors that began touching a SkinContact, numbered so every script runtime fires "
		 "`Touched` once for each. Not saved.",
		 true},
		{"scene.ClothLatticeTuning",
		 "Every ClothLattice's live settings, read each step so changing one never rebuilds the cloth: "
		 "Fixed or Spring stretching, cell edge lengths, spring, shear and bend strengths, spring damping, "
		 "the stretch a Spring lattice stiffens toward, its fabric, whether parts collide with its "
		 "particles, and Rest or Unrolled UVs with the studs per image."},
		{"scene.AuthoredAffordance",
		 "Opt-in bounded gameplay semantics on a BasePart, read by data-scene affordance queries without "
		 "inferring meaning from geometry; ordinary parts do not allocate the row."},
		{"scene.CameraCharacterHold",
		 "Local character and Humanoid camera hold while the source rig retires and the successor rig is "
		 "pending.",
		 true},
		{"scene.CarriedCamera",
		 "A camera carried in from another world that keeps its place behind its body until its own script "
		 "moves it.",
		 true},
		{"scene.CameraBodyPose",
		 "Local last-presented body rows, joint palette and root pose retained while a replica's source "
		 "rows retire.",
		 true},
		{"scene.ActiveCamera",
		 "Resource: which entity the world is currently looked through, and the aspect ratio of whatever "
		 "is drawing it. The matrices are not here: every consumer builds them against its own target "
		 "with `ResolveCamera`.",
		 true},
		{"scene.CompiledGraphs",
		 "Per-world singleton cache of each `MaterialGraph` compiled to shader code, keyed by entity and "
		 "rebuilt when the graph's revision moves. Derived and never saved.",
		 true},
		{"scene.LayeredShaders",
		 "Per-world singleton holding the surfaces `ResolveMaterials` generates from layer stacks, and "
		 "what each part's stack was built from. Derived and never saved.",
		 true},
		{"scene.MaterialLayer",
		 "On a `MaterialLayer` instance: the shader module holding its Layer function, the mask it "
		 "reads, and how it blends over the layers below it."},
		{"scene.ParticleCollisionLog",
		 "Recent `PhysicalParticleField` hits, appended by `particles.physical` and read by each script "
		 "runtime past its own cursor as `OnParticleCollision`. Bounded, local to each machine, never "
		 "saved or replicated.",
		 true},
		{"scene.PhysicalParticleField",
		 "An emitter of particles that collide with anchored parts and fire `OnParticleCollision`: spawn "
		 "box, velocity, acceleration, rate, lifetime, radius, response (bounce, stick or die), caps and "
		 "seed. Live particles are stepped on each machine and never cross the wire."},
		{"scene.PhysicalParticleSource",
		 "On a `PhysicalParticleField`: the `WeatherCompute` or `WeatherVortex` whose clock steps the "
		 "particles and whose precipitation (rain, snow, hail or all) or debris scales the spawn rate, "
		 "with a scale and how fast the particles take up its wind."},
		{"scene.PhysicalParticleWorld",
		 "The live particles of every physical field in Q16 fixed point, stepped by `particles.physical` "
		 "and drawn as small spheres. A record outlives its destroyed field until its last particle is "
		 "gone. Never saved or replicated.",
		 true},
		{"scene.RenderCamera",
		 "On a `RenderCamera` instance: when the camera draws its picture (on its own at a rate, or once "
		 "per `Render` call), whether the world's passes run over it, and whether empty pixels stay "
		 "clear. The client and Studio publish the picture as a texture."},
		{"scene.RenderPass",
		 "On a `RenderPass` instance: a full-screen shader run after lighting or transparent draws, the "
		 "surface that asks for it, and the image it writes."},
		{"scene.ShaderDiagnostics",
		 "Per-world singleton of why each shader script's latest text did not compile, by entity id. "
		 "Process-local, so its saved form is empty.",
		 true},
		{"scene.ViewEye",
		 "Temporary per-view camera frame, and lens when the host brings one, used during presentation "
		 "without changing what the camera was authored with.",
		 true},
		{"scene.OriginOnlookers",
		 "Resource: where the clients of a Play authority look from, as places in the world. The origin "
		 "follows them in place of the authority's own camera. Set by the host, never saved or sent.",
		 true},
		{"scene.ViewportPoints",
		 "Resource: the live camera's image in the logical pixels the interface and the pointer use, on "
		 "a display where those are not physical ones. Answers `Camera.ViewportSize`. Never saved.",
		 true},
		{"scene.PresentedView",
		 "The eye, lens and image size a host last presented one camera through, kept "
		 "between frames so `Camera:ViewportPointToRay` maps the pointer through the drawn view. "
		 "Never saved.",
		 true},
		{"scene.AnimationBuffer",
		 "World-owned canonical animation bytes and the revision presentation uses to decode a "
		 "procedural clip once per edit.",
		 true},
		{"scene.AnimationClip",
		 "On an `Animation` instance: which asset or `AnimationBuffer` supplies the clip and which "
		 "`Skeleton::Rig` its channels were authored against, so playing a fox's walk on a dragon is "
		 "refusable."},
		{"scene.AnimationPreview",
		 "Resource: an editor's previewed animation tracks and the bone poses they produce in a world "
		 "that does not tick. Never saved, replicated or observed.",
		 true},
		{"scene.LocalWeldOffsets",
		 "Resource: on a replica, the offset each `WeldConstraint` the client made holds its parts at. "
		 "Never saved or replicated.",
		 true},
		{"scene.ScriptedPoses",
		 "Resource: the bones a script posed over the animation this tick, each with the animated pose "
		 "it covers. Never saved or replicated.",
		 true},
		{"scene.AnimationTrack",
		 "One clip playing on one animator: its play head, speed, current and target weight, fade time "
		 "and time left in the fade, loop count, priority, loop flag, blend mode, and whether it is "
		 "running or stopping."},
		{"scene.AnimatorSamples",
		 "What each Animator read out of its clips this frame besides bones: named curves and how fast the "
		 "clips travel. Never saved or sent.",
		 true},
		{"scene.MotionDatabase",
		 "On a `MotionDatabase` instance: the baked pose library a `MotionMatcher` searches. Stays with the "
		 "authority."},
		{"scene.MotionMatcher",
		 "The searching half of a `MotionMatcher` track: which library, what movement to follow and how "
		 "often "
		 "to look."},
		{"scene.MotionMatcherState",
		 "What a `MotionMatcher` is doing on the machine that searches: its planned movement, its last cost "
		 "and how often it has changed clip.",
		 true},
		{"scene.RetargetProfile",
		 "On a `RetargetProfile` instance: two rigs and the bones that follow each other, for baking one "
		 "rig's clips for the other."},
		{"scene.MorphTargets",
		 "Beside an `EditableMesh`: the shapes it can move toward, each the vertices it moves and by how "
		 "much."},
		{"scene.MorphWeights",
		 "The morph target weights authored on a part; a target not listed keeps the mesh's own default."},
		{"scene.FaceController",
		 "On a `FaceController` under a part: its expression, mouth shape and blinking."},
		{"scene.FacePoses",
		 "The face shapes one `FaceController` adds to or puts in place of the built-in ones."},
		{"scene.FaceSpeech", "The line a `FaceController` is saying: timed mouth shapes from a tick."},
		{"scene.FaceBlends",
		 "How far each shape of each face has come in, between frames; never saved.",
		 true},
		{"scene.MorphPoses",
		 "The morph target weights each part shows this frame; never saved or sent.",
		 true},
		{"scene.FootLockController",
		 "On a `FootLockController`: keeps planted feet where they landed and fits the stride to the body's "
		 "speed."},
		{"scene.FootLocks",
		 "Where each `FootLockController` is holding each foot; never saved or sent.",
		 true},
		{"scene.BoneSolves",
		 "The last solve of each IK bone controller: each bone before and after, and how far the tip "
		 "ended from its target; never saved or sent.",
		 true},
		{"scene.SpringBones",
		 "The simulated joints of each `SpringBoneController`; never saved or sent.",
		 true},
		{"scene.AnimationTrackLayer",
		 "A track's optional bone mask (saved bone names and their revision) and sync group, on tracks "
		 "that use either."},
		{"scene.AnimationEvents",
		 "The track clock's marker, loop and stop reports for the last tick, read by each script runtime "
		 "with a cursor. Never saved.",
		 true},
		{"scene.Animator",
		 "On an `Animator` instance: which rig it poses, whether the root channel moves the body and by "
		 "how much, and whether the pose may be evaluated less often at distance."},
		{"scene.UpdateCadence",
		 "Per-subject fixed-tick intervals and maximum staleness for each update domain, with stable "
		 "phase identity, owner, revision and criticality policy."},
		{"scene.UpdateCadenceState",
		 "Authority-owned last-commit state for each update domain, including consumed revisions, "
		 "generation, interval, phase and demotion hold.",
		 true},
		{"presentation.PoseCadenceHistory",
		 "Viewer-local derived visual-pose commit history keyed by animator, with bounded admission and "
		 "counts from the last presentation pass; its payload clears on snapshot restore and stays "
		 "outside replication.",
		 true},
		{"scene.AmbientOcclusionSettings",
		 "The SSAO quality `Lighting.AmbientOcclusionQuality` selects, Full or Half resolution with "
		 "depth-aware upsampling, on the Lighting service entity so it reaches Play clients. "
		 "Presentation only."},
		{"scene.Atmosphere",
		 "Per-world scattering authored on an `Atmosphere` instance under `Lighting`: the air's colour "
		 "and decay, its density and offset, and the sun's glare and horizon haze. Presentation only."},
		{"scene.AtmosphereProcedural",
		 "Extra scattering controls on an `AtmosphereProcedural` instance: planet and atmosphere scale, "
		 "Rayleigh and Mie strength, and bounded integration quality for the resident environment "
		 "compute pass."},
		{"scene.Attachment",
		 "A named point on a part: the authored local `Frame` plus the `WorldFrame` every host "
		 "recomposes each tick. The cache puts an emitter and a lamp where their part is, and its "
		 "reported write is what signals a change."},
		{"scene.AudioState",
		 "Resource: the world's one ear and master gain - listener mode, listener instance and volume, "
		 "set through `SoundService` and consumed by the client mixer.",
		 true},
		{"scene.AwakeWorld",
		 "Held by an entity that wants the world to keep ticking, with a required `Reason` naming why. "
		 "`world::DecideLifecycle` walks these rows.",
		 true},
		{"scene.Bounds",
		 "Half the extent of a part on each local axis. Render culling reads it every frame, the broad "
		 "phase every tick, and the `Size` property writes it."},
		{"scene.Bone",
		 "One joint of a rig on a `Bone` instance: its rest frame, the animated offset on top of it, its "
		 "inverse bind frame, its resolved world frame, and its palette slot and parent slot."},
		{"scene.Camera",
		 "The lens: its projection, how much it sees, near and far planes, and the tags it shows and "
		 "hides. It deliberately holds no aspect ratio, because that is a fact about a window and not "
		 "about the world; plain Camera instances are local to their viewer."},
		{"scene.CameraSubject",
		 "The camera's follow target, chosen explicitly or automatically from the local player's "
		 "Humanoid. Each camera keeps its own selection before and after becoming current."},
		{"scene.Clouds",
		 "The look of a `CloudCompute` (or `WeatherCompute`) cloud under `Lighting`: its lit colour, how "
		 "much sky it covers and how opaque that is, the speed and heading it drifts at, and its one "
		 "`Enabled` switch. Presentation only."},
		{"scene.CloudCompute",
		 "The shape of a `CloudCompute` cloud's shell-marched volume: cell and layer dimensions, fractal "
		 "detail, deterministic seed, generator shader and bounded ray-march quality for the resident "
		 "environment texture."},
		{"scene.CloudShadows",
		 "A cloud's own sun shadow settings: strength, distance, resolution, cascades and update rate. "
		 "Added when a shadow property of a `CloudCompute` is written. Present, it replaces the drawn "
		 "weather's own shadow settings, or the defaults of a cloud without weather; disabled, clouds cast "
		 "no shadow."},
		{"scene.CloudRain",
		 "What the clouds round a planet drop: whether they rain and snow, and how much. Added when a rain "
		 "property of a `CloudCompute` is written; without it they rain at a strength of one."},
		{"scene.CloudSource",
		 "On a `CloudCompute`: the `WeatherCompute` whose field it draws with its own look, every "
		 "`Clouds` and `CloudCompute` property laid over the field as presentation relative to the "
		 "default cloud. That weather then stops drawing itself; unset, each cloud draws its own volume."},
		{"scene.Constraint",
		 "A generic six-degree-of-freedom joint between two attachments: a motion mode and a limit per "
		 "axis, the drive target, stiffness, damping and force caps, a motor or servo on its X axis, and "
		 "the load that breaks it. Each Roblox constraint class is a prototype of this one row."},
		{"scene.JointAdmission",
		 "Resource: the joint row count, the rows left out past the physics joint cap and the highest "
		 "entity id solved, recounted by physics every scheduled tick and read by each joint's `Active`.",
		 true},
		{"scene.JointInstance",
		 "The two parts, local C0 and C1 frames, and enabled state shared by legacy rigid joints such as "
		 "Weld."},
		{"scene.MotorJoint",
		 "On a `Motor6D`: the `Bone` its animated rig moves the joined part with, or null while the motor "
		 "is a plain weld."},
		{"scene.TicksSincePose",
		 "Resource: the ticks captured since the limbs were last posed, by which a limb's previous frame is "
		 "known to be older than its root's. Never saved or replicated.",
		 true},
		{"scene.MotorRigState",
		 "Resource: the joint table versions the last motor rig scan saw. Never saved or replicated.",
		 true},
		{"scene.WeldConstraint",
		 "A direct rigid link between two parts whose initial relative frame is captured by the physics "
		 "world."},
		{"scene.Character",
		 "On a character `Model`: handles to its root part and its `Humanoid`. Controls, tools and "
		 "camera code all start here; which player keeps it is the `Player`'s roster."},
		{"scene.CharacterChanges",
		 "Resource: the latest possession and roster changes in order, which each script runtime reads "
		 "into the `CharacterAdded`, `CharacterRemoving` and `CharacterRosterChanged` script signals.",
		 true},
		{"scene.CharacterIntent",
		 "On a `Humanoid`: what its driver asks for (move, facing, latched jump) and the driver lease "
		 "(kind, holder, generation). The step consumes it; runtime only and never replicated.",
		 true},
		{"scene.CharacterFidelity",
		 "On a `Humanoid`: the simulation tier `character.tier` gave it, why, its tick interval, its "
		 "last step tick and what promotes it (importance, a promotion deadline, last health and state "
		 "revision). Snapshot only; never replicated or carried through a portal.",
		 true},
		{"scene.CharacterFidelitySettings",
		 "World resource: the viewer distances, hysteresis and promotion time `character.tier` tiers "
		 "characters by, and whether tiers are on. Written by `CharacterService:SetFidelitySettings`.",
		 true},
		{"scene.CharacterOutfit",
		 "On a character `Model`, or `StarterPlayer` for new spawns: the name of the built-in outfit "
		 "preset it wears. Saved and replicated as text."},
		{"scene.CharacterRoot",
		 "Tag on a character's root part: the bound controller's step owns its transform, so "
		 "`IntegrateMotion` skips it while the solver still sees it as a kinematic body.",
		 true},
		{"scene.CharacterState",
		 "On a `Humanoid`: the committed state name, the one before it, seconds in it and a revision, "
		 "plus the bounded `ChangeState` request queue and disabled set the state policy reads. Saved "
		 "and replicated as text.",
		 true},
		{"scene.CharacterStateEvents",
		 "Resource: the state changes of the last two character steps, read by each script runtime "
		 "with a cursor for `Humanoid.StateChanged` and its siblings. Never saved.",
		 true},
		{"scene.CharacterLimb",
		 "On a rig limb, an equipped tool's handle or a worn accessory's handle: which root part it "
		 "hangs off, the optional bone it follows, and its rest pose in that bone's (or root's) frame, "
		 "posed every frame.",
		 true},
		{"scene.Collider",
		 "The collision shape: kind, extent or baked geometry name, layer and mask, and whether contacts "
		 "are only reported rather than solved. Read by both physics phases every tick."},
		{"scene.QueryPassThrough",
		 "Which kinds of query go straight through a part that still collides: a camera's, an aim's, or "
		 "both."},
		{"scene.ContactReporting",
		 "Which contact news a part asks for: beginnings and endings, every step between, and pushes "
		 "over a "
		 "threshold. Read when a step publishes its contacts."},
		{"scene.BreakLimits",
		 "The push from one part and the sustained force from all of them that a part stands before "
		 "physics "
		 "reports it broken. Read when a step publishes its contacts."},
		{"scene.BreakGroup",
		 "How a structure of welded pieces comes apart: whether it breaks by itself, how many fallen "
		 "pieces it "
		 "may have and how long they stay."},
		{"scene.FallenPiece",
		 "On a piece a `BreakGroup` let go: its group, and the world tick that removes it.",
		 true},
		{"scene.DestructionLimits",
		 "Resource: how many pieces a world may let go in one tick and hold at once, and how large one "
		 "`BreakGroup` may be.",
		 true},
		{"scene.DestructionState",
		 "Resource: the pieces let go, removed and expired so far, and this tick's share of them.",
		 true},
		{"scene.CollisionShapes",
		 "Resource: the world's table of baked convex hulls and triangle meshes, looked up by the name a "
		 "`Collider::Geometry` field carries.",
		 true},
		{"scene.DeviceProfile",
		 "Resource: the device a client world is played on while one is emulated (family, the input "
		 "kinds it offers, ten-foot); absent on real hardware, where the input resources answer instead.",
		 true},
		{"scene.HeadsetState",
		 "Resource: a headset's tracked head, hands and floor in tracking space with the previous "
		 "frame's poses, tracked flags and recenter requests, read by `VRService`.",
		 true},
		{"scene.ControllerState",
		 "Resource: this host's mapped gamepad and raw joystick state for up to eight local devices, "
		 "including connection changes and sticky button edges consumed by gameplay and scripts.",
		 true},
		{"scene.EditableImage",
		 "Script-drawable RGBA8 pixels with dimensions, presentation packing policy and a revision the "
		 "client watches for upload changes."},
		{"scene.MeshSoftBody",
		 "Makes its parent part soft: stiffness, rigidity, recovery (the memory foam pull back to "
		 "shape), pressure, damping and collision; deforms an EditableMesh in place, or draws a split "
		 "copy of any other mesh in the parent's look."},
		{"scene.MeshCloth",
		 "Makes its parent part's mesh cloth of any shape: elasticity, rigidity, wind, damping, "
		 "collision, self collision, tearing and solver (XPBD or VBD), free under gravity except where "
		 "its "
		 "ClothPin children hold it to the part."},
		{"scene.ClothPin",
		 "A sphere in its MeshCloth's part frame whose vertices follow the part, at a strength from "
		 "loose to exact."},
		{"scene.SoftTissue",
		 "Soft tissue on its parent part: the surface follows the part's pose closely by Recovery, "
		 "except in its SoftTissueRegion children, which lag and jiggle as lumps."},
		{"scene.SoftTissueRegion",
		 "A sphere of its SoftTissue's part that follows loosely by Softness and keeps its own shape as "
		 "one lump by Jiggle."},
		{"scene.DeformCollider",
		 "A sphere, capsule, box or plane in its parent bone's, attachment's or part's frame that cloth, "
		 "strands, spring chains and soft tissue of its Group in the same model are kept out of."},
		{"scene.DeformColliderGroup",
		 "The ColliderGroup of a deformable: which DeformColliders it meets beside parts."},
		{"scene.DeformInertia",
		 "How much of the body's motion a deformable feels: world and local inertia, speed limits, a "
		 "centrifugal share and teleport handling."},
		{"scene.ClothLimits",
		 "A MeshCloth's limits from its animated place: max distance, a backstop sphere, a per-vertex "
		 "weight attribute, its layer and proxy edge length."},
		{"scene.SpringBoneChain",
		 "A SpringBoneController's swing: gravity, stiffness back to the animated pose, damping, an "
		 "angle limit and a blend weight for the bone chain its IKHierarchyChain names, and the SkinMesh "
		 "part it dual-quaternion skins onto that chain."},
		{"scene.EditableMeshFit",
		 "A fixed box the renderer and mesh tracking fit an `EditableMesh` into its part with, instead "
		 "of the box its positions span, so a mesh whose vertices move every frame (an in-place soft "
		 "body) does not shift; local to the writing machine."},
		{"scene.EditableMesh",
		 "Script-built geometry with presentation packing policy and a revision the client watches for "
		 "upload changes; authored arrays remain canonical for editing and collision."},
		{"scene.BodyIdentity",
		 "Globally unique persistent body key and lifetime generation, preserved by rename and reparent "
		 "and refused when a live key collides.",
		 true},
		{"scene.BodyIdentityAuthority",
		 "Per-world authority holding the stable namespace and next sequence used to mint persistent "
		 "body identities.",
		 true},
		{"scene.EditableMeshCollision",
		 "Resource: which revision of each `EditableMesh` already has a collision shape baked for it, so "
		 "a mesh a script is still editing is baked once per change and not once per tick.",
		 true},
		{"scene.Gravity",
		 "Per-world gravity acceleration applied to dynamic simulated bodies before physics integrates "
		 "them; omitting the resource disables gravity, while `PrepareGravity` supplies Earth's default.",
		 true},
		{"scene.ParkedMotion",
		 "Resource: which moving bodies physics leaves out of the tick under way because their region is "
		 "over its quota, so gravity does not speed them up either. Empty between ticks.",
		 true},
		{"scene.FallHeight",
		 "Resource: the height below which moving bodies are removed and characters die. Set through the "
		 "`workspace.FallenPartsDestroyHeight` property.",
		 true},
		{"scene.SmoothTerrain",
		 "On the `Terrain`: whether its ground is a field that is edited in place, the metres between two "
		 "samples of it, how far and how finely it is drawn, and how many rivers run through it."},
		{"scene.TerrainRegion",
		 "On a `TerrainRegion`: the edited bricks of one cube of ground, 32 voxels a side, and the "
		 "water painted in it. Everywhere else the ground is what the recipe makes."},
		{"scene.TerrainPack",
		 "On a `TerrainPack`: the edited ground of one patch of a planet that nobody is near, 128 voxels a "
		 "side, packed. Saved with the world and never sent."},
		{"scene.TerrainLayer",
		 "On a `TerrainLayer`: the material or colour the ground is covered with, and the slopes and heights "
		 "it covers."},
		{"scene.TerrainGathered",
		 "Resource: what of the ground was edited, as one sorted volume and by place, kept in step with the "
		 "regions and packs. Never saved or sent.",
		 true},
		{"scene.TerrainHeights",
		 "Resource: the heights of the squares of ground last made solid, kept so that an edit builds them "
		 "again quickly. Never saved or sent.",
		 true},
		{"scene.TerrainIsland",
		 "On a `TerrainIsland`: where one island of the generator `Isles` lies, how large it is and what "
		 "kind "
		 "of land and shore it has."},
		{"scene.TerrainPlanet",
		 "On a `TerrainPlanet`: where a round body lies, how large it is, how hard it pulls and what its map "
		 "is made from."},
		{"scene.PlanetMaps",
		 "Resource: the baked maps this machine holds, by the name a `TerrainPlanet` asks for. Filled by its "
		 "host, never saved or sent.",
		 true},
		{"scene.FarWoodsShown",
		 "Resource: how the woods of round ground go on past the last tree that stands, from the layer of "
		 "plants that reaches furthest. Never saved or sent.",
		 true},
		{"scene.CameraGround",
		 "On a camera a host has drawn: how much of the smooth ground its last picture shows, and whether "
		 "that is all of it. Answers `Camera.GroundReady` and `Camera.GroundFineWithin`. Never saved or "
		 "sent.",
		 true},
		{"scene.TerrainPad",
		 "On a `TerrainPad`: a level place worked into smooth ground, how large it is and which layer covers "
		 "it."},
		{"scene.TerrainRoad",
		 "On a `TerrainRoad`: the points a road runs through, its width and grade and which layer covers it."},
		{"scene.TerrainRivers",
		 "Resource: the islands, rivers, ponds, roads and pads of the recipe's ground, or the work that is "
		 "making them. Never saved or sent: every machine makes the same.",
		 true},
		{"scene.FoliageBuilt",
		 "On a `FoliageField` with a generator: the batches this machine built from its settings, and the "
		 "signature of the settings they came from. Never saved or sent.",
		 true},
		{"scene.TrampleMemory",
		 "Resource: where characters, moving parts and scripts went over the ground of a world whose plants "
		 "have a `TrailSeconds`, and who is on their way. Never saved or sent: each machine sees it happen.",
		 true},
		{"scene.TrampleCalls",
		 "Resource: the last places `VegetationService:Trample` pressed on the authority, for its clients.",
		 true},
		{"scene.FoliageField",
		 "On a `FoliageField`: the authored batches of plants, 32 bytes a plant with no entity each, or the "
		 "generator, seed and box that every machine rebuilds them from."},
		{"scene.FoliageSpecies",
		 "On a `FoliageSpecies`: the meshes of one kind of plant with their distances, wind and leaf "
		 "surface, and how the scatter brush places it. A batch finds it by the instance's name."},
		{"scene.InstanceGroup",
		 "On an `InstanceGroup`: its packed points, 48 bytes each with no entity of their own, and the seed "
		 "that shares its meshes out among them."},
		{"scene.InstanceMesh",
		 "On an `InstanceMesh`: the part a group's points are drawn as, its share of the mixed ones and how "
		 "far their size and shade stray."},
		{"scene.GpuBodyField",
		 "On a `GpuBodyField`: the shapes its debris is made of, how that debris collides, and the "
		 "recent "
		 "bursts and pushes asked of it. The bodies exist only on the device that draws them."},
		{"scene.GpuParticleField",
		 "Authored configuration for a generic device-local particle field, including spawn samples, "
		 "bounds, velocity response, visual layers and styles; live particle positions stay on the GPU."},
		{"scene.GpuParticleSource",
		 "On a `GpuParticleField`: the `WeatherCompute` whose precipitation it draws. The weather "
		 "supplies where and how fast rain, snow and hail fall; the field supplies their look, a "
		 "population cap and a rate scale. A `WeatherVortex` carries the field's own particles instead."},
		{"scene.Humanoid",
		 "On a `Humanoid`: the tuning the bound controller reads (walk, swim and jump speed, step height, "
		 "slope limit, ground snap, hip height, auto-rotate, platform stand), health, and the ground "
		 "facts, move direction and external velocity the character step commits."},
		{"scene.InputState",
		 "Resource: this host's keyboard, mouse and focus state for the current frame, with last-frame "
		 "copies and sticky press edges. It is a machine's own input, never another's.",
		 true},
		{"scene.TouchState",
		 "Resource: this host's touch screen as a ring of finger and gesture events (start, move, end, "
		 "tap, long press, pan, swipe, pinch, rotate) with a write count each script runtime reads up to, "
		 "plus whether touch is present. "
		 "It is a machine's own input, never another's.",
		 true},
		{"scene.ImageGraph",
		 "On an `ImageGraph` instance: the signed graph asset, world-unique key, selected output, typed "
		 "input overrides and local revision the client watches to resolve ordinary image outputs."},
		{"scene.Light",
		 "A point, spot or surface light: colour, brightness, range, cone angle, face and enabled flag. "
		 "The client walks these rows and fills its lighting uniforms."},
		{"scene.LightingService",
		 "On the single `Lighting` service instance: ambient and outdoor ambient colour, sun brightness, "
		 "time of day, geographic latitude and the default render feature policy."},
		{"scene.BloomEffect",
		 "On a child of `Lighting`: whether bloom contributes and its intensity, brightness threshold "
		 "and spread radius."},
		{"scene.StarsEffect",
		 "On a child of `Lighting`: the procedural point-star field drawn per pixel in the sky pass, "
		 "with density, size, brightness, tint, twinkle and horizon fade."},
		{"scene.AuroraEffect",
		 "On a child of `Lighting`: the curtains of aurora the sky pass draws behind the clouds, with "
		 "brightness, cover, speed, seed and the colours of foot and top."},
		{"scene.DepthOfFieldEffect",
		 "On a child of `Lighting`: whether depth of field contributes and its blur intensity, focus "
		 "distance, focus range and radius."},
		{"scene.FogEffect",
		 "On a child of `Lighting`: whether distance fog contributes, its colour, the start and end "
		 "distances of its linear fade, and the distance of the haze that can take its place."},
		{"scene.GodRaysEffect",
		 "On a child of `Lighting`: whether sun shafts contribute and their intensity, brightness "
		 "threshold and spread radius."},
		{"scene.RaytraceOptions",
		 "On `Lighting`, or on an old child of it, which goes first: whether rays light the world, and the "
		 "size, rays, reach and denoising of each part of the light. A host that draws turns it into a "
		 "frame of its own."},
		{"scene.LODAuto",
		 "Automatically produced coarse mesh artifacts, their triangle ratios, generation strategy, "
		 "level count, projected quad-area target, and optional final billboard texture. On a container "
		 "its policy reaches every drawable descendant without a nearer row."},
		{"scene.LODCustom",
		 "Per-level authored mesh overrides and an optional final billboard texture. Nil fields inherit "
		 "the matching `scene.LODAuto` field and valid fields take precedence."},
		{"scene.LODHider",
		 "The distance from each view's eye past which an item is not drawn. Applies to every drawable "
		 "below its holder unless a nearer row overrides; zero never hides."},
		{"scene.LODImpostor",
		 "The distance at which an item's coarsest mesh hands over to an impostor drawn from it. Applies to "
		 "every drawable below its holder unless a nearer row overrides; below zero never."},
		{"scene.LODSettings",
		 "Per-item LOD distance floors, inherited by drawable descendants. An all-zero row inherits the "
		 "active view's default mesh LOD distances."},
		{"scene.RenderEffects",
		 "A bounded list of compute and post-processing graph nodes attached to one visual, with "
		 "selection masks, ordering, revisions, stages, and enabled state; Studio offers compatible "
		 "enabled visual nodes from the active profile plus `None` to clear a slot."},
		{"scene.LocalPlayer",
		 "Resource: the `Player` this host is looking through, or null on a server. It backs the "
		 "`Players.LocalPlayer` property.",
		 true},
		{"scene.LocalizationSource",
		 "On a `LocalizationTable`: the locale its Source column is written in, where that is not `en`."},
		{"scene.LocalizationViewer",
		 "On `LocalizationService`, in a world somebody is looking at: the locale the interface is shown "
		 "in "
		 "and the one the operating system asked for. Never saved or sent.",
		 true},
		{"scene.CellActivities",
		 "Resource: the streaming cells that may stand still while nobody is near, whether each runs, "
		 "rests "
		 "or is out of the world, and the contents of those that are out. Never sent."},
		{"scene.CellCoverage",
		 "On an authored subtree whose bounds leave its home cell: every streaming cell they touch, so "
		 "the "
		 "cell is loaded for a viewer who can only see the far end."},
		{"scene.CellMember",
		 "On the root of an authored subtree: the streaming cell its pivot was authored in. Written by "
		 "`AssignCells` from authored placements and not moved as the subtree moves."},
		{"scene.CellResidency",
		 "On a `StreamingCell`: what the cell is doing in this process, with its revision, demand, bytes "
		 "and "
		 "last failure. Never saved or sent.",
		 true},
		{"scene.RegionGrants",
		 "On a `Player`: the `Manual` regions a script loaded for them alone, by number."},
		{"scene.RegionPasses",
		 "On a `Player` who plays from another machine: the group regions that machine has all of, by "
		 "number. Written by the host from what the machine has acknowledged."},
		{"scene.RegionVisits",
		 "Resource: which player's character is in which region. Saved and never sent.",
		 true},
		{"scene.FittedShapes",
		 "Resource: the baked collision geometry of each part that draws its mesh centred or stretched, "
		 "placed the same way. Derived from the colliders, the parts and `CollisionShapes`. Never saved or "
		 "sent.",
		 true},
		{"scene.ShapedColliders",
		 "Resource: the colliders whose shape is built from an editable mesh, and the geometry wanted as "
		 "a "
		 "compound, kept from what changed. Derived from the colliders. Never saved or sent.",
		 true},
		{"scene.SimulatedSubtrees",
		 "Resource: the subtrees that simulate, which of them joints connect, and the cell list they are "
		 "checked against. Derived from the tree. Never saved or sent.",
		 true},
		{"scene.StreamingCellDeclaration",
		 "On a `StreamingCell`: its grid position, policy, priority and placeholder, the cells its "
		 "contents "
		 "touch, and the name and content root of its baked bundle."},
		{"scene.StreamingEvents",
		 "Resource: cells that appeared, went or failed at the last publication barriers, read by each "
		 "script runtime with a cursor. Never saved.",
		 true},
		{"scene.StreamingLeases",
		 "Resource: regions scripts asked to keep loaded, each with an owner and an expiry tick.",
		 true},
		{"scene.StreamingOverride",
		 "On an instance whose `StreamingMode` is not `Automatic`: kept out of every cell, or kept "
		 "loaded "
		 "with each child placed on its own."},
		{"scene.StreamingSettings",
		 "On `WorldStreamingService`: the cell size, the load, leave and simulation ranges, what far "
		 "cells do "
		 "and the budgets."},
		{"scene.StreamingRegion",
		 "On a `StreamingRegion`: its number, shape, when it is loaded, and whether it is a cell of its "
		 "own."},
		{"scene.Suspended",
		 "Tag on a body, character, animation or script in a streaming cell that rests: physics, "
		 "animation "
		 "and the script runtimes leave it as it is. Never sent."},
		{"scene.AwaitsGround",
		 "Tag on a body or character that is held, with `scene.Suspended`, because a planet beside it still "
		 "waits for its map, or the ground beside it for its edits. Never sent."},
		{"scene.EditsAround",
		 "On the root of a character whose player looks on from another machine: how many edited regions of "
		 "a planet's ground that machine must have round it before it moves the character by itself. Written "
		 "by the host, sent with the pose."},
		{"scene.TerrainLateEdits",
		 "On the Terrain: large edits of a planet's ground that a script made and that are still worked out "
		 "behind the ticks, with the ticks until each lands. Never sent."},
		{"scene.WorldShard",
		 "Resource: which shard of a distributed world this is and who owns every cell. Saved and never "
		 "sent.",
		 true},
		{"scene.PlacementCut",
		 "On something `CutTo` put elsewhere: how many times. A view that finds another count forgets "
		 "where it drew the thing before, so motion blur and temporal passes see no jump.",
		 true},
		{"scene.LocalReveal",
		 "On a part whose `Visible` is off: how much of it this machine draws all the same. The streamer "
		 "puts it on what stands in for a cell that is not loaded.",
		 true},
		{"scene.AutomationState",
		 "Resource: the emulated input a world's scripts asked for and have not been fed yet, and what "
		 "it holds down. The host feeds it to its input adapter. Never saved or sent.",
		 true},
		{"scene.VirtualDevicePlayback",
		 "Resource: the recorded device samples and cancellations a world plays instead of live ones, and "
		 "how far it has come. Never saved or sent.",
		 true},
		{"scene.VirtualDeviceRegistry",
		 "Resource: the virtual devices scripts and host bridges feed, with their definitions, committed "
		 "values, status and recent changes, which each script runtime reads with a cursor. Never saved "
		 "or sent.",
		 true},
		{"scene.ShardPassenger",
		 "On a `Player` in a shard: the secret its client claims it with in the next shard, whether the "
		 "client can go there yet, and the last input it had. Saved and never sent.",
		 true},
		{"scene.ShardBirth",
		 "On a `Player` of a distributed world from the end of one character until the next one stands: how "
		 "far the way over the home shard is, which makes it. Saved and never sent to a client.",
		 true},
		{"scene.ShardGuest",
		 "On the root of a subtree another shard simulates here because it touches bodies of this shard. It "
		 "goes home once it has touched none of them for a second."},
		{"scene.OfferedPiles",
		 "Piles over a border that go to another shard at the end of this tick. Never saved."},
		{"scene.ShardGhost",
		 "On every instance of a copy that a shard holds of what is past its border: the shard that has "
		 "the real one. Saved and never sent."},
		{"scene.ShardNeighbours",
		 "Resource: what a shard last told and heard from each of its neighbours about what is near the "
		 "border. Neither saved nor sent."},
		{"scene.ShardCommons",
		 "Resource: the instances outside cells and the players this shard tells the others about, and what "
		 "changed of them. Neither saved nor sent."},
		{"scene.ShardPlayers",
		 "Resource: players who came from or went to another shard, so a script hears of each of them once. "
		 "Saved and never sent."},
		{"scene.LocalTransparency",
		 "A per-viewer override of `Visual::Transparency`, written only through `SetLocalTransparency`, "
		 "that fades a part standing between the camera and what it is watching.",
		 true},
		{"scene.MaterialCatalogue",
		 "Resource: the derived table of texture sets per material name, filled by the content pump and "
		 "read by `ResolveMaterials`. It is not authored and not saved.",
		 true},
		{"scene.ContentEffect",
		 "Optional row on a `Material`, `ParticleEmitter`, `Beam`, `Trail`, `PhysicalParticleField`, "
		 "`GpuParticleField` or cloud: the `SurfaceEffect` grade (thermal, night vision, CCTV, swirl) "
		 "its own final colour goes through, and a shader: a physical particle field's surface shader "
		 "(`Shader`) or an emitter's, field's or cloud's `Content` hook (`ContentShader`)."},
		{"scene.MaterialRef",
		 "On a `Material` instance: the material asset it names, its own maps, channels and factors over "
		 "that asset's, and the shader that draws the parts wearing it. `ResolveMaterials` reads it onto "
		 "every such part."},
		{"scene.MaterialBinding",
		 "On a drawable pointed at a shared `Material` with `MaterialInstance`: which one. It wins over a "
		 "`Material` child, and a part that was never pointed at one has no row."},
		{"scene.MeshCatalogue",
		 "Resource: what the content pump learned about each loaded mesh - triangle count and the "
		 "texture sheets its submeshes name. It backs `MeshPart.TrianglesCount`.",
		 true},
		{"scene.Motion",
		 "Linear and angular velocity in world space. Physics integrates it every tick for every body "
		 "carrying `Simulated`; gravity and the control pass write it."},
		{"scene.NetworkOwner",
		 "Which `Player` simulates this body; a null handle means the server does. "
		 "`ReclaimAbandonedOwnership` scans it every tick and clears owners that have gone."},
		{"scene.PhysicsProperties",
		 "Per-part density, friction and elasticity overrides, used by the narrow phase and by the mass "
		 "computation only when the `Custom` flag is set."},
		{"scene.Pivot",
		 "The handle an instance is posed about, stored in its own frame and composed as "
		 "`Transform::Frame * Offset`. `PivotOf`, `PivotTo` and the editor gizmo read it."},
		{"scene.PlayerCharacters",
		 "On a `Player`: the bounded roster of character models it keeps, the active one it possesses "
		 "and the possession revision moves are stamped with. It backs `Player.Character` and the roster "
		 "methods."},
		{"scene.PlayerIdentity",
		 "On a `Player`: the `UserId` a game keys saved data by, the display name shown instead "
		 "of the instance name, and this player's own respawn delay."},
		{"scene.PlayerLocale",
		 "On a `Player`: the locale that person's client reported, checked by the server. Other clients "
		 "are "
		 "not told."},
		{"scene.PlayerNetworkComponent",
		 "On a `Player`: extra artificial one-way latency in milliseconds, so a host can test under a "
		 "worse connection than the one it actually has."},
		{"scene.PlayerRespawn",
		 "Present only between losing a character and gaining the next, and holds the tick "
		 "`UpdateRespawns` will spawn the replacement on.",
		 true},
		{"scene.RosterMember",
		 "Tag on a character `Model` some player's roster holds, so `ReclaimOrphanedCharacters` can tell "
		 "a character whose player left from an NPC.",
		 true},
		{"scene.PlayerTeam",
		 "On a `Player`: which `Team` instance it belongs to. A player on no team simply has no row."},
		{"scene.PlayersService",
		 "On the single `Players` service instance: the admission cap, the next auto-assigned user id, "
		 "the default respawn delay, and whether characters load automatically."},
		{"scene.StarterPlayer",
		 "On the `StarterPlayer` service: whether a world without a `PlayerModule` gets the engine "
		 "defaults, and the `ModuleScript` that drives characters."},
		{"scene.PlayerCameraSettings",
		 "On `StarterPlayer` and every `Player` (copied on join): camera zoom limits, `CameraMode` and "
		 "whether shift lock is allowed. Stored only; the default camera script reads them."},
		{"scene.LocalMoveIntent",
		 "Resource on a client: the local player's move, facing and jump request from `Player:Move`, "
		 "`Player:SetFacingDirection` and `Humanoid.Jump`, with the portal crossing the move was read "
		 "against, and the `HipHeight` and `PlatformStand` a script set on its own character. Sent as a "
		 "move input or applied through the player's lease; never replicated.",
		 true},
		{"scene.RenderPose",
		 "Resource on a predicting client: where its own character's root is drawn this frame, read by "
		 "`BasePart:GetRenderCFrame`. Never replicated.",
		 true},
		{"scene.PortalTransit",
		 "How many times a body has been through a wormhole and the cumulative map the crossings "
		 "applied. The wormhole ride writes it and it travels with the body.",
		 true},
		{"scene.PortalTransitSeen",
		 "Which `PortalTransit::Serial` this viewer has already snapped its interpolation for, so one "
		 "crossing is corrected once and never twice.",
		 true},
		{"scene.Wormhole",
		 "One wormhole mouth: the other mouth it pairs with (this one is side A), the far world's name "
		 "(which makes the other mouth a stand-in for that world's), the mouth shape and size, and the "
		 "throat's depth, squash, rim softness and lens radius. Resolved into a bounded pair snapshot "
		 "the renderer lenses and captures from."},
		{"scene.WormholeCrossingLog",
		 "The authority protocol steps (Offer, Commit, Cancel) recorded at throat centres since the last "
		 "read, capped so an unread log stays bounded.",
		 true},
		{"scene.WormholeFramePiece",
		 "One static box of a doorway mouth's frame, made and moved by physics from its mouth so the "
		 "opening is the only way into bent space.",
		 true},
		{"scene.WormholeFarCasts",
		 "Camera-arm pieces past a cross-world mouth that a world's scripts asked to be cast in the far "
		 "world, and the host's answers from the last frame.",
		 true},
		{"scene.EyeWorld",
		 "The far world the active camera's eye is in after it left through a cross-world mouth, there only "
		 "while it is away.",
		 true},
		{"scene.WormholeRider",
		 "A body or camera inside a throat: its point, direction, speed and carried axes on the 4D "
		 "surface, and the collider and motion parked while it rides.",
		 true},
		{"scene.WormholeRiding",
		 "The replicated view of a body rider, so observers draw it lensed and a predicting client "
		 "continues it through the throat.",
		 true},
		{"scene.WormholeTraveller",
		 "What an owner-moved thing (a camera's controller, a script, a tween) wrote last and what this "
		 "system wrote back, so its moves carry through a mouth smoothly.",
		 true},
		{"scene.PostProcessing",
		 "Resource: the fragment shader that replaces the engine's own tonemap for this world. An "
		 "invalid name leaves the default pass in place.",
		 true},
		{"scene.PreviousTransform",
		 "Where `Transform::Frame` stood when the current tick began. The presentation pass blends "
		 "between the two so drawing stays smooth between ticks.",
		 true},
		{"scene.PublishedCatalogue",
		 "Resource: the published mesh names in manifest order, as the content pump saw them. It backs "
		 "`ContentService:GetPublishedMeshes`.",
		 true},
		{"scene.Rendered",
		 "Marks exactly the entities a draw list should contain, added and removed only by "
		 "`SyncRendered`; the `Mark` byte is that walk's own scratch and is zero between passes.",
		 true},
		{"scene.RenderedSignature",
		 "Resource: a rolling hash of the instance tree `SyncRendered` last ran against, so the walk can "
		 "early-out on a frame where nothing structural moved.",
		 true},
		{"scene.RigidBody",
		 "Mass, linear and angular damping, body kind and collision detection mode of a physics body. "
		 "Gravity "
		 "queries it every tick and the contact solver reads it per contact."},
		{"scene.RigKeypoint",
		 "One authored named semantic point under a skeleton: its joint slot and joint-local frame. The "
		 "data-rig export derives its current world frame from the named joint pose."},
		{"scene.Service",
		 "On each service instance: who may see its children, and whether an author is allowed to delete "
		 "or reparent it. Checked at install and at lookup."},
		{"scene.ShaderSource",
		 "The fragment-stage GLSL a `ShaderScript` holds, verbatim and not interned, with a revision "
		 "bumped on every write so a compiler knows when to rebuild."},
		{"scene.BakedShader",
		 "Optional row on a `MaterialGraph`: the `.ashader` asset its used shaders were baked into. A client "
		 "asks for the asset and installs its words where the text still matches, and compiles where it "
		 "does not."},
		{"scene.ShaderLens",
		 "A placed spherical HDR image-warp region. It only bends what is behind it and adds no colour. "
		 "Its lens shader name and numeric controls are authored world data; the renderer resolves a "
		 "bounded value snapshot before presentation."},
		{"scene.LightEmitter",
		 "A glow placed by its parent part or attachment: colour, brightness, reach and whether it peaks "
		 "at the centre or on the inscribed sphere. Resolved into the lens snapshot and drawn additively "
		 "after every lens, so a glow needs no lens and a lens never glows."},
		{"scene.ClothGroup",
		 "One cloth simulation: the gravity, wind, damping or bounciness, thickness, friction, substeps, "
		 "collision settings and solver (XPBD or VBD) every ClothLattice under it steps with."},
		{"scene.ClothLattice",
		 "One authored cloth grid: where it is built, its size, particle columns and rows, mass, "
		 "elasticity, rigidity and tear stretch. Its particles live in the deform runtime, not in this "
		 "row."},
		{"scene.ClothSeam",
		 "Joins an edge of one ClothLattice to an edge of another, pulling them together or keeping "
		 "their gap, with its own elasticity."},
		{"scene.ClothAnchor",
		 "Holds a point, edge, corner or the whole of its parent ClothLattice to a target instance, or "
		 "to where it was built, with a strength from a pull to a pin."},
		{"scene.MeshTracker",
		 "Names the mesh-bearing instance whose vertices and surface points its TrackedVertex and "
		 "TrackedTriangle children report, and whether they compute normals and colours."},
		{"scene.TrackedVertex",
		 "One vertex index of its parent MeshTracker's mesh. Its world position, normal, UV, colour and "
		 "PBR values are computed when read."},
		{"scene.TrackedTriangle",
		 "A surface point on its parent MeshTracker's mesh: a triangle, barycentric weights and an "
		 "offset along the normal, the same spot in every pose. Computed when read."},
		{"scene.SoftBody",
		 "Makes its Mesh soft: the stiffness, volume pressure, shape retention, damping, mass, collision "
		 "and substeps the deform runtime steps it with, and which of the deformed and rest shapes a "
		 "presenting side draws."},
		{"scene.SoftBodyLayer",
		 "A sphere in its parent SoftBody's mesh frame whose vertices give way more or crease more than "
		 "the rest of the body."},
		{"scene.IKBoneController",
		 "The settings every IK bone controller solves with: its target and pole instances, solver, "
		 "iterations, tolerance, blend weight, and whether it solves itself each presented frame."},
		{"scene.IKHierarchyChain",
		 "An IK chain read off the bone tree: a root bone and how many first-child bones below it to "
		 "follow."},
		{"scene.IKCustomChain", "An IK chain listed bone by bone, up to 32, in the order a script set it."},
		{"scene.Simulated",
		 "Tag meaning physics owns this body's motion. `Anchored = false` adds it and `Anchored = true` "
		 "removes it; every dynamic query filters on its presence.",
		 true},
		{"scene.SkyboxCompute",
		 "Procedural sky controls on a `SkyboxCompute` instance: zenith, horizon and ground colours, "
		 "deterministic stars and sun size, generated into one resident environment texture."},
		{"scene.SkyboxTextures",
		 "Six CDN texture names on a `SkyboxTextures` instance, one per cube face. Only the first such "
		 "instance below `Lighting` is selected and demanded."},
		{"scene.Skeleton",
		 "On a skinned drawable: what the file called the rig, and how many palette slots the mesh's "
		 "vertex joint indices may name. `Bone` rows under it are the joints."},
		{"scene.Sound",
		 "What a sound is rather than a sound playing: asset name, sound group, volume, stereo pan, "
		 "roll-off distances and looped. The client's mixer walks these rows every frame."},
		{"scene.SoundPlayback",
		 "Whether a sound plays and from where: a position, the tick it was at and the speed from there. "
		 "Written on a play, pause, seek or speed change, so nothing crosses while a sound plays."},
		{"scene.SoundGroup",
		 "On a `SoundGroup`: the volume multiplied into every sound that names it and every group inside "
		 "it."},
		{"scene.SoundProgress",
		 "What this machine has reported about a sound: its last playback, loops and loaded clip. Local "
		 "and never saved."},
		{"scene.SoundSpot",
		 "The point a parentless copy of a sound is heard from, kept by the machine that plays it. Local and "
		 "never saved."},
		{"scene.LocalSound",
		 "What a client's own scripts changed on a server's sound, kept until the server changes the same "
		 "field. Local and never saved."},
		{"scene.LocalSoundGroup", "`scene.LocalSound` for a sound group's volume."},
		{"scene.SoundLengths",
		 "Length in seconds of each clip this machine holds, filled by its host. Local and never saved."},
		{"scene.SoundEvents",
		 "The latest plays, pauses, loops and ends, read by the script runtimes. Local and never saved."},
		{"scene.ChatChannel",
		 "On a `ChatChannel` under `ChatService`: whether every player joins it and whether only the "
		 "server may post. Its instance name is the channel name."},
		{"scene.ChatMember",
		 "On a `ChatMember` under a channel: the `Player` it admits, whether they may send, whether they "
		 "are muted, and whether the sender is named by `DisplayName`."},
		{"scene.SpawnLocation",
		 "On a spawn pad: which team colour it serves, whether it takes anyone regardless, and whether "
		 "it is a spawn at all. `FindSpawn` reads all three."},
		{"scene.Surface",
		 "The physical material name a part feels like, resolved against the world's `SurfaceTable` once "
		 "per contact. Separate, on purpose, from what the part looks like."},
		{"scene.Sun",
		 "Per-world singleton directional light: the direction it shines and the ambient standing in for "
		 "sky on the faces it misses.",
		 true},
		{"scene.SurfaceAppearance",
		 "How a drawable's surface is rendered: the tint, emission, alpha and shader values a part "
		 "authors, and the maps, factors and shader `ResolveMaterials` derives from its `Material`, "
		 "which are never saved or sent."},
		{"scene.SurfaceBounces",
		 "Resource: how deep a mirror may show another mirror, or zero to let the engine decide. Set "
		 "through the `workspace.SurfaceBounces` property.",
		 true},
		{"scene.SurfaceCamera",
		 "Authored camera subtype for a mirror pane: render-texture size, redraw cap, tag filter, "
		 "post-grade, projection face and surface slot; unlike a plain Camera, it is not a viewer-local "
		 "runtime class."},
		{"scene.SurfaceLens",
		 "The off-axis frustum and oblique clip plane `AimSurfaceCameras` fits to a mirror every frame. "
		 "Derived from where the local eye stands, never authored.",
		 true},
		{"scene.SurfaceLimit",
		 "Resource: how many surface panes may be drawn at once, from zero upward. Set through the "
		 "`workspace.MaxSurfaces` property.",
		 true},
		{"scene.SurfaceMasks",
		 "The surface masks painted on a part or on the terrain: per mask, the painted tiles by facing, "
		 "depth and place, and the size and cell they were laid out at.",
		 false},
		{"scene.SurfaceMaskTable",
		 "Resource: the surface masks this world names and the colour each is shown in, with the count "
		 "their revisions are drawn from.",
		 true},
		{"scene.SurfaceTable",
		 "Resource: the world's material table, mapping a `Surface::Material` name to its friction, "
		 "restitution, rolling resistance, combine modes and conveyor velocity, plus the contact rules "
		 "between two names.",
		 true},
		{"scene.CollisionGroups",
		 "Resource: the world's collision groups, at most thirty-two, and the matrix of which pairs "
		 "meet. "
		 "The index is the bit `Collider::Layer` holds.",
		 true},
		{"scene.LocalTagNames",
		 "Resource: the tag names a replica's own scripts registered, put back into the `TagTable` each "
		 "time the authority's arrives.",
		 true},
		{"scene.TagTable",
		 "Resource: the registered tag names, at most sixty-four, whose index is the bit `Tags::Mask` "
		 "sets. A mask means nothing without the table beside it.",
		 true},
		{"scene.Tags",
		 "One bit per registered tag, named by the world's `TagTable`. Read by tag-filtered surface "
		 "cameras and by every `CollectionService:GetTagged` call.",
		 true},
		{"scene.Team",
		 "On a `Team` instance: the side's colour, which is the thing spawn pads are matched against. "
		 "Deliberately nothing else."},
		{"scene.TextContent",
		 "The text a `StringValue` or `LocalizationTable` holds, verbatim and not interned. Written "
		 "through the `Value` property and by Rojo `.txt`/`.csv` sync."},
		{"scene.BoolValue", "The boolean stored by a `BoolValue` instance."},
		{"scene.CFrameValue", "The coordinate frame stored by a `CFrameValue` instance."},
		{"scene.Color3Value", "The colour stored by a `Color3Value` instance."},
		{"scene.IntValue", "The signed 64-bit integer stored by an `IntValue` instance."},
		{"scene.NumberValue", "The double-precision number stored by a `NumberValue` instance."},
		{"scene.ObjectValue", "The entity reference stored by an `ObjectValue` instance."},
		{"scene.RayValue", "The ray stored by a `RayValue` instance."},
		{"scene.Vector3Value", "The vector stored by a `Vector3Value` instance."},
		{"scene.Terrain",
		 "Component: the authored recipe on the generated Terrain instance under Workspace. It stores "
		 "the graph, seed, chunk extent and resolution, vertical extent and view distance, while "
		 "generated ground remains derived."},
		{"scene.TerrainChunk",
		 "Which chunk a generated `TerrainChunk` part is and which recipe built it. Local derived state: "
		 "never saved or replicated, and a stale row is rebuilt.",
		 true},
		{"scene.RootMotionClips",
		 "Per-world root-joint curves and clip timelines (length and markers) the simulation reads for "
		 "root motion and the track clock. Not saved: hosts record them again from the content they "
		 "hold.",
		 true},
		{"scene.RootMotionDrives",
		 "This tick's root-motion velocity and turn rate by body, rebuilt each tick by `ApplyRootMotion` "
		 "and read by `StepCharacters`.",
		 true},
		{"scene.ClimbingAffordance",
		 "On a body climbing a Climbable part: the part it climbs. Set by the character walk, removed "
		 "the tick climbing stops, never saved.",
		 true},
		{"scene.AffordanceInteractionLog",
		 "Resource: a bounded log of accepted Interactable interactions (part, character, affordance Id) "
		 "that each script runtime reads past its own cursor. Never saved.",
		 true},
		{"scene.TextureCatalogue",
		 "Resource: the flipbook facts - grid, frame count and rate - the content pump learned about "
		 "each loaded texture.",
		 true},
		{"scene.Tool",
		 "On a `Tool` instance: where its handle sits relative to the grip point, whether it can be "
		 "used, and whether a click uses it. The grip pose and `ActivateTool` read it."},
		{"scene.ToolActivationState",
		 "Resource: the world's accepted tool uses, which each script runtime reads past its own cursor, "
		 "the uses a replica still has to send, and the rate each client spends. Never saved.",
		 true},
		{"scene.Accessory",
		 "On an accessory: the matching handle and character attachment references. The hierarchy "
		 "determines equip state; the pose pass carries its handle as one CharacterLimb."},
		{"scene.Transform",
		 "Where a thing is: a world-space CFrame, never relative to a parent. The component almost every "
		 "system reads."},
		{"scene.Transient",
		 "Marks a viewer-owned subtree omitted from authored game saves, so local viewport state cannot "
		 "become shared world content.",
		 true},
		{"scene.VectorField2D",
		 "A planar vector field over its local XZ plane: constant, radial and tangential flow, "
		 "optionally bounded and faded, that descendants select as their nearest field ancestor."},
		{"scene.VectorField3D",
		 "A three-dimensional vector field: constant, radial and axis-directed tangential flow, "
		 "optionally bounded and faded, that descendants select as their nearest field ancestor."},
		{"scene.Visual",
		 "What a drawable looks like: mesh, tint, transparency, visibility, shadow casting, editor lock, "
		 "and which mirror surface it shows. The draw-list walk reads it every frame."},
		{"scene.ObservationTrace",
		 "Optional caller-chosen id stamped on observation records about this body. It travels with the "
		 "body through wormholes, so one id follows a player across worlds and processes."},
		{"scene.Volume",
		 "A placed participating medium: coloured, bounded density with extinction, falloff, noise and "
		 "ray-march controls. `ResolveVolumes` copies enabled instances into a bounded value snapshot "
		 "for the renderer."},
		{"scene.VolumeFieldSample",
		 "The density factor a field-sourced `FogVolume` last sampled, written each tick by "
		 "`weather.volumes` and multiplied in by `ResolveVolumes`. Derived on both sides, so never saved "
		 "or replicated.",
		 true},
		{"scene.VolumeSource",
		 "On a `FogVolume`: the `WeatherCompute` whose sample at the volume's centre scales its density "
		 "each tick, the channel read (fog, humidity, condensate, rain or debris) and a scale. A "
		 "`WeatherVortex` shapes the medium point by point instead."},
		{"scene.WorldBounds",
		 "Resource: how far the world reaches from the origin on each axis. Camera framing, the bounce "
		 "loop and wire quantisation all read it.",
		 true},
		{"scene.WeatherCompute",
		 "Authored world-unit weather controls on a WeatherCompute cloud provider: versioned seed, "
		 "thermodynamics, wind, progression, sparse quality and optional consumer responses."},
		{"scene.WeatherVortex",
		 "An analytic tornado, as a child of a `WeatherCompute`: core and influence radius, height, peak "
		 "speeds, pressure drop, moisture, debris, and where its foot stands and moves on the layer's "
		 "clock. Its wind, pressure and cloud are computed from these wherever they are read."},
		{"scene.WeatherAcceptedDefinition",
		 "Canonical accepted weather controls for unfinished ticks; pending desired edits remain on the "
		 "authored provider.",
		 true},
		{"scene.WeatherClock",
		 "Accepted per-provider weather epoch, integer tick, phase and cumulative wind anchor, "
		 "independent of local world elapsed time.",
		 true},
		{"scene.WeatherClockEstimate",
		 "Local-only receipt and RTT estimate for weather display time; saved state resets it and "
		 "canonical weather clocks remain authoritative.",
		 true},
		{"scene.WeatherClockPublication",
		 "Local reliable weather-clock publication generation and heartbeat schedule; pending state "
		 "covers periodic updates and pause/resume anchors.",
		 true},
		{"scene.WeatherWorldPause", "Local world suspension control shared by weather-clock updates.", true},
		{"scene.WeatherClockInbox",
		 "Bounded local final-anchor inbox retained until replicated weather providers arrive.",
		 true},
		{"scene.OutsideWorld",
		 "Tag on an instance that is not `Workspace` or below it. Derived by `SyncWorldMembership` on "
		 "each host; never authored, saved or replicated.",
		 true},
		{"scene.InsideWorld",
		 "Tag on an instance that is `Workspace` or below it. Derived by `SyncWorldMembership` on each "
		 "host; never authored, saved or replicated.",
		 true},
		{"scene.HostDerived",
		 "Tag on a part every host makes for itself from a replicated recipe, such as a chunk of "
		 "generated ground or a plant's trunk. An authority's physics takes it in although it is local.",
		 true},
		{"scene.Unpresented",
		 "Tag on an instance that is neither in `Workspace` nor a `ViewportFrame` or inside one: never "
		 "shown, so nothing animates or skins it. Derived by `SyncWorldMembership` on each host; never "
		 "authored, saved or replicated.",
		 true},
		{"scene.PhysicsRoot",
		 "Tag on the root of an isolated physics scene: `Workspace`, and a `ViewportFrame` while its "
		 "`PhysicsEnabled` is true. Derived by `SyncWorldMembership` on each host; never authored, saved "
		 "or "
		 "replicated.",
		 true},
		{"scene.PhysicsRootMember",
		 "The physics-enabled `ViewportFrame` an instance below it simulates in. Workspace's bodies "
		 "never "
		 "carry it. Derived by `SyncWorldMembership` on each host; never authored, saved or replicated.",
		 true},
		{"scene.WorldMembershipMemo",
		 "Resource: what `SyncWorldMembership` last compared the tree against. Saves nothing and loads "
		 "empty, so the first sync after a load walks the tree.",
		 true},
		{"scene.SplitCollisionCell",
		 "One cell of a split mesh collider: the owning part, the `EditableMesh` it names, and the "
		 "revision and the fit it was cut at. Cells bake on their own, only when a body is near.",
		 true},
		{"scene.SurfaceWetness",
		 "Asks the renderer for a UV-space water state over its parent part (film, soak, drops, dry "
		 "clock), stepped from rain, splashes and wipes with the part's Porosity, Absorb, Bead, DryTime "
		 "and SoakTime, and says how its fluid looks fresh and aged; the Wet and RainDrops layers draw it, "
		 "and Wet by itself on a part where nothing does."},
		{"scene.RainSettings",
		 "Resource: the side of the camera-centred box the renderer's rain exposure map covers "
		 "(Workspace.RainExposureExtent).",
		 true},
		{"scene.GlobalWind",
		 "Resource: the wind an author sets for the plants and water ripples of the whole world, and whether "
		 "the weather blows without one (Workspace.GlobalWind and Workspace.WindFromWeather).",
		 true},
		{"scene.SurfaceWetnessStrokes",
		 "This machine's ring of recent Splash and Wipe calls on a SurfaceWetness, applied once each by "
		 "serial; never saved or sent.",
		 true},
		{"scene.SurfaceWetnessDrops",
		 "The drop list a script last gave a SurfaceWetness with SetDrops, drawn as the RainDrops layer "
		 "draws its own; never saved or sent.",
		 true},
		{"scene.SurfaceWetnessReading",
		 "The SurfaceWetness state as the renderer last read it back: means and a coarse grid for "
		 "GetWetness; never saved or sent.",
		 true},
		{"scene.WaterBody",
		 "A body of water: its shape, size, level, current, density and how hard it pushes. "
		 "`engine::water` floats bodies in it and the renderer draws it."},
		{"scene.WaterWaves",
		 "The waves on a WaterBody: calm, an authored swell or a sea raised by the weather's wind. "
		 "Physics and the picture sum the same waves."},
		{"scene.WaterBalance",
		 "What fills and empties a WaterBody: catchment, inflow, evaporation and the levels it stays "
		 "between."},
		{"scene.WaterLedger",
		 "The authority's running account of one WaterBody: rain and inflow not yet worth a change of "
		 "level. Saved, never sent."},
		{"scene.WaterAppearance",
		 "How a WaterBody looks: colour, absorption, foam, spray, refraction, caustics, the wet band on its "
		 "shore, and how ground its waves left shines and dries."},
		{"scene.WaterCaustics",
		 "The pattern of the light a WaterBody focuses on its bed: a picture of its own, or lines under its "
		 "waves, in place of the engine's net."},
		{"scene.WaterPoint", "One point a river runs through: width, depth and speed there."},
		{"scene.Buoyancy",
		 "Under a part, how that part answers water: its displaced volume, its drag, or nothing at all."},
		{"scene.WaterCells",
		 "How a Simulated WaterBody is stepped as shallow water: its cells, its ground, its edges and "
		 "what soaks away."},
		{"scene.WaterSource", "A spring or a drain: cubic metres a second into the water it stands in."},
		{"scene.WaterTile",
		 "Sixteen by sixteen cells of a Simulated WaterBody's depth, or of the ground of an Ocean with "
		 "ShoreWaves, made and sent by the authority."},
		{"scene.WaterShore",
		 "On an Ocean with ShoreWaves whose ground was found: a number of all its heights, by which a "
		 "replica knows it has every tile."},
		{"scene.ScreenSpaceReflectionSettings",
		 "`Lighting.ScreenSpaceReflections`: whether screen-space reflections trace off, at half or at "
		 "full resolution; a service without one traces none."},
		{"scene.BouncedLightSettings",
		 "`Lighting.BouncedLight`: whether light off the surfaces in the picture is traced off, at half or "
		 "at "
		 "full resolution; a service without one traces none."},
		{"scene.LocalBouncedLight",
		 "Resource: the `Lighting.BouncedLight` the scripts of a joined machine set for that machine alone, "
		 "kept until the server changes its own. Never saved or replicated.",
		 true},
		{"scene.LightProbes",
		 "On a `LightProbeVolume`: the box its probes stand in, how far apart, and the picture their baked "
		 "light is in."},
		{"scene.ReflectionProbe",
		 "On a `ReflectionProbe`: the box whose shining things it is for, where it looks from, and the "
		 "picture of what is round it."},
		{"scene.RenderingProfileSettings",
		 "`Lighting.RenderingProfile`: the frame a host draws this world with, by name; a service "
		 "without one leaves the world its own setting. Presentation only."},
		{"scene.LocalRenderingProfile",
		 "Resource: the frame a script on a joined machine picked for that machine alone, before the one the "
		 "server sends. Never saved or replicated.",
		 true},
		{"scene.RenderingFallbackSettings",
		 "`Lighting.RenderingFallback`: the frame that draws this world, by name, when its player turned ray "
		 "tracing off or the device cannot trace; a service without one leaves it to the engine. "
		 "Presentation only."},
		{"scene.PlayerGraphics",
		 "Resource: the ray tracing and the quality level the person at this machine chose, which go before "
		 "what the game asks for. Only the host writes it. Never saved or replicated, and no script reads it.",
		 true},
		{"scene.UpscaleOptions",
		 "On `Lighting`: the upscaler a game asks for, the part of each side that is drawn, the lines it is "
		 "built up to and the sharpening; a service without one leaves the frame as its author made it."},
		{"scene.LocalUpscaleOptions",
		 "Resource: the upscaling the scripts of a joined machine set for that machine alone, before the one "
		 "the server sends. Never saved or replicated.",
		 true},
		{"scene.SunShadowSettings",
		 "On `Lighting`: how far the picture is searched towards the sun for small shade, how much of the "
		 "sun hollows lose, how far off plants cast, and how far from the eye the edges are fine; a service "
		 "without one has the defaults."},
		{"scene.SunTintSettings",
		 "On `Lighting`: the colour the sun's light is multiplied by; a service without one is white."},
		{"scene.LocalLighting",
		 "Resource: the ambient light, brightness, hour and latitude the scripts of a joined machine set for "
		 "that machine alone, each kept until the server changes the same field. Never saved or replicated.",
		 true},
	};

	void RegisterSceneComponents() {
		ecs::Components::Document(SCENE_COMPONENT_DOCS);

		// Order is deliberate and not alphabetical: it is the order the plan
		// lists them in, and it decides component ids, which decide the order
		// archetypes iterate their columns in. Reordering these lines changes
		// the order rows are visited across the whole engine, so a
		// floating-point sum over them can come out differently. Add at the
		// end.
		// **The two that carry a wire form are the two that dominate a delta**,
		// and this is the only place either half of the engine says so - a
		// server and a client cannot disagree about how a `Transform` crosses
		// without disagreeing about what a `Transform` is. The file
		// serialisation is untouched and stays lossless; `Wire.hpp` says what
		// the compact one costs and `ecs/TypeDescriptor.hpp` says why it is a
		// second pair rather than a replacement.
		//
		// `PreviousTransform` deliberately has none. It is a render-side
		// history nothing replicates, and giving it one would be declaring a
		// wire form for something that never reaches a wire.
		// **The tree, and it is registered here for want of an earlier place
		// that every host already calls.** `ecs::Hierarchy` is the ECS's own
		// type and had only the automatic name `Components::Of<T>` mints from
		// the compiler's spelling - which is unusable on a wire, because the two
		// processes have to agree on it and nothing makes them.
		//
		// It has to happen before anything creates an instance:
		// `Components::Of<T>` caches its answer per type per process, and
		// `Adopt` aborts on an explicit registration that arrives after an
		// automatic one under a different name. This function is the earliest
		// call every program makes, which is why it is here rather than beside
		// the type.
		//
		// **The default POD wire form, and that is safe because a `Hierarchy` is
		// five entity handles and nothing else.** A replica adopts the
		// authority's indices - `Store::SetAdoptOnly` exists to guarantee it -
		// so the handles mean the same thing on both ends without remapping.
		//
		// A child whose parent has not arrived yet holds a handle to a row that
		// does not exist. `Instances.cpp` resolves every link through
		// `MutableNodeOf`, which returns null for a missing row, so the walk
		// stops early and resumes when the next delta fills the gap. Transient,
		// and stated because the alternative reading is a corrupted tree.
		// `ecs.Hierarchy` used to be registered here, and it was the wrong
		// place: an `ecs::` type named by `scene` is a name that depends on this
		// function having run first, and nothing made it. `ecs` names all three
		// instance components itself now - see `RegisterInstanceComponents`.

		// Added at the end of this list rather than beside `ServiceComponent`,
		// per the ordering note above: a component id decides column order, and
		// inserting one in the middle reorders iteration across the engine.
		// **`Sun` is a resource nothing registered, and it registered itself on
		// first read.** A world's directional light is a per-world resource, so
		// the first `store.Resource<Sun>()` minted an id under the compiler's
		// spelling of the type - the same failure `engine::render::DrawList` had at v0.7
		// and `physics::PoppercamState` had until v0.19. It reaches a `.agame`,
		// which is rule 4: a name that crosses a file is a string somebody
		// chose.
		//
		// Found by sealing the table and running all forty-three example scenes;
		// it was the only one left after the other four were named.
		ecs::Components::Register<Sun>("scene.Sun");

		ecs::Components::Register<Transform>("scene.Transform", TransformWire());
		ecs::Components::Register<PreviousTransform>("scene.PreviousTransform");
		ecs::Components::Register<Bounds>("scene.Bounds");
		ecs::Components::Register<Motion>("scene.Motion", MotionWire());
		ecs::Components::Register<RigidBody>("scene.RigidBody");

		// A tag, so it costs a column of nothing and crosses as presence. The
		// authority decides whether a part is simulated, so it crosses like
		// every other `scene.` row.
		//
		// **The name changed with the polarity at v0.18**, and a snapshot or an
		// `.agame` written before that reads wrong rather than failing: the rows
		// that carried `scene.Anchored` are exactly the ones that should now
		// carry nothing, and the name is simply absent from this table. Nothing
		// migrates it, because the format is pre-release and `docs/RELEASING.md`
		// says what that means.
		ecs::Components::Register<Simulated>("scene.Simulated");
		ecs::Components::Register<Collider>("scene.Collider", WriteColliders, ReadColliders);
		ecs::Components::Register<Surface>("scene.Surface", WriteSurfaces, ReadSurfaces);

		// **After `Surface`, because it overrides what `Surface` resolves to**,
		// and at the end of the physics group rather than in the middle of it:
		// the order here decides component ids and therefore the order columns
		// are visited, so new entries go after the ones that were already there.
		ecs::Components::Register<PhysicsProperties>("scene.PhysicsProperties");
		ecs::Components::Register<Visual>("scene.Visual", WriteVisuals, ReadVisuals);

		// **A hand-written pair, because it holds a name.** The lesson
		// `WriteVisuals` records above applies here from the first line: a
		// field added to a type with a hand-written pair crosses only if
		// somebody remembers, and nothing in the build checks. Three fields
		// today, and all three are written.
		ecs::Components::Register<SurfaceAppearance>(
			"scene.SurfaceAppearance", WriteSurfaceAppearances, ReadSurfaceAppearances
		);

		// **The default POD form, and that is right here.** A `Tags` is one
		// integer and no name - the *names* are in the `TagTable` resource,
		// which is serialised beside it, so the mask and the meanings of its
		// bits travel together or not at all.
		ecs::Components::Register<Tags>("scene.Tags");

		// **A dense column for the same reason `SurfaceAppearance` and `Tags`
		// are, and a hand-written pair for `RenderedSignature`'s.** See
		// `LocalTransparency`'s own header for why the value must not survive
		// a save, and `replication::LocalToTheClient` for why it must not
		// cross the wire despite the `scene.` name every replicated component
		// carries.
		ecs::Components::Register<LocalTransparency>(
			"scene.LocalTransparency", WriteLocalTransparencies, ReadLocalTransparencies
		);
		ecs::Components::Register<LocalReveal>("scene.LocalReveal", WriteLocalReveals, ReadLocalReveals);
		ecs::Components::Register<SurfaceCamera>("scene.SurfaceCamera");
		ecs::Components::Register<RenderCamera>("scene.RenderCamera");

		// **A written pair rather than the generated one**, because the type
		// holds a `std::string` and is therefore not trivially copyable -
		// `DescribeType` offers raw serialisation only for a type that is.
		ecs::Components::Register<TextContent>("scene.TextContent", WriteTexts, ReadTexts);
		ecs::Components::Register<Camera>("scene.Camera", WriteCameras, ReadCameras, sizeof(Camera));
		ecs::Components::Register<CameraSubject>("scene.CameraSubject");

		// A name again, so a hand-written pair again. See `WriteSounds`.
		ecs::Components::Register<Sound>("scene.Sound", WriteSounds, ReadSounds);

		// **Both generated, because neither holds a `core::Name`.** The rule this
		// file opens with is about names and only about names: a name's id is a
		// counter this process assigned, so it is written as text. An
		// `Attachment` is two `CFrame`s and a `Light` is a colour, four floats and
		// three bytes of enum and flags - all of which mean the same thing in
		// every process, so the object representation is the format and the
		// generated pair is correct.
		//
		// **The derived half of an `Attachment` is saved too**, and that is worth a
		// sentence rather than a shrug: `WorldFrame` is a cache with one writer,
		// and writing a cache into a snapshot is normally the thing rule 2
		// refuses. It goes in because the alternative is a restored world whose
		// beams draw at the origin for one frame - `ResolveAttachments` runs in
		// `PreRender`, so a load that cleared it would present before it was
		// filled. One frame of a beam in the wrong place is more visible than
		// thirty-two bytes an entity. A delta leaves it out (`AttachmentWire`): it
		// moves with every part, and each machine works it out from its own.
		// **Generated, because a `Pivot` is one `CFrame`** - no name, so the
		// object representation is the format. Registered beside `Attachment`
		// for the same reason it is: both are placements relative to something
		// else.
		ecs::Components::Register<Pivot>("scene.Pivot");

		ecs::Components::Register<Attachment>("scene.Attachment", AttachmentWire());
		ecs::Components::Register<Light>("scene.Light");

		// **Generated, because a `Humanoid` is nine floats and four flags.** No
		// name, so the object representation is the format and there is nothing
		// to hand-write - which is the desirable case and the one most components
		// here are in.
		ecs::Components::Register<Humanoid>("scene.Humanoid");

		// The service fixtures, added at the end because that is the rule this
		// list opens with: registration order decides component ids, ids decide
		// the order archetypes iterate their columns, and inserting one of
		// these above `Transform` would change the order every row in the
		// engine is visited in. Neither carries a wire form - a service is
		// authored content that a snapshot moves, not per-tick state a delta
		// does.
		//
		// `scene.Transient` is a tag, so it costs a column of nothing and a
		// snapshot carries it as the entity's name in the component's row list.
		ecs::Components::Register<TransientComponent>("scene.Transient");
		ecs::Components::Register<ServiceComponent>("scene.Service");
		ecs::Components::Register<LightingServiceComponent>("scene.LightingService");

		// **Who this host is looking through, and only a client has one.** A
		// resource, so it is carried by a snapshot and covered by the affinity
		// check like everything else a world holds - and named explicitly
		// because an automatic name minted from the compiler's spelling is
		// unusable the moment a world crosses a process.
		ecs::Components::Register<LocalPlayer>("scene.LocalPlayer");

		// **What a `Material` instance holds, added at the end** for the reason
		// this list opens with: registration order decides component ids, and ids
		// decide the order archetypes iterate their columns. A hand-written pair
		// because it is a name.
		ecs::Components::Register<MaterialRef>("scene.MaterialRef", WriteMaterialRefs, ReadMaterialRefs);

		// **What a `ShaderScript` instance holds**, registered beside the
		// material that names one and at the end for the same reason. A written
		// pair because it holds a `std::string`, not because it holds a name.
		ecs::Components::Register<ShaderSource>("scene.ShaderSource", WriteShaderSources, ReadShaderSources);

		// **What an `EditableMesh` instance holds, beside the shader source
		// for the same registration-order reason.** A written pair because it
		// holds five `std::vector`s, not because it holds a name.
		ecs::Components::Register<EditableMesh>(
			"scene.EditableMesh", WriteEditableMeshes, ReadEditableMeshes, 0, EditableMeshContentRevision
		);
		ecs::Components::Register<EditableMeshFit>(
			"scene.EditableMeshFit", WriteEditableMeshFits, ReadEditableMeshFits
		);

		// **What an `EditableImage` instance holds, beside its mesh
		// counterpart for the identical reason.** A written pair because it
		// holds a `std::vector<uint8_t>` of raw pixels.
		ecs::Components::Register<EditableImage>(
			"scene.EditableImage",
			WriteEditableImages,
			ReadEditableImages,
			MAXIMUM_EDITABLE_IMAGE_PIXELS * 4 + 128,
			EditableImageContentRevision
		);
		ecs::Components::Register<ImageGraph>(
			"scene.ImageGraph",
			detail::WriteImageGraphs,
			detail::ReadImageGraphs,
			0,
			detail::ImageGraphContentRevision
		);

		// The render gate, at the end for the reason this list opens with.
		//
		// **No wire form, and it is not an oversight.** This is a conclusion
		// drawn from the tree, and a conclusion is the thing least worth
		// sending: an authority replicates what is in its own scene, so a
		// replica's draw list is already filtered by what arrived. Putting this
		// on the wire would give a replica a second opinion about visibility
		// that could disagree with the first. `client::CollectReplicated`
		// carries the same argument from the receiving end.
		ecs::Components::Register<Rendered>("scene.Rendered");
		ecs::Components::Register<OutsideWorld>("scene.OutsideWorld");
		ecs::Components::Register<InsideWorld>("scene.InsideWorld");
		ecs::Components::Register<Unpresented>("scene.Unpresented");
		ecs::Components::Register<PhysicsRoot>("scene.PhysicsRoot");
		ecs::Components::Register<PhysicsRootMember>("scene.PhysicsRootMember");
		// Cut from the owner's mesh on every host; see `SyncSplitCollision`.
		ecs::Components::Register<SplitCollisionCell>("scene.SplitCollisionCell");

		// The resources. A resource is keyed by a component id too, so one that
		// is never registered here would be minted by the first
		// `Store::SetResource` - under the compiler's spelling of the type, and
		// aborting outright once the table is sealed.
		ecs::Components::Register<SurfaceTable>("scene.SurfaceTable", WriteSurfaceTables, ReadSurfaceTables);
		ecs::Components::Register<TagTable>(
			"scene.TagTable", WriteTagNames<TagTable>, ReadTagNames<TagTable>
		);
		ecs::Components::Register<LocalTagNames>(
			"scene.LocalTagNames", WriteTagNames<LocalTagNames>, ReadTagNames<LocalTagNames>
		);

		// **The baked collision shapes, and they do not cross.** A hull is
		// derived from content the receiving side already has, so putting it on
		// the wire is sending a conclusion instead of its input - and the
		// conclusion is the half an attacker gets to choose. A shape with a
		// bound that does not match its points is a collider that stops things
		// it is not touching. `PhysicsWorld` makes the same decision for its
		// grids.
		//
		// **A writer that writes nothing rather than no writer at all**, which
		// is `engine::render::DrawList`'s arrangement and is here for its reason:
		// `Store::Save` refuses a resource with no serialisation rather than
		// writing bytes that cannot be read back, so a world holding this could
		// not be snapshotted - and the studio snapshots a universe every time
		// Play is pressed. Nothing crosses either way, so the wire argument
		// above is untouched.
		//
		// **The reader clears**, because what comes back has to be rebuilt
		// rather than inherited: a restored world is handed its shapes again by
		// whichever host restored it - `Editor::PrepareWorldIn`,
		// `Server::InstallCollisionShapes` - out of the content that host has.
		// Keeping a stale table would be keeping the one copy nothing owns.
		//
		// It is registered rather than left to be minted by the first
		// `SetResource`, for the reason this block opens with: an unregistered
		// resource takes the compiler's spelling of its type and aborts once the
		// table is sealed.
		ecs::Components::Register<CollisionShapes>(
			"scene.CollisionShapes",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *tables = static_cast<CollisionShapes *>(destination);
				for (size_t index = 0; index < count; index++)
					tables[index] = CollisionShapes{};
			}
		);
		// **The bake ledger beside the table it fills.** Which revision of each
		// `EditableMesh` has a shape baked for it is derived from the meshes
		// themselves, so it is registered with the same pair `CollisionShapes`
		// gets: a writer that writes nothing and a reader that clears. A world
		// restored from a snapshot arrives with an empty shape table and must
		// arrive with an empty ledger too, or the first refresh would compare
		// revisions against shapes that are not there and skip every one of
		// them. See `RefreshEditableMeshCollision`.
		ecs::Components::Register<EditableMeshCollision>(
			"scene.EditableMeshCollision",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *ledgers = static_cast<EditableMeshCollision *>(destination);
				for (size_t index = 0; index < count; index++) {
					ledgers[index].Rows.clear();
				}
			}
		);

		ecs::Components::Register<ActiveCamera>("scene.ActiveCamera");
		ecs::Components::Register<ViewEye>(
			"scene.ViewEye",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *views = static_cast<ViewEye *>(destination);
				for (size_t index = 0; index < count; ++index)
					views[index] = {};
			}
		);
		ecs::Components::Register<OriginOnlookers>(
			"scene.OriginOnlookers",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *onlookers = static_cast<OriginOnlookers *>(destination);
				for (size_t index = 0; index < count; ++index)
					onlookers[index] = {};
			}
		);
		ecs::Components::Register<ViewportPoints>(
			"scene.ViewportPoints",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *points = static_cast<ViewportPoints *>(destination);
				for (size_t index = 0; index < count; ++index)
					points[index] = {};
			}
		);
		ecs::Components::Register<PresentedView>(
			"scene.PresentedView",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *views = static_cast<PresentedView *>(destination);
				for (size_t index = 0; index < count; ++index)
					views[index] = {};
			}
		);
		ecs::Components::Register<CameraCharacterHold>("scene.CameraCharacterHold");
		ecs::Components::Register<CarriedCamera>("scene.CarriedCamera", nullptr, nullptr);
		ecs::Components::Register<CameraBodyPose>(
			"scene.CameraBodyPose",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *poses = static_cast<CameraBodyPose *>(destination);
				for (size_t index = 0; index < count; ++index)
					poses[index] = {};
			}
		);

		// **`InputState` crosses**, which is worth a sentence because it looks
		// like it should not. Input is per-frame state and writing it into a save
		// file sounds like storing an answer that is recomputed - and it is,
		// except that a *recording* is the case that matters: `just replay-check`
		// replays a world from a snapshot and its input stream, and a snapshot
		// whose input state was cleared would replay a character that never moved.
		ecs::Components::Register<InputState>("scene.InputState");
		ecs::Components::Register<ControllerState>("scene.ControllerState");
		ecs::Components::Register<TouchState>("scene.TouchState");

		// **`AudioState` crosses for a different reason from `InputState`.** It
		// is authored state - a master gain and where the ear
		// is - rather than a per-frame report, so a world reopened from a file is
		// as loud as it was left. The plain object representation is enough: an
		// `ecs::Entity` is an index and a generation, which is exactly what
		// `LocalPlayer` writes, and a snapshot that carries the row carries the
		// instance it names.
		ecs::Components::Register<AudioState>("scene.AudioState");
		ecs::Components::Register<WorldBounds>("scene.WorldBounds");
		ecs::Components::Register<MeshCatalogue>(
			"scene.MeshCatalogue", WriteMeshCatalogues, ReadMeshCatalogues
		);
		ecs::Components::Register<TextureCatalogue>(
			"scene.TextureCatalogue", WriteTextureCatalogues, ReadTextureCatalogues
		);
		ecs::Components::Register<MaterialCatalogue>(
			"scene.MaterialCatalogue", WriteMaterialCatalogues, ReadMaterialCatalogues
		);
		ecs::Components::Register<PublishedCatalogue>(
			"scene.PublishedCatalogue", WritePublishedCatalogues, ReadPublishedCatalogues
		);

		// What `SyncRendered` compares this frame's tree against, at the end of
		// the list for the reason it opens with. A resource, because a stamp
		// per world cannot be a static: two worlds exist and a world is ticked
		// by whichever worker claimed it.
		//
		// Registered rather than left to be minted from the compiler's
		// spelling, which is the failure `engine::render::DrawList` was found in - and
		// with a writer that stores nothing, which is the other half. See the
		// pair above.
		ecs::Components::Register<RenderedSignature>(
			"scene.RenderedSignature", WriteRenderedSignatures, ReadRenderedSignatures
		);
		ecs::Components::Register<WorldMembershipMemo>(
			"scene.WorldMembershipMemo", WriteWorldMembershipMemos, ReadWorldMembershipMemos
		);

		// **One per world, for the identical reason - and authored rather
		// than derived, so it is saved rather than reset.** A game that
		// picked a look for its screen expects a reopened place to still
		// have it.
		ecs::Components::Register<RenderPass>("scene.RenderPass", WriteRenderPasses, ReadRenderPasses);
		ecs::Components::Register<MaterialLayer>(
			"scene.MaterialLayer", WriteMaterialLayers, ReadMaterialLayers
		);
		ecs::Components::Register<LayeredShaders>(
			"scene.LayeredShaders", WriteLayeredShaders, ReadLayeredShaders
		);
		ecs::Components::Register<CompiledGraphs>(
			"scene.CompiledGraphs", WriteCompiledGraphs, ReadCompiledGraphs
		);
		ecs::Components::Register<ShaderDiagnostics>(
			"scene.ShaderDiagnostics", WriteShaderDiagnostics, ReadShaderDiagnostics
		);
		ecs::Components::Register<PostProcessing>(
			"scene.PostProcessing", WritePostProcessing, ReadPostProcessing
		);

		// **At the end, which is where a new component goes**, per the ordering
		// note above: an id decides column order and inserting one beside
		// `RigidBody` - where it belongs by subject - would reorder iteration
		// across the engine to no purpose.
		//
		// The generated form, for the reason `ecs.Hierarchy` uses it: the field
		// is an `Entity`, which is a directory index a snapshot restores exactly.
		ecs::Components::Register<NetworkOwner>("scene.NetworkOwner");

		// Appended, like every addition here: a component id is registration
		// order and it decides column order in a snapshot.
		ecs::Components::Register<AwakeWorld>("scene.AwakeWorld", WriteAwakeWorlds, ReadAwakeWorlds);

		// **Derived data, so it does not.** A surface camera's frustum is fitted
		// to its pane *as seen from the local eye*, so the authority's answer is
		// wrong for every client watching - `client/Replicated.hpp` gives that
		// argument for the placement and this is the same fact one step on.
		// `LocalToTheClient` keeps it off the wire and `AimSurfaceCameras`
		// recomputes it on both ends.
		ecs::Components::Register<SurfaceLens>("scene.SurfaceLens");

		// **The three rows a character is held together by**, appended for the
		// ordering reason this list keeps repeating. All three are the generated
		// form: an `Entity` is a directory index a snapshot and a replica both
		// restore exactly, and a `CFrame` is its own object representation -
		// `scene.Pivot` is already registered on that argument.
		//
		// **All three cross the wire, and `CharacterLimb` is the one worth
		// stating.** A client poses its own limbs from the root it interpolated,
		// so the *offsets* have to arrive - and this row is what carries them.
		//
		// **It is also the tag that stops the limb transforms following them.**
		// Those were sent every tick and overwritten by `PoseCharacters` on the
		// frame they landed, which is what `D00115` filed: `replication` filtered
		// by component and a limb needed filtering by row. It does now -
		// `replication::DefaultReplicatedComponents` names this component as the
		// suppressor for `scene.Transform`, so an entity carrying one stops
		// paying for a frame the receiver computes. Nothing new had to be
		// declared, because an entity with a limb row already *means* an entity
		// whose transform is derived.
		ecs::Components::Register<Character>("scene.Character");
		ecs::Components::Register<CharacterLimb>("scene.CharacterLimb");
		ecs::Components::Register<PlayerCharacters>("scene.PlayerCharacters");

		// **It crosses, and it exists in order to cross.** A body goes through a
		// portal on the authority and the eye that follows it belongs to a
		// client, so this is the one fact about a crossing that has to reach the
		// other machine - see `scene::PortalTransit`. Appended for the ordering
		// reason this list keeps repeating, and the generated form: two scalars
		// with no name and no handle in them.
		ecs::Components::Register<PortalTransit>("scene.PortalTransit");

		// **No wire form, for `PreviousTransform`'s reason**: it is a record of
		// what a *viewer* has drawn, so a replica must keep its own and never be
		// handed the authority's. Giving it one would make every client agree
		// that a crossing had already been shown, which is precisely the state
		// in which nothing snaps.
		ecs::Components::Register<PortalTransitSeen>("scene.PortalTransitSeen");

		// A logical body is named by a stable, fixed-width key. The explicit codec
		// keeps host byte order out of snapshots and transfer baselines.
		ecs::Components::Register<BodyIdentity>(
			"scene.BodyIdentity", WriteBodyIdentities, ReadBodyIdentities
		);
		ecs::Components::Register<BodyIdentityAuthority>("scene.BodyIdentityAuthority");
		// Fixed-width for the same reason as BodyIdentity: it crosses portals.
		ecs::Components::Register<ObservationTrace>(
			"scene.ObservationTrace",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				const auto *traces = static_cast<const ObservationTrace *>(source);
				for (size_t index = 0; index < count; ++index)
					writer.WriteUInt64(traces[index].Id);
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *traces = static_cast<ObservationTrace *>(destination);
				for (size_t index = 0; index < count; ++index)
					traces[index].Id = reader.ReadUInt64();
			}
		);

		// **The three the player pipeline added, appended for this list's
		// standing reason.** Component ids are a dense counter and an archetype
		// is a sorted list of them, so inserting one anywhere but the end
		// changes the order every row in the engine is visited in.
		//
		// **`PlayersServiceComponent` and `PlayerIdentity` cross and
		// `PlayerRespawn` does not need to.** A client reads `Player.UserId` and
		// `DisplayName` off its own store, and `Players.MaxPlayers` is what a
		// game's own interface shows - where a respawn deadline is the
		// authority's bookkeeping and is recomputed there. All three are
		// registered because a component a snapshot meets and nothing registered
		// aborts the process; what differs is only what a game does with them.
		ecs::Components::Register<PlayersServiceComponent>("scene.PlayersService");
		ecs::Components::Register<PlayerIdentity>(
			"scene.PlayerIdentity", WritePlayerIdentities, ReadPlayerIdentities
		);
		ecs::Components::Register<PlayerRespawn>("scene.PlayerRespawn");
		ecs::Components::Register<CharacterChanges>(
			"scene.CharacterChanges", WriteCharacterChanges, ReadCharacterChanges
		);

		// **Registered rather than left to be minted, unlike `Sun` beside it.**
		// `workspace.SurfaceBounces` is a declared property,
		// so the class table names this resource's component id while the tree
		// is being registered - and a type that reaches `Components::Of` before
		// an explicit name arrives keeps the compiler's spelling and aborts when
		// the real one turns up. Appended, for this list's standing reason.
		ecs::Components::Register<SurfaceBounces>(
			"scene.SurfaceBounces", WriteSurfaceBounces, ReadSurfaceBounces
		);

		// `workspace.MaxSurfaces`, beside the depth and for the same reason: a
		// declared property has to resolve a component id, and a resource is
		// keyed by one like anything else.
		ecs::Components::Register<SurfaceLimit>("scene.SurfaceLimit", WriteSurfaceLimits, ReadSurfaceLimits);

		// **The three the team pipeline added, appended for this list's
		// standing reason**: a component id is registration order, an archetype
		// is a sorted list of ids, and inserting one anywhere but the end
		// reorders how every row in the engine is visited.
		//
		// All three are the generated form. A `Team` is three floats, a
		// `SpawnLocation` is three floats and two flags, and a `PlayerTeam` is
		// an `Entity` - a directory index a snapshot and a replica both restore
		// exactly, which is the argument `scene.PlayerCharacters` already makes.
		// No `core::Name` anywhere in them, so there is nothing to hand-write.
		//
		// **`scene.SpawnLocation` has to cross, and that is not obvious.** A
		// spawn pad is authored geometry, so the *part* would replicate anyway;
		// what this row carries is which side may use it, and a client that ran
		// `FindSpawn` - the studio does, through `PlayLink` - would put
		// everybody on the first neutral pad without it.
		ecs::Components::Register<Team>("scene.Team");
		ecs::Components::Register<PlayerTeam>("scene.PlayerTeam");
		ecs::Components::Register<SpawnLocation>("scene.SpawnLocation");

		// **What a `Tool` instance is, appended for this list's standing
		// reason**: a component id is registration order, an archetype is a
		// sorted list of ids, and inserting one anywhere but the end reorders how
		// every row in the engine is visited.
		//
		// A written pair, so a row saved as a bare grip still reads.
		//
		// **It crosses, and what it decides is where a handle is drawn.** A
		// stowed tool reaches only its owner because it is under a `Player` and
		// `scene::PlayerOwning` says so; an equipped one is under a character in
		// `Workspace` and reaches everybody, and the `Grip` is what every one of
		// those clients poses the handle by. Nothing about that needed a rule of
		// its own - see `scene/Tools.hpp`.
		ecs::Components::Register<Tool>(
			"scene.Tool", WriteTools, ReadTools, static_cast<uint32_t>(sizeof(uint32_t) + sizeof(Tool) - 2)
		);
		ecs::Components::Register<Accessory>("scene.Accessory");

		// Appended because component ids are registration order. This is authored
		// player state, so the generated scalar serializer is sufficient and the
		// default replication catalogue includes it with the other `scene.` rows.
		ecs::Components::Register<PlayerNetworkComponent>("scene.PlayerNetworkComponent");

		// --- the forward-declared storage --------------------------------------
		//
		// **Eight types nothing in the engine reads yet, registered here rather
		// than lazily**, and both halves of that sentence are decisions.
		//
		// *Registered*, because `Components::Seal()` is called by the client and
		// the server at start-up and a type that first reaches `Components::Of<T>`
		// after the seal aborts the process. A component declared and left to
		// register itself is a component that works in a unit test and takes down
		// every host the first time a game file carries one. That is the failure
		// `scene.Sun` and `physics.PoppercamState` were both
		// found in at v0.19.
		//
		// *Nothing reads them yet*, which is decision 16: a surface may ship
		// complete and frozen with its implementation deliberately unwired, and
		// the revisit condition is "never - it is a state, not a stage".
		// `docs/FUTURE_COMPONENTS.md` says what each of these gets wired to and in
		// what order.
		//
		// **Appended, like every addition here**, for the reason this list opens
		// with: a component id is registration order, an archetype is a sorted
		// list of ids, and inserting one anywhere but the end reorders how every
		// row in the engine is visited.

		// **A hand-written pair, because a `Skeleton` holds a name.** The rig's
		// name is what an animation clip is authored against, so it crosses a save
		// file and has to cross as text.
		ecs::Components::Register<Skeleton>("scene.Skeleton", WriteSkeletons, ReadSkeletons);

		// **The generated form, because a `Bone` is four `CFrame`s and two
		// indices.** No name and no handle, so the object representation is the
		// format - `scene.Attachment` is registered on the same argument, and a
		// bone is that argument with a chain on it.
		//
		// **It crosses, and `WorldFrame` crossing with it is deliberate.** The
		// resolved frame is derived on whichever machine draws, exactly as an
		// attachment's is, and it goes on the wire for the reason that one does:
		// `ResolveBones` runs in `PreRender`, so a client that cleared the field
		// on arrival would present a rig at the origin for one frame. A frame of a
		// character in the wrong place is more visible than the bytes.
		ecs::Components::Register<Bone>("scene.Bone");
		ecs::Components::Register<RigKeypoint>("scene.RigKeypoint", WriteRigKeypoints, ReadRigKeypoints);

		// **A hand-written pair, because a clip holds names and an entity reference.**
		ecs::Components::Register<AnimationClip>(
			"scene.AnimationClip", WriteAnimationClips, ReadAnimationClips
		);
		ecs::Components::Register<AnimationBuffer>(
			"scene.AnimationBuffer", WriteAnimationBuffers, ReadAnimationBuffers
		);

		// **Both generated, because neither holds a name.** An `Animator` is a
		// handle, a float and two flags; an `AnimationTrack` is a handle, five
		// floats, an enum and two flags. An `ecs::Entity` is a directory index a
		// snapshot and a replica both restore exactly, which is the argument
		// `scene.PlayerCharacters` already makes.
		//
		// **Both cross, and the play head crossing is the decision worth
		// stating.** `AnimationTrack::TimePosition` is advanced by whoever owns
		// the row, and `ecs::Store::SetProperty` already refuses a property write
		// in a replica - so the authority owns it exactly as it owns
		// `scene.Transform`, and a client predicting its own play head would be
		// predicting the same field rather than needing a second one. Nothing new
		// has to be stored for the v0.24 decision to go either way.
		ecs::Components::Register<Animator>("scene.Animator");
		ecs::Components::Register<AnimationTrack>(
			"scene.AnimationTrack", WriteAnimationTracks, ReadAnimationTracks
		);
		// Studio's preview pose. Registered here so its first install after the
		// table is sealed does not register it late; it is never written.
		ecs::Components::Register<AnimationPreview>("scene.AnimationPreview");
		RegisterUnsaved<ScriptedPoses>("scene.ScriptedPoses");
		RegisterUnsaved<LocalWeldOffsets>("scene.LocalWeldOffsets");

		// Both sources cross as authored content. The resolved level stays per-view
		// GPU state and is never serialized.
		ecs::Components::Register<LODAuto>("scene.LODAuto", WriteAutoMeshLods, ReadAutoMeshLods);
		ecs::Components::Register<LODCustom>("scene.LODCustom", WriteCustomMeshLods, ReadCustomMeshLods);
		ecs::Components::Register<RenderEffects>(
			"scene.RenderEffects", WriteRenderEffects, ReadRenderEffects
		);

		// **Its own codec, so a save from before the actuators and break loads
		// still opens.**
		//
		// **It crosses, and it has to.** A joint is authored scene content and the
		// solver runs on both ends: a client simulating its own replica with no
		// constraints would let a door swing free while the server held it shut.
		// The accumulated impulses a warm start needs are not here and must not
		// come to be - those are `physics::PhysicsWorld`'s, which does not cross
		// for `CollisionShapes`' reason.
		ecs::Components::Register<Constraint>("scene.Constraint", WriteConstraints, ReadConstraints);

		// **Both generated, and both cross.** An `Atmosphere` is two colours and
		// four floats and a `Clouds` is a colour, four floats and a flag; neither
		// holds a name or a handle.
		//
		// **Presentation state that crosses, which is not a contradiction.**
		// Decision 20 says a render graph may vary per platform and anything
		// reaching a simulation input may not - these reach no simulation input,
		// and what crosses is what the *author* wrote rather than what a machine
		// resolved. `scene.LightingService` and the authored effect children are
		// on this side of the line; what stays local is the resolved
		// half, and the resolved half is `scene::WorldLighting`, which is not a
		// component at all.
		ecs::Components::Register<Atmosphere>("scene.Atmosphere");
		ecs::Components::Register<Clouds>("scene.Clouds");
		ecs::Components::Register<Volume>("scene.Volume", WriteVolumes, ReadVolumes);
		ecs::Components::Register<VolumeSource>("scene.VolumeSource", WriteVolumeSource, ReadVolumeSource);
		// Derived every tick on both sides, so neither saved nor replicated.
		ecs::Components::Register<VolumeFieldSample>("scene.VolumeFieldSample", nullptr, nullptr);
		ecs::Components::Register<PhysicalParticleField>("scene.PhysicalParticleField");
		ecs::Components::Register<PhysicalParticleSource>(
			"scene.PhysicalParticleSource", WritePhysicalParticleSource, ReadPhysicalParticleSource
		);
		// Live particles and their collisions are stepped on each machine from
		// the seed and the clock, so neither is saved or replicated.
		ecs::Components::Register<PhysicalParticleWorld>("scene.PhysicalParticleWorld", nullptr, nullptr);
		ecs::Components::Register<ParticleCollisionLog>("scene.ParticleCollisionLog", nullptr, nullptr);

		// **A durable component with a hand-written codec because it holds the
		// generator's stable name.**
		//
		// **The recipe crosses and the ground it makes never can.** A chunked
		// world is gigabytes; both ends run the same graph over the same seed and
		// get the same ground, which is decision 14's strict IEEE arithmetic doing
		// the work it exists to do. `CollisionShapes` makes the identical argument
		// at four fewer orders of magnitude: sending a conclusion instead of its
		// input hands an attacker the half they get to choose.
		//
		// Registered before the class table and component table are sealed so the
		// generated Terrain class can carry this same snapshot and wire row.
		ecs::Components::Register<Terrain>("scene.Terrain", WriteTerrains, ReadTerrains);

		// Appended because component ids are registration order. Every format is
		// explicit: sky face names cross as text, and shader choices cross by
		// their stable names rather than declaration-order ordinals.
		ecs::Components::Register<SkyboxTextures>(
			"scene.SkyboxTextures", WriteSkyboxTextures, ReadSkyboxTextures
		);
		ecs::Components::Register<SkyboxCompute>(
			"scene.SkyboxCompute", WriteSkyboxCompute, ReadSkyboxCompute
		);
		ecs::Components::Register<CloudCompute>("scene.CloudCompute", WriteCloudCompute, ReadCloudCompute);
		ecs::Components::Register<CloudSource>("scene.CloudSource", WriteCloudSource, ReadCloudSource);
		ecs::Components::Register<CloudShadows>("scene.CloudShadows", WriteCloudShadows, ReadCloudShadows);
		ecs::Components::Register<AtmosphereProcedural>(
			"scene.AtmosphereProcedural", WriteAtmosphereProcedural, ReadAtmosphereProcedural
		);

		// Appended because component ids are registration order. These are plain
		// values with no process-local names, so the generated form is the stable
		// form each one needs.
		ecs::Components::Register<BoolValue>("scene.BoolValue");
		ecs::Components::Register<CFrameValue>("scene.CFrameValue");
		ecs::Components::Register<Color3Value>("scene.Color3Value");
		ecs::Components::Register<IntValue>("scene.IntValue");
		ecs::Components::Register<NumberValue>("scene.NumberValue");
		ecs::Components::Register<ObjectValue>("scene.ObjectValue");
		ecs::Components::Register<Vector3Value>("scene.Vector3Value");

		// Appended because component ids are registration order. Both are authored
		// rigid links and use the generated form because they contain only entity
		// handles, frames, flags and explicit padding.
		ecs::Components::Register<JointInstance>("scene.JointInstance");
		ecs::Components::Register<WeldConstraint>("scene.WeldConstraint");

		// Authored field descriptions. The generated wire form is correct: both
		// rows hold only vectors, scalars and explicit padding, and the transform
		// on their `PVInstance` says where their local origin is.
		ecs::Components::Register<VectorField2D>("scene.VectorField2D");
		ecs::Components::Register<VectorField3D>("scene.VectorField3D");

		// The shader name crosses as text. A process-local Name id in a scene
		// file would resolve to an unrelated shader after a different load order.
		ecs::Components::Register<ShaderLens>("scene.ShaderLens", WriteShaderLenses, ReadShaderLenses);

		// **The per-world gravity rule is a resource too.** The client creates it
		// when installing local world systems, including an empty data-factory
		// world after global registration has sealed. Naming it here keeps that
		// startup path from minting an automatic compiler-spelled component id.
		ecs::Components::Register<Gravity>("scene.Gravity");

		// Registration order is part of the ECS layout. This row stays after every
		// existing component so their ids and snapshot layouts do not move.
		ecs::Components::Register<AuthoredAffordance>(
			"scene.AuthoredAffordance", WriteAuthoredAffordances, ReadAuthoredAffordances
		);

		// Appended because component ids are registration order.
		ecs::Components::Register<LODSettings>("scene.LODSettings", WriteLodSettings, ReadLodSettings);

		// Bounded authored initial conditions cross saves and replicas. The much
		// larger live population remains device-local.
		ecs::Components::Register<GpuParticleField>(
			"scene.GpuParticleField", WriteGpuParticleFields, ReadGpuParticleFields, 525000
		);
		ecs::Components::Register<GpuParticleSource>(
			"scene.GpuParticleSource", WriteGpuParticleSource, ReadGpuParticleSource
		);

		// Appended to preserve every existing component id. Explicit padding
		// makes the generated snapshot form deterministic.
		ecs::Components::Register<BloomEffect>("scene.BloomEffect");
		ecs::Components::Register<DepthOfFieldEffect>("scene.DepthOfFieldEffect");
		ecs::Components::Register<GodRaysEffect>("scene.GodRaysEffect");
		ecs::Components::Register<FogEffect>("scene.FogEffect", WriteFogEffects, ReadFogEffects, FOG_BYTES);

		// Weather definitions append without renumbering existing snapshot components.
		ecs::Components::Register<WeatherCompute>(
			"scene.WeatherCompute", WriteWeatherCompute, ReadWeatherCompute, 512
		);
		RegisterWeatherClockComponents();
		// Pending authored controls and the accepted backlog definition are distinct facts.
		ecs::Components::Register<WeatherAcceptedDefinition>(
			"scene.WeatherAcceptedDefinition",
			WriteWeatherAcceptedDefinitions,
			ReadWeatherAcceptedDefinitions,
			800
		);
		RegisterUpdateCadenceComponents();
		// Appended for the same reason as everything above it.
		ecs::Components::Register<AmbientOcclusionSettings>("scene.AmbientOcclusionSettings");
		// Appended for the same reason; explicit padding keeps the generated form deterministic.
		ecs::Components::Register<StarsEffect>("scene.StarsEffect");
		// Appended for the same reason; explicit padding keeps the generated form deterministic.
		ecs::Components::Register<LightEmitter>("scene.LightEmitter");
		// Appended for the same reason. One float, so the object representation is the format.
		ecs::Components::Register<LODHider>("scene.LODHider");
		// Appended for the same reason: the four authored cloth rows.
		RegisterClothComponents();
		// Appended for the same reason: mesh trackers and their tracked points.
		RegisterMeshTrackerComponents();
		// Appended for the same reason: soft bodies and their layers.
		RegisterSoftBodyComponents();
		// Appended for the same reason: IK bone controllers.
		RegisterBoneControllerComponents();
		// Appended for the same reason: wormhole mouths.
		RegisterWormholeComponents();
		// Appended for the same reason: streamed terrain chunk records.
		ecs::Components::Register<TerrainChunk>("scene.TerrainChunk", WriteTerrainChunks, ReadTerrainChunks);
		// Appended for the same reason: root motion curves and this tick's
		// drives. Derived from content and tracks, so a restored world starts
		// empty and its host records the curves again.
		ecs::Components::Register<RootMotionClips>(
			"scene.RootMotionClips",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *tables = static_cast<RootMotionClips *>(destination);
				for (size_t index = 0; index < count; index++) {
					tables[index].Clips.clear();
					tables[index].Buffers.clear();
					tables[index].Timelines.clear();
				}
			}
		);
		ecs::Components::Register<RootMotionDrives>(
			"scene.RootMotionDrives",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *drives = static_cast<RootMotionDrives *>(destination);
				for (size_t index = 0; index < count; index++) {
					drives[index].Bodies.clear();
				}
			}
		);
		// Appended for the same reason. Runtime affordance state, never saved.
		ecs::Components::Register<ClimbingAffordance>("scene.ClimbingAffordance", nullptr, nullptr);
		ecs::Components::Register<AffordanceInteractionLog>(
			"scene.AffordanceInteractionLog", nullptr, nullptr
		);
		// Appended for the same reason. A written pair because it holds a name.
		ecs::Components::Register<ContentEffect>(
			"scene.ContentEffect", WriteContentEffects, ReadContentEffects
		);
		// Appended for the same reason. Flags and an `Entity`, so the generated
		// form; both cross so a client lists its chat channels.
		ecs::Components::Register<ChatChannel>("scene.ChatChannel");
		ecs::Components::Register<ChatMember>("scene.ChatMember");
		// Appended for the same reason. The intent row is runtime state a
		// snapshot keeps and the wire never carries (`replication::Defaults`
		// keeps it local); the outfit is a name, so a written pair; the roster
		// tag is a tag.
		ecs::Components::Register<CharacterIntent>("scene.CharacterIntent");
		ecs::Components::Register<CharacterOutfit>(
			"scene.CharacterOutfit", WriteCharacterOutfits, ReadCharacterOutfits
		);
		ecs::Components::Register<RosterMember>("scene.RosterMember");
		// `StarterPlayer`'s defaults switch and character controller. Appended,
		// for this list's standing reason.
		ecs::Components::Register<StarterPlayerComponent>("scene.StarterPlayer");
		// The camera settings `StarterPlayer` authors and each `Player` copies,
		// and the client's own move request and drawn root, which never cross.
		// Appended, for this list's standing reason.
		ecs::Components::Register<PlayerCameraSettings>("scene.PlayerCameraSettings");
		ecs::Components::Register<LocalMoveIntent>("scene.LocalMoveIntent");
		ecs::Components::Register<RenderPose>("scene.RenderPose");
		// Appended for the same reason: a track's mask and sync group, and the
		// clock's per-tick reports, which are rebuilt every tick and never saved.
		ecs::Components::Register<AnimationTrackLayer>(
			"scene.AnimationTrackLayer", WriteAnimationTrackLayers, ReadAnimationTrackLayers
		);
		ecs::Components::Register<AnimationEvents>(
			"scene.AnimationEvents",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *events = static_cast<AnimationEvents *>(destination);
				for (size_t index = 0; index < count; index++) {
					events[index].Log.clear();
				}
			}
		);
		// Appended for the same reason. Physics recounts it every scheduled
		// tick, so a snapshot writes nothing and restores the uncapped default.
		ecs::Components::Register<JointAdmission>(
			"scene.JointAdmission",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *admissions = static_cast<JointAdmission *>(destination);
				for (size_t index = 0; index < count; index++)
					admissions[index] = {};
			}
		);
		// Appended for the same reason: a character's committed state, a written
		// pair because every field is a name, and the step's per-tick change
		// log, which a snapshot never carries.
		ecs::Components::Register<CharacterState>(
			"scene.CharacterState", WriteCharacterStates, ReadCharacterStates
		);
		ecs::Components::Register<CharacterRoot>("scene.CharacterRoot");
		ecs::Components::Register<CharacterStateEvents>(
			"scene.CharacterStateEvents",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *events = static_cast<CharacterStateEvents *>(destination);
				for (size_t index = 0; index < count; index++) {
					events[index].Log.clear();
				}
			}
		);
		// Appended for the same reason: the tier row a snapshot keeps and the
		// wire never carries, and the world's tier distances.
		RegisterFidelityComponents();
		// The emulated device and the headset's tracked poses.
		RegisterDeviceComponents();
		// Appended for the same reason: deform colliders and the rows deformable
		// classes share (collider group, inertia, cloth limits).
		RegisterDeformColliderComponents();
		// Appended for the same reason: surface wetness and the rain settings.
		RegisterSurfaceWetnessComponents();
		// Appended for the same reason. One byte, so the object representation is the format.
		ecs::Components::Register<ScreenSpaceReflectionSettings>("scene.ScreenSpaceReflectionSettings");
		// Appended for the same reason: cloth strands.
		RegisterClothStrandComponents();
		// Appended for the same reason: the post-skin deformers, contact fields
		// and what the presenting side reads back for them.
		RegisterMeshDeformerComponents();
		// Appended for the same reason.
		ecs::Components::Register<FallHeight>("scene.FallHeight");
		// Every ClothLattice's live settings, read each step.
		RegisterClothTuningComponents();
		// Appended for the same reason: the uses of held tools.
		RegisterToolActivationComponents();
		// Appended for the same reason.
		ecs::Components::Register<spatial::CollisionGroups>(
			"scene.CollisionGroups", WriteCollisionGroups, ReadCollisionGroups
		);
		// Appended for the same reason; explicit padding keeps the generated form deterministic.
		ecs::Components::Register<WeatherVortex>("scene.WeatherVortex");

		ecs::Components::Register<ContactReporting>("scene.ContactReporting");
		ecs::Components::Register<QueryPassThrough>("scene.QueryPassThrough");
		// Appended for the same reason: who reads in which language.
		RegisterLocalizationComponents();
		// Appended for the same reason: streaming cells and what is in them.
		RegisterStreamingComponents();
		// Appended for the same reason: vehicles, their wheels and who drives them.
		RegisterVehicleComponents();
		// Appended for the same reason: seats, and what carries a character.
		RegisterSeatComponent();
		RegisterCharacterHoldComponent();
		RegisterRagdollComponents();
		RegisterGpuBodyFieldComponent();
		// Appended for the same reason: structures that come apart.
		RegisterBreakComponents();
		// Appended for the same reason: the colliders that stand for a mesh.
		RegisterShapedColliders();
		// Appended for the same reason. One handle, so the object representation is the format.
		ecs::Components::Register<MaterialBinding>("scene.MaterialBinding");
		ecs::Components::Register<MotorJoint>("scene.MotorJoint");
		RegisterUnsaved<MotorRigState>("scene.MotorRigState");
		// Appended for the same reason: where sounds are in their clips.
		RegisterSoundComponents();
		ecs::Components::Register<RayValue>("scene.RayValue");
		// Appended for the same reason: the bodies gravity passes over. Written
		// at admission and cleared as the tick ends, so nothing is saved.
		RegisterUnsaved<ParkedMotion>("scene.ParkedMotion");
		RegisterUnsaved<VirtualDeviceRegistry>("scene.VirtualDeviceRegistry");
		// Appended for the same reason: painted surface masks.
		RegisterSurfaceMaskComponents();
		ecs::Components::Register<HostDerived>("scene.HostDerived");
		// Appended for the same reason: plants held as batches.
		RegisterFoliageComponents();
		RegisterUnsaved<AutomationState>("scene.AutomationState");
		RegisterUnsaved<VirtualDevicePlayback>("scene.VirtualDevicePlayback");
		// Appended for the same reason: what a material graph was baked into.
		ecs::Components::Register<BakedShader>("scene.BakedShader", WriteBakedShaders, ReadBakedShaders);
		// Appended for the same reason.
		ecs::Components::Register<RenderingProfileSettings>(
			"scene.RenderingProfileSettings",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				const auto *settings = static_cast<const RenderingProfileSettings *>(source);
				for (size_t index = 0; index < count; index++)
					writer.WriteName(settings[index].Profile);
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *settings = static_cast<RenderingProfileSettings *>(destination);
				for (size_t index = 0; index < count; index++)
					settings[index].Profile = reader.ReadName();
			}
		);
		// Appended for the same reason.
		RegisterUnsaved<LocalRenderingProfile>("scene.LocalRenderingProfile");
		// Appended for the same reason. One float, so the object representation is the format.
		ecs::Components::Register<LODImpostor>("scene.LODImpostor");
		// Appended for the same reason: water bodies and what floats on them.
		RegisterWaterComponents();
		// Appended for the same reason: motion matching, retargeting, faces and feet.
		RegisterMotionMatchingComponents();
		RegisterRetargetingComponents();
		RegisterFaceComponents();
		RegisterFootLockComponents();
		RegisterMorphTargetComponents();
		// Appended for the same reason: ground that is a field.
		RegisterTerrainComponents();
		// Appended for the same reason: baked shapes placed as their parts draw them.
		RegisterFittedShapes();
		// Appended for the same reason: the rivers a world's ground was last cut for.
		RegisterTerrainRivers();

		// Appended for the same reason: what a view must forget of a thing put elsewhere.
		RegisterUnsaved<PlacementCut>("scene.PlacementCut");
		// Appended for the same reason: how far the limbs are behind their roots.
		RegisterUnsaved<TicksSincePose>("scene.TicksSincePose");
		// Appended for the same reason: what rays light, under Lighting.
		RegisterRaytraceOptionsComponent();
		// Appended for the same reason: the light a client's scripts set for its player.
		RegisterUnsaved<LocalLighting>("scene.LocalLighting");
		// Appended for the same reason; explicit padding keeps the generated form deterministic.
		ecs::Components::Register<AuroraEffect>("scene.AuroraEffect");
		// Appended for the same reason: the pattern of the light under water.
		RegisterWaterCaustics();
		// Appended for the same reason: how the picture is upscaled.
		RegisterUpscaleOptionsComponent();
		RegisterUnsaved<LocalUpscaleOptions>("scene.LocalUpscaleOptions");
		// Appended for the same reason: where plants were trodden down.
		RegisterTrampleComponents();
		// Appended for the same reason: how far the sun's shade is drawn, and its colour.
		RegisterSunComponents();
		// Appended for the same reason: light off other surfaces.
		RegisterBouncedLightComponents();
		// Appended for the same reason: the islands of the ground.
		RegisterTerrainIslandComponent();
		// Appended for the same reason: one look at many places.
		RegisterInstanceGroupComponents();
		// Appended for the same reason: the pads and roads in the ground.
		RegisterTerrainWorkComponents();
		// Appended for the same reason: the bounced light a client's scripts set for its player.
		RegisterUnsaved<LocalBouncedLight>("scene.LocalBouncedLight");
		// Appended for the same reason: the round bodies of the ground.
		RegisterTerrainPlanetComponent();
		// Appended for the same reason: a way down of its own for one thing.
		RegisterGravityControllerComponents();
		// Appended for the same reason: the maps those bodies name.
		RegisterUnsaved<PlanetMaps>("scene.PlanetMaps");
		// Appended for the same reason: what is held until such a map is there.
		RegisterPlanetWaitComponent();
		// Appended for the same reason: how the woods of a round body look from afar.
		RegisterUnsaved<FarWoodsShown>("scene.FarWoodsShown");
		// Appended for the same reason: how much of the ground a camera's picture shows.
		RegisterUnsaved<CameraGround>("scene.CameraGround");
		// Appended for the same reason: the wind an author sets for the world.
		RegisterGlobalWindComponent();
		// Appended for the same reason: what the clouds of a planet drop.
		ecs::Components::Register<CloudRain>("scene.CloudRain", WriteCloudRain, ReadCloudRain);
		// Appended for the same reason: what is reflected indoors.
		RegisterReflectionProbeComponent();
		// Appended for the same reason: what the person at this machine chose.
		RegisterUnsaved<PlayerGraphics>("scene.PlayerGraphics");
		// Appended for the same reason: what draws a world whose player wants no rays.
		RegisterRenderingFallbackComponent();
		// Appended for the same reason: how fast time runs, by place and by thing.
		RegisterTimeVolumeComponents();
		RegisterBodyRateComponent();
	}

	void RegisterSceneClasses() {
		// The components first and then the whole tree, on the first call -
		// the same registration under the name a caller looks for rather than
		// a second one.
		EnsureClassTree();

		// The services, through the same door. A game file naming `Lighting`
		// has to resolve it, and a reader that depended on the studio having
		// registered these first would fail with "no class named 'Lighting'" on
		// a perfectly good file - which is exactly the failure
		// `game::RegisterGameClasses` exists to prevent for `Part`.
		(void)ServiceClass();

		// **`ShaderScript` through the same door, for the same reason.** It is
		// this module's class and it lives in its own file only because the
		// property that moves its revision does; a caller that had to know to
		// register it separately would be one that opened a game file naming
		// one and could not resolve it - and the studio's own insert menu is
		// built by walking everything registered under `Instance`, so a class
		// nothing registered is a class nobody can create.
		(void)ShaderScriptClass();
		(void)ShaderModuleClass();
		(void)MaterialLayerClass();
		(void)FurClass();
		(void)MaterialGraphClass();
		(void)RenderPassClass();
		(void)RenderCameraClass();
		(void)LensShaderClass();
		(void)EditableMeshClass();
		(void)EditableImageClass();
		(void)ImageGraphClass();
	}
}
