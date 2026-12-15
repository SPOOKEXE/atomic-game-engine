#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <charconv>
#include <optional>

namespace engine::game {

	namespace {
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using ecs::Store;

		bool IsAuthored(const Store &store, Entity instance) {
			return store.ClassOf(instance).IsValid() && !store.Has<scene::TransientComponent>(instance) &&
				   !ecs::IsClientLocalInstance(store, instance);
		}

		// One path segment without its number: the escaped instance name, and the
		// home cell of a cell's root.
		std::string SegmentStem(const Store &store, Entity instance) {
			std::string stem;
			const core::Name name = store.InstanceNameOf(instance);
			if (name.IsValid()) {
				for (const char letter : name.Text()) {
					switch (letter) {
					case '%':
						stem += "%25";
						break;
					case '/':
						stem += "%2F";
						break;
					case '#':
						stem += "%23";
						break;
					case '@':
						stem += "%40";
						break;
					default:
						stem += letter;
					}
				}
			}
			if (const auto *member = store.Get<scene::CellMember>(instance)) {
				stem += '@' + std::to_string(member->Home.X) + ',' + std::to_string(member->Home.Y) + ',' +
						std::to_string(member->Home.Z);
			}
			return stem;
		}
	}

	AuthoredNames::AuthoredNames(const Store &store) {
		std::vector<Entity> roots;
		store.EachRoot([&](Entity root) { roots.push_back(root); });
		Walk(store, roots, {});
	}

	void
	AuthoredNames::Walk(const Store &store, const std::vector<Entity> &siblings, const std::string &parent) {
		std::unordered_map<std::string, uint32_t> seen;
		for (const Entity instance : siblings) {
			if (!IsAuthored(store, instance)) continue;
			std::string name = SegmentStem(store, instance);
			if (const uint32_t ordinal = ++seen[name]; ordinal > 1) name += '#' + std::to_string(ordinal);
			if (!parent.empty()) name = parent + '/' + name;
			std::vector<Entity> children;
			store.EachChild(instance, [&](Entity child) { children.push_back(child); });
			if (!children.empty()) Walk(store, children, name);
			Names.emplace(instance.Id, std::move(name));
		}
	}

	std::string_view AuthoredNames::Of(Entity instance) const {
		const auto found = Names.find(instance.Id);
		return found == Names.end() ? std::string_view{} : std::string_view(found->second);
	}

	std::string AuthoredNameOf(const Store &store, Entity instance, Entity below) {
		std::vector<std::string> segments;
		for (Entity at = instance; at != below; at = store.ParentOf(at)) {
			if (at == NULL_ENTITY || !IsAuthored(store, at)) return {};
			const core::Name name = store.InstanceNameOf(at);
			const auto *member = store.Get<scene::CellMember>(at);
			// Siblings with the same text before it, counted as `AuthoredNames` does.
			uint32_t ordinal = 0;
			bool found = false;
			const auto count = [&](Entity sibling) {
				if (found || !IsAuthored(store, sibling)) return;
				if (sibling == at) {
					found = true;
					return;
				}
				const auto *other = store.Get<scene::CellMember>(sibling);
				if (store.InstanceNameOf(sibling) == name && (member == nullptr) == (other == nullptr) &&
					(member == nullptr || member->Home == other->Home))
					ordinal++;
			};
			if (const Entity parent = store.ParentOf(at); parent == NULL_ENTITY)
				store.EachRoot(count);
			else
				store.EachChild(parent, count);
			std::string segment = SegmentStem(store, at);
			if (ordinal > 0) segment += '#' + std::to_string(ordinal + 1);
			segments.push_back(std::move(segment));
		}
		std::string name;
		for (auto segment = segments.rbegin(); segment != segments.rend(); ++segment) {
			if (!name.empty()) name += '/';
			name += *segment;
		}
		return name;
	}

	Entity FindAuthored(const Store &store, std::string_view name, Entity from) {
		if (from != NULL_ENTITY && name.empty()) return from;
		Entity at = from;
		while (!name.empty()) {
			const size_t slash = name.find('/');
			std::string_view segment = name.substr(0, slash);
			name = slash == std::string_view::npos ? std::string_view{} : name.substr(slash + 1);
			uint32_t wanted = 1;
			if (const size_t mark = segment.find('#'); mark != std::string_view::npos) {
				const char *last = segment.data() + segment.size();
				const auto parsed = std::from_chars(segment.data() + mark + 1, last, wanted);
				if (parsed.ec != std::errc{} || parsed.ptr != last || wanted < 2) return NULL_ENTITY;
				segment = segment.substr(0, mark);
			}
			Entity match = NULL_ENTITY;
			uint32_t seen = 0;
			const auto visit = [&](Entity child) {
				if (match != NULL_ENTITY || !IsAuthored(store, child) || SegmentStem(store, child) != segment)
					return;
				if (++seen == wanted) match = child;
			};
			if (at == NULL_ENTITY)
				store.EachRoot(visit);
			else
				store.EachChild(at, visit);
			if (match == NULL_ENTITY) return NULL_ENTITY;
			at = match;
		}
		return at;
	}
}
