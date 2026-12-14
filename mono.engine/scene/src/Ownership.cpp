#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Ownership.hpp>
#include <engine/scene/Services.hpp>

#include <algorithm>
#include <vector>

namespace engine::scene {

	namespace {
		using ecs::Entity;

		bool ById(Entity a, Entity b) {
			return a.Id < b.Id;
		}

		// The sets of simulated parts that enabled joints and welds connect.
		struct Assemblies {
			struct Node {
				Entity Part;
				size_t Parent;
			};
			// Every part a link names, by id.
			std::vector<Node> Nodes;
			std::vector<std::pair<Entity, Entity>> Links;

			explicit Assemblies(ecs::Store &store) {
				const auto link = [&](Entity a, Entity b) {
					if (a != b && store.Has<Simulated>(a) && store.Has<Simulated>(b))
						Links.emplace_back(a, b);
				};
				store.Each<const Constraint>([&](Entity, const Constraint &joint) {
					Entity a, b;
					if (joint.Enabled && JointBodies(store, joint, a, b)) link(a, b);
				});
				store.Each<const WeldConstraint>([&](Entity, const WeldConstraint &weld) {
					if (weld.Enabled) link(weld.Part0, weld.Part1);
				});
				store.Each<const JointInstance>([&](Entity, const JointInstance &weld) {
					if (weld.Enabled) link(weld.Part0, weld.Part1);
				});
				std::vector<Entity> parts;
				parts.reserve(Links.size() * 2);
				for (const auto &[a, b] : Links) {
					parts.push_back(a);
					parts.push_back(b);
				}
				std::sort(parts.begin(), parts.end(), ById);
				parts.erase(std::unique(parts.begin(), parts.end()), parts.end());
				for (size_t at = 0; at < parts.size(); at++)
					Nodes.push_back({parts[at], at});
				for (const auto &[a, b] : Links) {
					const size_t first = Root(*Find(a)), second = Root(*Find(b));
					Nodes[std::max(first, second)].Parent = std::min(first, second);
				}
			}

			Node *Find(Entity part) {
				const auto at =
					std::lower_bound(Nodes.begin(), Nodes.end(), part, [](const Node &node, Entity id) {
						return node.Part.Id < id.Id;
					});
				return at != Nodes.end() && at->Part == part ? &*at : nullptr;
			}

			size_t Root(const Node &node) {
				size_t at = node.Parent;
				while (Nodes[at].Parent != at) {
					Nodes[at].Parent = Nodes[Nodes[at].Parent].Parent;
					at = Nodes[at].Parent;
				}
				return at;
			}

			// The first part of the set `part` is in: itself when nothing holds it.
			Entity LeadOf(Entity part) {
				const Node *node = Find(part);
				return node == nullptr ? part : Nodes[Root(*node)].Part;
			}

			std::vector<Entity> PartsOf(Entity part) {
				const Node *node = Find(part);
				if (node == nullptr) return {part};
				const size_t root = Root(*node);
				std::vector<Entity> parts;
				for (const Node &other : Nodes)
					if (Root(other) == root) parts.push_back(other.Part);
				return parts;
			}
		};

		// A part named by an ownership row, and the first part of its assembly.
		struct Owned {
			Entity Lead;
			Entity Part;
			Entity Player;
		};

		std::vector<Owned> OwnedParts(ecs::Store &store, Assemblies &assemblies) {
			std::vector<Owned> owned;
			store.Each<const NetworkOwner>([&](Entity part, const NetworkOwner &owner) {
				owned.push_back({assemblies.LeadOf(part), part, owner.Player});
			});
			std::sort(owned.begin(), owned.end(), [](const Owned &a, const Owned &b) {
				return a.Lead.Id != b.Lead.Id ? a.Lead.Id < b.Lead.Id : a.Part.Id < b.Part.Id;
			});
			return owned;
		}

		bool AnyOwned(ecs::Store &store) {
			return store.Query<const NetworkOwner>().Count() != 0;
		}
	}

	std::vector<ecs::Entity> ConstrainedAssembly(ecs::Store &store, ecs::Entity part) {
		if (!store.Alive(part) || !store.Has<Simulated>(part)) return {};
		return Assemblies(store).PartsOf(part);
	}

