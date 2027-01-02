// The node that draws a reference picture inside a frame; see PathTracer.hpp.

#include "capture/ViewRecording.hpp"
#include "raytrace/ReferencePicture.hpp"

#include <engine/core/Log.hpp>

namespace engine::render {
	bool ViewRecording::RecordReferenceTrace(const graph::RunContext &context) {
		const graph::Node *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || context.Writes.size() != 1) return false;
		if (!State->Caps.HasCompute) return true;
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		if (!target.IsValid()) return false;
		if (target.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT) {
			ENGINE_WARN("'{}' writes its radiance to RGBA16F alone", context.Name.Text());
			return false;
		}

		ReferenceFrame frame;
		frame.Command = Live.Command;
		frame.Output = target.Texture;
		frame.Width = target.Width;
		frame.Height = target.Height;
		frame.Node = node->Name;
		// The one image it reads, whichever of its optional inputs are wired.
		for (const graph::ResourceId resource : context.Reads) {
			const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
			if (desc == nullptr ||
				(desc->Kind != graph::ResourceKind::Texture && desc->Kind != graph::ResourceKind::Colour &&
				 desc->Kind != graph::ResourceKind::Storage))
				continue;
			const Impl::NamedTexture sky = GraphTexture(resource, context, false);
			// A world without a sky draws a black one, and is lit by its even ambient light.
			if (sky.IsValid() && !State->IsBlackEnvironment(
									 Prepared.CurrentLighting.EnvironmentState, Live.Command, sky.Texture
								 ))
				frame.Environment = sky.Texture;
		}

		const ReferenceSettings defaults;
		ReferenceSettings settings;
		settings.SamplesPerFrame = node->Integer(core::Name("samples-per-frame"), defaults.SamplesPerFrame);
		settings.Bounces = node->Integer(core::Name("max-bounces"), defaults.Bounces);
		settings.Seed = node->Integer(core::Name("seed"), defaults.Seed);
		settings.NoiseTarget = node->Number(core::Name("noise-target"), defaults.NoiseTarget);
		settings.SampleTarget = node->Integer(core::Name("sample-target"), defaults.SampleTarget);
		settings.MostMilliseconds = node->Number(core::Name("most-milliseconds"), defaults.MostMilliseconds);

		// The view as it was asked for, under the light the frame settled on.
		View view = *Input.Source;
		view.Slot = Input.TargetSlot;
		view.Lighting = Prepared.CurrentLighting;
		EnterNamedPass(context.Name);
		// A picture it cannot draw is a state to read, not a broken frame.
		RecordReference(*State, view, settings, frame, Result.ComputeDispatches);
		StageHistoryWrites(context, Live.Command);
		return true;
	}
}
