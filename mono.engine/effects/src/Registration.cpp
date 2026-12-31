#include "FaceImages.hpp"
#include "RowReading.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string_view>

namespace engine::effects {

	namespace {
		using ecs::PropertyDescriptor;
		using ecs::PropertyKind;
		using ecs::PropertyType;

		// `ParticleEmitter` holds a `core::Name` - its texture - so it is written
		// with an explicit pair that writes the name as text. The raw object
		// representation would write the name's process-local id, which restores
		// in another process as whatever string happened to take that number.
		//
		// **Everything else is written field by field rather than as bytes**, and
		// the reason is not the name: it is that the type is fifteen hundred bytes
		// of which about a fifth is the unused tail of four fixed-capacity
		// sequences. Writing `Count` stops instead of twenty is most of a
		// kilobyte an emitter, on a component a hundred thousand rows of a world
		// may carry.
		void WriteSequence(core::ByteWriter &writer, const core::NumberSequence &sequence) {
			writer.WriteUInt32(sequence.Count);
			for (uint32_t index = 0; index < sequence.Count; index++) {
				writer.WriteFloat(sequence.Keypoints[index].Time);
				writer.WriteFloat(sequence.Keypoints[index].Value);
				writer.WriteFloat(sequence.Keypoints[index].Envelope);
			}
		}

		void WriteGradient(core::ByteWriter &writer, const core::ColorSequence &sequence) {
			writer.WriteUInt32(sequence.Count);
			for (uint32_t index = 0; index < sequence.Count; index++) {
				writer.WriteFloat(sequence.Keypoints[index].Time);
				writer.WriteFloat(sequence.Keypoints[index].Value.R);
				writer.WriteFloat(sequence.Keypoints[index].Value.G);
				writer.WriteFloat(sequence.Keypoints[index].Value.B);
			}
		}

		void WriteRange(core::ByteWriter &writer, const core::NumberRange &range) {
			writer.WriteFloat(range.Minimum);
			writer.WriteFloat(range.Maximum);
		}

		// Reads over a default, which is what each end reads as when it is not a number.
		void ReadRange(core::ByteReader &reader, core::NumberRange &range) {
			range.Minimum = reader.ReadFloatWithin(-ANY_NUMBER, ANY_NUMBER, range.Minimum);
			range.Maximum = reader.ReadFloatWithin(-ANY_NUMBER, ANY_NUMBER, range.Maximum);
		}