	std::vector<OwnedAssembly> OwnedAssemblies(ecs::Store &store) {
		std::vector<OwnedAssembly> found;
		if (!AnyOwned(store)) return found;
		Assemblies assemblies(store);
		// The first part of each, in the order of `found`.
		std::vector<Entity> leads;
		for (const Owned &owned : OwnedParts(store, assemblies)) {
			if (leads.empty() || owned.Lead != leads.back()) {
				found.push_back({owned.Player, {}, {}});
				leads.push_back(owned.Lead);
			}
			found.back().Parts.push_back(owned.Part);
		}
		for (const auto &[a, b] : assemblies.Links) {
			const auto lead = std::lower_bound(leads.begin(), leads.end(), assemblies.LeadOf(a), ById);
			if (lead != leads.end() && *lead == assemblies.LeadOf(a))
				found[static_cast<size_t>(lead - leads.begin())].Links.emplace_back(a, b);
		}
		return found;
	}

	bool SetNetworkOwner(ecs::Store &store, ecs::Entity instance, ecs::Entity player) {
		if (!store.Alive(instance)) {
			return false;
		}

		if (player == ecs::NULL_ENTITY) {
			// Removing rather than storing a null. See the header: absent and
			// "owned by nobody" may not be two spellings of one state.
			//
			// **Allowed whatever `instance` is**, including an anchored part
			// the check below would refuse: giving something back to the server
			// is always a legal thing to ask for, and a script that anchored a
			// part and then tidied up should not be told off for it.
			store.Remove<NetworkOwner>(instance);
			for (const ecs::Entity part : ConstrainedAssembly(store, instance))
				store.Remove<NetworkOwner>(part);
			return true;
		}

		// **Nothing to simulate, nothing to own.** A static part carries no
		// `Simulated` tag - the decision is presence rather than a flag - and a
		// `Folder` or a service has no body either. See the header.
		//
		// A *sleeping* part still carries the tag and is still ownable, which is
		// the behaviour that matters here: a crate somebody was handed does not
		// change hands because it settled.
		if (!store.Has<Simulated>(instance)) {
			return false;
		}

		// **Checked, because the failure is otherwise silent and permanent.**
		// Handing a body to a `Folder` writes a row nothing will ever reclaim -
		// the reclaim below only fires for an owner that *was* alive and stopped
		// being - so a scene would carry a body owned by something that cannot
		// own it for the rest of the session.
		if (!store.Alive(player) || !ecs::Classes::IsA(store.ClassOf(player), PlayerClass())) {
			return false;
		}

		const std::vector<ecs::Entity> parts = ConstrainedAssembly(store, instance);
		if (parts.size() > MAXIMUM_OWNED_ASSEMBLY) return false;
		for (const ecs::Entity part : parts)
			store.Set<NetworkOwner>(part, NetworkOwner{player});
		return true;
	}

	ecs::Entity NetworkOwnerOf(const ecs::Store &store, ecs::Entity instance) {
		const NetworkOwner *owner = store.Get<NetworkOwner>(instance);
		return owner == nullptr ? ecs::NULL_ENTITY : owner->Player;
	}

	void ReclaimAbandonedOwnership(ecs::Store &store) {
		// **Gathered first and removed after**, because removing a component is
		// a structural change and a structural change during a walk is the one
		// thing `Store` will abort on. The vector is empty on every tick of
		// every game that has not handed anything out.
		std::vector<ecs::Entity> abandoned;
		store.Each<const NetworkOwner>([&store, &abandoned](ecs::Entity entity, const NetworkOwner &owner) {
			// The owner has gone, or the body has. Anchoring takes the
			// `Simulated` tag away, which would otherwise leave an owner
			// authorised to write the transform of something the world has just
			// declared immovable.
			if (!store.Alive(owner.Player) || !store.Has<Simulated>(entity)) {
				abandoned.push_back(entity);
			}
		});

		for (const ecs::Entity entity : abandoned) {
			store.Remove<NetworkOwner>(entity);
		}

		// Joints have come and gone since: an assembly has one owner or none.
		if (!AnyOwned(store)) return;
		Assemblies assemblies(store);
		const std::vector<Owned> owned = OwnedParts(store, assemblies);
		for (size_t first = 0, last = 0; first < owned.size(); first = last) {
			bool shared = false;
			for (last = first; last < owned.size() && owned[last].Lead == owned[first].Lead; last++)
				shared = shared || owned[last].Player != owned[first].Player;
			const std::vector<ecs::Entity> parts = assemblies.PartsOf(owned[first].Lead);
			if (shared || parts.size() > MAXIMUM_OWNED_ASSEMBLY) {
				for (const ecs::Entity part : parts)
					store.Remove<NetworkOwner>(part);
			} else if (parts.size() != last - first) {
				for (const ecs::Entity part : parts)
					store.Set<NetworkOwner>(part, NetworkOwner{owned[first].Player});
			}
		}
	}

	void RegisterOwnershipSystem(ecs::Scheduler &scheduler) {
		scheduler.Add("scene.ownership", ecs::Phase::PreSimulation, ReclaimAbandonedOwnership);
	}
}
