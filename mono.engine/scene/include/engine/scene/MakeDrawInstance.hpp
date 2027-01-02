#pragma once

// `MakeDrawInstance`, apart from the `DrawInstance` type it builds.
//
// The builder copies every `SurfaceAppearance` field a draw reads, so material
// and shading work edits it, and needs `SurfaceAppearance.hpp`, far more often
// than the type changes. `DrawInstance.hpp` is included by most of the render
// tree; kept here, those edits rebuild only the collectors and their tests.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>

namespace engine::scene {
	// Fills the fields a collector reads straight off the world's components.
	//
	// **The one place that field list is spelled out.** Two collectors publish
	// this type - `engine::render::CollectInstances` from a world this machine ticks and
	// `client::CollectReplicated` from one it receives - and each wrote its own
	// fourteen-member aggregate until v0.15. That is the most expensive shape a
	// duplicate can take here, because the drift is silent: a member added to
	// `DrawInstance` takes its default in whichever collector nobody remembered to
	// edit, so a locally hosted world and a replicated one draw differently and
	// no screenshot says which field went missing. They had already drifted on
	// which components they treat as optional.
	//
	// **What the two genuinely disagree about is deliberately not in here**:
	// which rows they visit, and where the frame comes from. One gates on the
	// `Rendered` mark and interpolates `PreviousTransform` to `Transform` by the
	// frame's alpha; the other gates on `Visual::Visible` and samples a
	// `replication::SnapshotBuffer`. Folding those in would need a flag argument
	// per difference, and a builder with a mode is two builders again.
	//
	// @param frame      Where to draw, already interpolated by the caller.
	// @param bounds     The row's extent.
	// @param visual     The row's visual component.
	// @param appearance The row's appearance, or null for the defaults - a
	//                   replicated row may arrive without one.
	// @param tags       The row's tags, or null for none.
	// @param source     The entity this row draws, as its complete id.
	// @param local      This viewer's own occlusion fade, or null for none -
	//                   see `scene::LocalTransparency`. Never present on a
	//                   headless host's own draw list, because nothing there
	//                   is looking at anything.
	// @param limb       The row's limb, or null when the row is not part of a
	//                   character. A limb names the root it hangs off and every
	//                   limb of one character names the same root, which is the
	//                   grouping a portal seam needs; a row without one is its
	//                   own body. See `DrawInstance::Rig`.
	// @param automatic  Optional automatically produced mesh ladder.
	// @param custom     Optional per-level authored overrides. Valid meshes win;
	//                   nil entries fall back to `automatic`.
	// @param settings   Optional per-item LOD distance floors.
	// @param effects    Optional graph-node attachments for this visual.
	// @return The instance to publish.
	// @since v0.15
	inline DrawInstance MakeDrawInstance(
		const core::CFrame &frame,
		const Bounds &bounds,
		const Visual &visual,
		const SurfaceAppearance *appearance,
		const Tags *tags,
		uint64_t source,
		const LocalTransparency *local = nullptr,
		const CharacterLimb *limb = nullptr,
		const LODAuto *automatic = nullptr,
		const LODCustom *custom = nullptr,
		const LODSettings *settings = nullptr,
		const RenderEffects *effects = nullptr
	) {
		DrawInstance instance;
		instance.Frame = frame;
		instance.HalfExtent = bounds.HalfExtent;
		instance.Tint = visual.Tint;
		instance.Mesh = visual.Mesh;
		instance.RenderFeatures = visual.RenderFeatures;

		if (appearance != nullptr) {
			instance.SurfaceColour = appearance->Colour;
			instance.EmissiveTint = appearance->EmissiveTint;
			instance.EmissiveStrength = appearance->EmissiveStrength;
			instance.Texture = appearance->ColourMap;
			instance.NormalMap = appearance->NormalMap;
			instance.RoughnessMap = appearance->RoughnessMap;
			instance.OcclusionMap = appearance->OcclusionMap;
			instance.HeightMap = appearance->HeightMap;
			instance.MetalnessMap = appearance->MetalnessMap;
			instance.EmissiveMap = appearance->EmissiveMap;
			instance.PackedPbrMap = appearance->PackedPbrMap;
			instance.RoughnessChannel = appearance->RoughnessChannel;
			instance.OcclusionChannel = appearance->OcclusionChannel;
			instance.HeightChannel = appearance->HeightChannel;
			instance.MetalnessChannel = appearance->MetalnessChannel;
			instance.SpecularFactor = appearance->SpecularFactor;
			instance.TransmissionFactor = appearance->TransmissionFactor;
			instance.IndexOfRefraction = appearance->IndexOfRefraction;
			instance.Thickness = appearance->Thickness;
			instance.ScatterMap = appearance->ScatterMap;
			instance.Scattering = appearance->Scattering;
			instance.Sparkle = appearance->Sparkle;
			instance.SparkleGrains = appearance->SparkleGrains;
			// The part's own values over what its material set.
			instance.MaterialTexture0 = appearance->MaterialTexture0.IsValid() ? appearance->MaterialTexture0
																			   : appearance->SharedTexture0;
			instance.MaterialTexture1 = appearance->MaterialTexture1.IsValid() ? appearance->MaterialTexture1
																			   : appearance->SharedTexture1;
			if (appearance->BakedTexture.IsValid())
				(appearance->BakedSlot == 0 ? instance.MaterialTexture0 : instance.MaterialTexture1) =
					appearance->BakedTexture;
			for (size_t index = 0; index < std::size(instance.MaterialParameters); ++index)
				instance.MaterialParameters[index] = (appearance->MaterialParameterMask >> index & 1u) != 0
														 ? appearance->MaterialParameters[index]
														 : appearance->SharedParameters[index];
			instance.MaterialParameterMask =
				static_cast<uint16_t>(appearance->MaterialParameterMask | appearance->SharedParameterMask);
			instance.Shader = appearance->Shader;
			instance.Alpha = appearance->Mode;
			instance.AlphaCutoff = appearance->AlphaCutoff;
			instance.Resample = appearance->Resample;
			instance.Effect = appearance->Effect;
		}

		instance.TagMask = tags != nullptr ? tags->Mask : 0;

		// Copied rather than resolved. Which pass an instance lands in is the
		// renderer's decision, because it depends on where the camera is - and a
		// collector runs once for a world that may be drawn from several views.
		instance.Transparency = visual.Transparency;

		// **The local override wins, and only away from zero.** See
		// `scene::LocalTransparency`'s header for why this is an override
		// rather than a sum, and why it is read here rather than left for the
		// renderer - the renderer never sees `Visual` at all, only the
		// instance this function builds.
		if (local != nullptr && local->Value != 0.0f) {
			instance.Transparency = local->Value;
		}
		// See `DrawInstance::Rig`. A limb names the root it hangs off, and every
		// limb of one character names the same one, which is the grouping a seam
		// needs. A row that is not a limb is its own body and needs no group.
		if (limb != nullptr) {
			instance.Rig = limb->Root.Id;
		}
		ApplyDrawRenderState(instance, automatic, custom, settings, effects);

		instance.Surface = visual.Surface;
		instance.CastShadow = visual.CastShadow;
		instance.Source = source;

		return instance;
	}
}
