// PortalImageProducer construction, rename idleness and clearing.
#include "portal/PortalImageProducerState.hpp"

namespace engine::render {
	PortalImageProducer::PortalImageProducer(
		world::Universe &universe,
		Renderer &renderer,
		world::WorldId world,
		world::PresentationAddress requests,
		PortalResidentImages *resident,
		ShaderLibrary *shaders,
		bool postProcessing
	)
		: State(
			  std::make_unique<Impl>(
				  universe, renderer, world, std::move(requests), universe.NameOf(world), resident
			  )
		  ) {
		State->Shaders = shaders;
		State->PostProcessing = postProcessing;
	}
	PortalImageProducer::~PortalImageProducer() {
		Clear();
	}
	void PortalImageProducer::SetEndpointBindings(const world::PresentationBindings *bindings) {
		if (State->EndpointBindings == bindings) return;
		Clear();
		State->EndpointBindings = bindings;
	}
	void PortalImageProducer::SetContentOwner(core::Name owner, std::span<const WorldContentOwner> foreign) {
		if (State->ContentOwner != owner) {
			State->EditableMeshes.ForgetOwner(State->ContentOwner);
		}
		State->ContentOwner = owner;
		State->ForeignContentOwners.assign(foreign.begin(), foreign.end());
	}

	bool PortalImageProducer::RenameIdle() const {
		if (!State->Captures.empty() || !State->FailureReplies.empty()) return false;
		for (const auto &slot : State->Pending)
			if (slot.Work || (slot.Source && !slot.Source->RenameIdle())) return false;
		return true;
	}
	bool PortalImageProducer::RenameIdleFor(std::string_view world) const {
		if (State->Requests.World == world) return RenameIdle();
		for (const auto &capture : State->Captures) {
			// A leaf has no child producers; an ordered tree records all of them.
			if (!capture.WorldDependenciesKnown || (!capture.Tree && !capture.WorldProvenanceComplete) ||
				capture.ReplyTo.World == world || capture.Producer.World == world ||
				std::find(capture.WorldDependencies.begin(), capture.WorldDependencies.end(), world) !=
					capture.WorldDependencies.end() ||
				(capture.Tree && std::any_of(
									 capture.Tree->Nodes.begin(),
									 capture.Tree->Nodes.end(),
									 [world](const auto &node) { return node.Producer.World == world; }
								 )))
				return false;
		}
		const auto named = [world](core::Name name) { return name.IsValid() && name.Text() == world; };
		for (const auto &slot : State->Pending) {
			if (slot.Work) {
				const auto &job = *slot.Work;
				const auto &capture = job.Output;
				if (!job.Collected || !capture.WorldDependenciesKnown || capture.ReplyTo.World == world ||
					capture.Producer.World == world || named(State->ContentOwner) ||
					std::find(capture.WorldDependencies.begin(), capture.WorldDependencies.end(), world) !=
						capture.WorldDependencies.end() ||
					(job.Request.Entrance && job.Request.Entrance->SourceWorld == world) ||
					std::any_of(
						State->ForeignContentOwners.begin(),
						State->ForeignContentOwners.end(),
						[&](const auto &binding) { return named(binding.World) || named(binding.Owner); }
					))
					return false;
				for (const auto &child : job.Children) {
					if ((child.Demand.Request.RecursionDepth != 0 && !child.Tree) ||
						child.Producer.World == world || child.Demand.DestinationWorld.Text() == world ||
						(child.Demand.Request.Entrance &&
						 child.Demand.Request.Entrance->SourceWorld == world) ||
						(child.Tree && std::any_of(
										   child.Tree->Nodes.begin(),
										   child.Tree->Nodes.end(),
										   [world](const auto &node) { return node.Producer.World == world; }
									   )))
						return false;
				}
			}
			if (slot.Source && !slot.Source->RenameIdleForUnrelatedRoute(world)) return false;
		}
		for (const auto &reply : State->FailureReplies)
			if (reply.ReplyTo.World == world || reply.Producer.World == world ||
				(reply.Tree &&
				 std::any_of(reply.Tree->Nodes.begin(), reply.Tree->Nodes.end(), [world](const auto &node) {
					 return node.Producer.World == world;
				 })))
				return false;
		return true;
	}
	void PortalImageProducer::AppendWorldReceipts(std::vector<world::PresentationAddress> &receipts) const {
		for (const auto &slot : State->Pending)
			if (slot.Replies.Generation != 0 &&
				State->Universe.LookupPresentation(State->World, slot.Replies.Channel) == slot.Replies)
				receipts.push_back(slot.Replies);
	}

	void PortalImageProducer::Clear() {
		if (State->Resident != nullptr) {
			State->Resident->Invalidate(State->Requests);
		}
		for (auto &capture : State->Captures) {
			State->Cancel(capture);
		}
		State->Captures.clear();
		State->FailureReplies.clear();
		for (auto &pending : State->Pending) {
			pending.Source.reset();
			if (pending.Work) State->Cancel(pending.Work->Output);
			pending.Work.reset();
			if (pending.Replies.Generation != 0) (void)State->Universe.ClosePresentation(pending.Replies);
			pending.Replies = {};
		}
		State->Render.ForgetWorld(State->World.Index, State->OwnerName);
		State->EditableImages.ForgetOwner(State->OwnerName);
		State->EditableMeshes.ForgetOwner(State->ContentOwner);
		State->PipelineReady = {};
		for (auto &frame : State->Frames) {
			frame.Interface.Shutdown();
			frame.InterfaceReady = false;
			frame.Camera.Compiled.Invalidate();
		}
	}
}