		void WriteEmitters(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *emitters = static_cast<const ParticleEmitter *>(source);
			for (size_t index = 0; index < count; index++) {
				const ParticleEmitter &emitter = emitters[index];

				WriteSequence(writer, emitter.Size);
				WriteSequence(writer, emitter.Transparency);
				WriteSequence(writer, emitter.Squash);
				WriteGradient(writer, emitter.Colour);

				WriteRange(writer, emitter.Lifetime);
				WriteRange(writer, emitter.Speed);
				WriteRange(writer, emitter.Rotation);
				WriteRange(writer, emitter.RotationSpeed);
				WriteRange(writer, emitter.FlipbookFramerate);

				writer.WriteFloat(emitter.Acceleration.X);
				writer.WriteFloat(emitter.Acceleration.Y);
				writer.WriteFloat(emitter.Acceleration.Z);
				writer.WriteFloat(emitter.SpreadAngle.X);
				writer.WriteFloat(emitter.SpreadAngle.Y);

				writer.WriteName(emitter.Texture);
				writer.WriteInt32(emitter.MaxParticles);

				writer.WriteFloat(emitter.Rate);
				writer.WriteFloat(emitter.RateOverDistance);
				writer.WriteFloat(emitter.Drag);
				writer.WriteFloat(emitter.MaxSpeed);
				writer.WriteFloat(emitter.NoiseStrength);
				writer.WriteFloat(emitter.NoiseFrequency);
				writer.WriteFloat(emitter.NoiseScrollSpeed);
				writer.WriteFloat(emitter.RadialAcceleration);
				writer.WriteFloat(emitter.TangentialAcceleration);
				writer.WriteFloat(emitter.VelocityInheritance);
				writer.WriteFloat(emitter.LightEmission);
				writer.WriteFloat(emitter.LightInfluence);
				writer.WriteFloat(emitter.Brightness);
				writer.WriteFloat(emitter.ShapePartial);
				writer.WriteFloat(emitter.ZOffset);
				writer.WriteFloat(emitter.TimeScale);

				writer.WriteUInt8(static_cast<uint8_t>(emitter.EmissionDirection));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.Orientation));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.Shape));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.ShapeStyle));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.ShapeDirection));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.Flipbook));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.FlipbookPlayback));
				writer.WriteUInt16(emitter.FlipbookFrames);
				writer.WriteBool(emitter.FlipbookStartRandom);
				writer.WriteBool(emitter.LockedToPart);
				writer.WriteBool(emitter.Enabled);
				writer.WriteBool(emitter.Additive);
				// The second bit says that a fade follows, the third that what flickers, is even
				// or trails does and the fourth that a halo does, so an emitter without them is
				// written as it was before them.
				const bool fades = emitter.DepthFade > 0.0f;
				const ParticleEmitter plain;
				const bool more = emitter.Flicker != plain.Flicker ||
								  emitter.FlickerRate != plain.FlickerRate || emitter.EvenCount != 0 ||
								  emitter.EvenTurned || emitter.TrailOf != ecs::NULL_ENTITY;
				const bool halo =
					emitter.HaloSize != plain.HaloSize || emitter.HaloStrength != plain.HaloStrength;
				writer.WriteUInt8(
					(emitter.SoftParticles ? 1 : 0) | (fades ? 2 : 0) | (more ? 4 : 0) | (halo ? 8 : 0)
				);
				if (fades) writer.WriteFloat(emitter.DepthFade);
				if (more) {
					writer.WriteFloat(emitter.Flicker);
					writer.WriteFloat(emitter.FlickerRate);
					writer.WriteInt32(emitter.EvenCount);
					writer.WriteBool(emitter.EvenTurned);
					writer.WriteUInt64(emitter.TrailOf.Id);
				}
				if (halo) {
					writer.WriteFloat(emitter.HaloSize);
					writer.WriteFloat(emitter.HaloStrength);
				}
			}
		}

		void ReadEmitters(core::ByteReader &reader, void *destination, size_t count) {
			auto *emitters = static_cast<ParticleEmitter *>(destination);
			for (size_t index = 0; index < count; index++) {
				ParticleEmitter &emitter = emitters[index];
				emitter = {};
				const NumberReader number{reader};

				ReadSequence(reader, emitter.Size);
				ReadSequence(reader, emitter.Transparency);
				ReadSequence(reader, emitter.Squash);
				ReadGradient(reader, emitter.Colour);

				ReadRange(reader, emitter.Lifetime);
				ReadRange(reader, emitter.Speed);
				ReadRange(reader, emitter.Rotation);
				ReadRange(reader, emitter.RotationSpeed);
				ReadRange(reader, emitter.FlipbookFramerate);

				number(emitter.Acceleration.X);
				number(emitter.Acceleration.Y);
				number(emitter.Acceleration.Z);
				number(emitter.SpreadAngle.X);
				number(emitter.SpreadAngle.Y);

				emitter.Texture = reader.ReadName();
				emitter.MaxParticles = std::clamp(reader.ReadInt32(), 0, 1000000);

				number(emitter.Rate, 0.0f, 500.0f);
				number(emitter.RateOverDistance, 0.0f, 500.0f);
				number(emitter.Drag, -100.0f, 100.0f);
				number(emitter.MaxSpeed, 0.0f, 100000.0f);
				number(emitter.NoiseStrength, 0.0f, 100000.0f);
				number(emitter.NoiseFrequency, 0.0f, 1000.0f);
				number(emitter.NoiseScrollSpeed);
				number(emitter.RadialAcceleration);
				number(emitter.TangentialAcceleration);
				number(emitter.VelocityInheritance, -100.0f, 100.0f);
				number(emitter.LightEmission, 0.0f, 1.0f);
				number(emitter.LightInfluence, 0.0f, 1.0f);
				number(emitter.Brightness, 0.0f, 10000.0f);
				number(emitter.ShapePartial, 0.0f, 1.0f);
				number(emitter.ZOffset);
				number(emitter.TimeScale, 0.0f, 10.0f);

				ReadOrdinal(reader, emitter.EmissionDirection, scene::NormalId::Front);
				ReadOrdinal(reader, emitter.Orientation, ParticleOrientation::VelocityPerpendicular);
				ReadOrdinal(reader, emitter.Shape, ParticleShape::Disc);
				ReadOrdinal(reader, emitter.ShapeStyle, ParticleShapeStyle::Surface);
				ReadOrdinal(reader, emitter.ShapeDirection, ParticleShapeDirection::InAndOut);
				ReadOrdinal(reader, emitter.Flipbook, FlipbookLayout::Grid64x64);
				ReadOrdinal(reader, emitter.FlipbookPlayback, FlipbookMode::Random);
				emitter.FlipbookFrames = std::min<uint16_t>(reader.ReadUInt16(), 4096);
				emitter.FlipbookStartRandom = reader.ReadBool();
				emitter.LockedToPart = reader.ReadBool();
				emitter.Enabled = reader.ReadBool();
				emitter.Additive = reader.ReadBool();
				const uint8_t soft = reader.ReadUInt8();
				emitter.SoftParticles = (soft & 1) != 0;
				if ((soft & 2) != 0) number(emitter.DepthFade, 0.0f, 100.0f);
				if ((soft & 4) != 0) {
					number(emitter.Flicker, 0.0f, 1.0f);
					number(emitter.FlickerRate, 0.0f, 1000.0f);
					emitter.EvenCount = std::clamp(reader.ReadInt32(), 0, MAX_EVEN_COUNT);
					emitter.EvenTurned = reader.ReadBool();
					emitter.TrailOf = ecs::Entity{reader.ReadUInt64()};
				}
				if ((soft & 8) != 0) {
					number(emitter.HaloSize, 0.0f, MAX_HALO_SIZE);
					number(emitter.HaloStrength, 0.0f, 100.0f);
				}
			}
		}

		// The pool is derived state and its serialisation says so by writing
		// nothing - `engine::render::DrawList`'s argument, applied to something far bigger.
		//
		// A world's particles are its emitters plus one frame of simulation, and
		// writing half a million of them into every save file would be storing an
		// answer that is recomputed before it is ever read. What is *not* recovered
		// is the particles that were in the air when the world was saved, and that
		// is the honest cost: reloading a scene restarts its effects. Roblox does
		// the same.
		void WriteSystems(core::ByteWriter &, const void *, size_t) {}

		void ReadSystems(core::ByteReader &, void *destination, size_t count) {
			auto *systems = static_cast<ParticleSystem *>(destination);
			for (size_t index = 0; index < count; index++) {
				systems[index].Blocks.clear();
				systems[index].FrameParents.clear();
				systems[index].FrameCuts.clear();
				systems[index].AskedAlone.clear();
				systems[index].RowRevisions.clear();
				systems[index].BatchKeys.clear();
				systems[index].TextureRevision = 0;
				systems[index].Free.clear();
				systems[index].Used = 0;
				systems[index].RetryRefused = false;
				systems[index].Statistics = {};
			}
		}

		void WriteMeshes(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *meshes = static_cast<const ParticleMesh *>(source);
			for (size_t index = 0; index < count; index++) {
				const ParticleMesh &mesh = meshes[index];
				writer.WriteName(mesh.Mesh);
				writer.WriteName(mesh.FarMesh);
				for (const float value :
					 {mesh.SpinAxis.X,
					  mesh.SpinAxis.Y,
					  mesh.SpinAxis.Z,
					  mesh.FarDistance,
					  mesh.MaxDistance,
					  mesh.Roughness,
					  mesh.Metalness})
					writer.WriteFloat(value);
				writer.WriteBool(mesh.CastShadow);
			}
		}

		void ReadMeshes(core::ByteReader &reader, void *destination, size_t count) {
			auto *meshes = static_cast<ParticleMesh *>(destination);
			for (size_t index = 0; index < count; index++) {
				ParticleMesh mesh;
				mesh.Mesh = reader.ReadName();
				mesh.FarMesh = reader.ReadName();
				constexpr float ANY = std::numeric_limits<float>::max();
				for (float *axis : {&mesh.SpinAxis.X, &mesh.SpinAxis.Y, &mesh.SpinAxis.Z})
					*axis = reader.ReadFloatWithin(-ANY, ANY, 0.0f);
				// Held to what the properties allow.
				for (float *distance : {&mesh.FarDistance, &mesh.MaxDistance})
					*distance = reader.ReadFloatWithin(0.0f, 100000.0f, *distance);
				for (float *share : {&mesh.Roughness, &mesh.Metalness})
					*share = reader.ReadFloatWithin(0.0f, 1.0f, *share);
				mesh.CastShadow = reader.ReadBool();
				meshes[index] = mesh;
			}
		}

		void WriteInterfaceEmitters(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *emitters = static_cast<const InterfaceEmitter *>(source);
			for (size_t index = 0; index < count; index++) {
				const InterfaceEmitter &emitter = emitters[index];
				for (const core::UDim2 *box : {&emitter.Position, &emitter.EmitterSize})
					for (const float value : {box->X.Scale, box->X.Offset, box->Y.Scale, box->Y.Offset})
						writer.WriteFloat(value);
				for (const float value :
					 {emitter.Acceleration.X, emitter.Acceleration.Y, emitter.EmissionAngle, emitter.Spread})
					writer.WriteFloat(value);
				writer.WriteUInt8(static_cast<uint8_t>(emitter.Shape));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.Aim));
				writer.WriteUInt8(static_cast<uint8_t>(emitter.Blend));
				writer.WriteBool(emitter.AlignToVelocity);
			}
		}

		// What a file or a peer says is not trusted: `Blend` picks a pipeline out of an
		// array. A value that means nothing here becomes the one a new emitter has.
		void ReadInterfaceEmitters(core::ByteReader &reader, void *destination, size_t count) {
			auto *emitters = static_cast<InterfaceEmitter *>(destination);
			const auto number = [&](float &value) {
				if (const float read = reader.ReadFloat(); std::isfinite(read)) value = read;
			};
			const auto choice = [&]<class Enum>(Enum &value, Enum last) {
				if (const uint8_t read = reader.ReadUInt8(); read <= static_cast<uint8_t>(last))
					value = static_cast<Enum>(read);
			};
			for (size_t index = 0; index < count; index++) {
				InterfaceEmitter emitter;
				for (core::UDim2 *box : {&emitter.Position, &emitter.EmitterSize})
					for (float *value : {&box->X.Scale, &box->X.Offset, &box->Y.Scale, &box->Y.Offset})
						number(*value);
				for (float *value :
					 {&emitter.Acceleration.X,
					  &emitter.Acceleration.Y,
					  &emitter.EmissionAngle,
					  &emitter.Spread})
					number(*value);
				choice(emitter.Shape, InterfaceEmitterShape::Border);
				choice(emitter.Aim, InterfaceEmitterAim::Inward);
				choice(emitter.Blend, ParticleBlend::Multiply);
				emitter.AlignToVelocity = reader.ReadBool();
				emitters[index] = emitter;
			}
		}

		// A slot is a position in one process's pool. Restoring it would point an
		// emitter at whatever block took that number - rule 4's hazard, so nothing
		// crosses and the reader clears.
		void WriteSlots(core::ByteWriter &, const void *, size_t) {}

		void ReadSlots(core::ByteReader &, void *destination, size_t count) {
			auto *slots = static_cast<EmitterSlot *>(destination);
			for (size_t index = 0; index < count; index++) {
				slots[index].Requested = 0;
				slots[index].Index = NO_SLOT;
				slots[index].Enabled = true;
				slots[index].Configured = false;
				slots[index].ClearRequested = false;
				slots[index].Refused = false;
			}
		}
	}

	namespace {
		// Moves live particles, the noise that pushes them, recorded trail points
		// and the stamps on no part with a world's origin.
		// An emitter's own frame and the ribbons are worked out again from the
		// instances, which the scene moves.
		void ShiftEffects(ecs::Store &store, const core::Vector3 &delta) {
			if (auto *particles = store.ResourceMutable<ParticleSystem>()) {
				for (ParticleState &state : particles->States)
					state.Position = state.Position + delta;
				for (ParticleInstance &instance : particles->Instances)
					instance.Position = instance.Position + delta;
				const world::WorldPoint origin = world::WorldPointOf(store, {});
				for (EmitterBlock &block : particles->Blocks) {
					block.NoisePhase = NoisePhaseAt(origin, block.NoiseFrequency);
					if (block.NoiseStrength != 0.0f) block.Revision++;
				}
				particles->AllRowsRevision = ++particles->ResidentRevision;
				for (ParticleBirths &burst : particles->Births)
					burst.Start.Position = burst.Start.Position + delta;
			}
			if (auto *runs = store.ResourceMutable<EffectRuns>()) {
				for (EffectRuns::Followed &particle : runs->Particles)
					particle.State.Position = particle.State.Position + delta;
				for (EffectRuns::Flash &flash : runs->Flashes)
					flash.Position = flash.Position + delta;
				for (EffectRuns::Placed &placed : runs->Plays)
					placed.Position = placed.Position + delta;
			}
			if (auto *decals = store.ResourceMutable<DecalPool>()) {
				for (DecalStamp &stamp : decals->Stamps)
					if (StaysInWorld(store, stamp.Anchor))
						stamp.Frame.Position = stamp.Frame.Position + delta;
			}
			store.Each<TrailHistory>([&](ecs::Entity entity, TrailHistory &history) {
				if (scene::HasOwnSpace(store, entity)) return;
				for (size_t point = 0; point < TRAIL_POINTS; point++) {
					history.Top[point] = history.Top[point] + delta;
					history.Bottom[point] = history.Bottom[point] + delta;
				}
			});
		}

		void RegisterEffectComponentsOnce() {
			scene::RegisterSceneComponents();
			(void)world::RegisterOriginShift("effects", ShiftEffects);

			// The row is wider than one delta message, so it declares a bound and is
			// sent in pieces: the whole struct, and the name of its texture.
			constexpr uint32_t EMITTER_BYTES = static_cast<uint32_t>(sizeof(ParticleEmitter)) + 1024;
			ecs::Components::Register<ParticleEmitter>(
				"effects.ParticleEmitter", WriteEmitters, ReadEmitters, EMITTER_BYTES
			);
			ecs::Components::Register<ParticleMesh>("effects.ParticleMesh", WriteMeshes, ReadMeshes);
			ecs::Components::Register<EmitterSlot>("effects.EmitterSlot", WriteSlots, ReadSlots);
			ecs::Components::Register<InterfaceEmitter>(
				"effects.InterfaceEmitter", WriteInterfaceEmitters, ReadInterfaceEmitters
			);
			ecs::Components::Register<InterfaceEmitterSlot>(
				"effects.InterfaceEmitterSlot",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					std::fill_n(
						static_cast<InterfaceEmitterSlot *>(destination), count, InterfaceEmitterSlot{}
					);
				}
			);
			ecs::Components::Register<InterfaceParticles>(
				"effects.InterfaceParticles",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *pools = static_cast<InterfaceParticles *>(destination);
					for (size_t index = 0; index < count; index++)
						pools[index] = {};
				}
			);
			ecs::Components::Register<Beam>("effects.Beam", WriteBeams, ReadBeams);
			ecs::Components::Register<Trail>("effects.Trail", WriteTrails, ReadTrails);
			// Points a run recorded, so nothing is written and a load starts over.
			ecs::Components::Register<TrailHistory>(
				"effects.TrailHistory",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *histories = static_cast<TrailHistory *>(destination);
					for (size_t index = 0; index < count; index++)
						histories[index] = {};
				}
			);
			ecs::Components::Register<Decal>("effects.Decal", WriteDecals, ReadDecals);
			ecs::Components::Register<Texture>("effects.Texture", WriteTextures, ReadTextures);
			// Seven names, two of them tags, past the numbers.
			constexpr uint32_t PROJECTED_DECAL_BYTES =
				static_cast<uint32_t>(sizeof(ProjectedDecal)) + 7 * 1024;
			ecs::Components::Register<ProjectedDecal>(
				"effects.ProjectedDecal", WriteProjectedDecals, ReadProjectedDecals, PROJECTED_DECAL_BYTES
			);
			// How far a decal has faded in and the stamps in the air belong to one
			// run on one machine, so neither is written and a load starts over.
			ecs::Components::Register<DecalFade>(
				"effects.DecalFade",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					std::fill_n(static_cast<DecalFade *>(destination), count, DecalFade{});
				}
			);
			ecs::Components::Register<DecalPool>(
				"effects.DecalPool",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					std::fill_n(static_cast<DecalPool *>(destination), count, DecalPool{});
				}
			);
			ecs::Components::Register<VisualEffect>(
				"effects.VisualEffect", WriteVisualEffects, ReadVisualEffects
			);
			ecs::Components::Register<EffectEvent>(
				"effects.EffectEvent", WriteEffectEvents, ReadEffectEvents
			);
			ecs::Components::Register<EffectPlayback>(
				"effects.EffectPlayback", WriteEffectPlaybacks, ReadEffectPlaybacks, sizeof(EffectPlayback)
			);
			// What one machine has going, so a load plays its effects again from their rows.
			ecs::Components::Register<EffectRuns>(
				"effects.EffectRuns",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					std::fill_n(static_cast<EffectRuns *>(destination), count, EffectRuns{});
				}
			);
			ecs::Components::Register<ParticleSystem>("effects.ParticleSystem", WriteSystems, ReadSystems);

			// **The ribbon buffer, and forgetting it was caught by a snapshot test
			// rather than by a compiler.** `Store::Save` refuses a resource with no
			// serialisation instead of writing bytes it cannot read back, so a world
			// with a `RibbonBuffer` in it simply would not save - which is what
			// `client/tests/Presentation.cpp` reported, in exactly the words
			// `engine::render::DrawList`'s own comment predicts for this mistake.
			//
			// Nothing is written, for `DrawList`'s reason: the vertices are rebuilt by
			// `BuildRibbons` in `PreRender` every frame before anything looks at them,
			// so writing a frame's worth of them into every save file would be storing
			// an answer that is recomputed before it is used.
			ecs::Components::Register<RibbonBuffer>(
				"effects.RibbonBuffer",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *buffers = static_cast<RibbonBuffer *>(destination);
					for (size_t index = 0; index < count; index++)
						buffers[index] = {};
				}
			);
			ecs::Components::Register<FaceImages>(
				"effects.FaceImages",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *kept = static_cast<FaceImages *>(destination);
					for (size_t index = 0; index < count; index++)
						kept[index] = {};
				}
			);
			ecs::Components::Register<BeamCadenceCache>(
				"effects.BeamCadenceCache",
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *caches = static_cast<BeamCadenceCache *>(destination);
					for (size_t index = 0; index < count; ++index)
						caches[index] = {};
				}
			);
		}
	}

	// What each component is for, shown on hover in Studio and written into
	// `docs/engine/ECS_COMPONENTS.md` by `just components`. Hidden rows are
	// bookkeeping the Components panel leaves out unless asked.
	constexpr ecs::ComponentDoc EFFECT_COMPONENT_DOCS[] = {
		{"effects.Beam",
		 "An authored beam drawn between two attachments: colour and transparency along its length, the "
		 "texture and its scroll, end widths and curve control."},
		{"effects.BeamCadenceCache",
		 "Per-world derived beam centreline and gradient samples with fixed-tick history; each view supplies "
		 "facing and scroll, and snapshot restore clears the cache.",
		 true},
		{"effects.Decal",
		 "A single image projected onto one face of its parent BasePart, with colour, transparency and draw "
		 "order."},
		{"effects.DecalFade",
		 "How far one projected decal has faded in and for how long it has been enabled, kept by each "
		 "machine that draws it.",
		 true},
		{"effects.DecalPool",
		 "Per-world singleton holding every stamp of a projected decal, oldest first, under one hard limit.",
		 true},
		{"effects.EffectEvent",
		 "One thing a visual effect does: to which of its parts, at what time or on which particle's birth, "
		 "life or death, how often, for how long and how many."},
		{"effects.EffectPlayback",
		 "Whether a visual effect plays and since which tick, sent so that every machine sees the same one.",
		 true},
		{"effects.EffectRuns",
		 "Per-world singleton of what each playing effect has reached on this machine, the particles it "
		 "follows, and the lights, sounds and effects that are where a particle was.",
		 true},
		{"effects.EmitterSlot",
		 "Which row of the particle pool's block table an emitter owns, kept on the emitter's own row so the "
		 "per-frame passes read a column instead of a hash map.",
		 true},
		{"effects.FaceImages",
		 "Per-world singleton of the quads made from every Decal and Texture, kept until the image, its part "
		 "or its place changes.",
		 true},
		{"effects.InterfaceEmitter",
		 "Makes an emitter one of the interface's: its box in the parent element, the shape and direction "
		 "particles leave it in, their acceleration in pixels and how they blend."},
		{"effects.InterfaceEmitterSlot",
		 "What one machine has going for a 2D emitter: its block in the pool and the burst it was asked for.",
		 true},
		{"effects.InterfaceParticles",
		 "Per-world singleton pool of the interface's particles, stepped where the interface is compiled.",
		 true},
		{"effects.ParticleEmitter",
		 "The authored settings of one particle emitter: size, colour, transparency and squash over a "
		 "particle's life, the spawn shape and rate, and the material and flipbook facts."},
		{"effects.ParticleMesh",
		 "Makes an emitter's particles solid meshes: the near and far mesh and their distances, the axis "
		 "they turn about, roughness, metalness and whether they cast shadows."},
		{"effects.ParticleSystem",
		 "Per-world singleton particle pool: the particle slots a step writes, the per-emitter blocks, the "
		 "free lists that hand slots and blocks out, and last step's statistics.",
		 true},
		{"effects.ProjectedDecal",
		 "A box that paints the surfaces inside it: colour, normal, roughness, metalness and glow, the "
		 "fades by depth, angle, distance and time, which surfaces it takes, and how many stamps it allows."},
		{"effects.VisualEffect",
		 "An effect made of the emitters, beams, lights, decals and sounds under it, played by its events: "
		 "its length, speed, and whether it loops or plays by itself."},
		{"effects.RibbonBuffer",
		 "Per-world singleton holding the vertices and per-ribbon runs that this frame's beams and trails "
		 "were built into, ready for the renderer.",
		 true},
		{"effects.Trail",
		 "A trail following two attachments: its authored colour, transparency, lifetime and texture."},
		{"effects.TrailHistory",
		 "The ring of recorded edge points one trail is drawn from, kept by each machine that draws it.",
		 true},
		{"effects.Texture",
		 "A tiled image projected onto one face of its parent BasePart, including tile size, offset, colour, "
		 "transparency and draw order."},
	};

	void RegisterEffectComponents() {
		ecs::Components::Document(EFFECT_COMPONENT_DOCS);

		// Script runtimes need neutral particle methods before they construct an
		// effect class. Component registration therefore has more than one valid
		// entry path and must preserve the public idempotence contract.
		static const bool registered = [] {
			RegisterEffectComponentsOnce();
			return true;
		}();
		(void)registered;
	}
}
