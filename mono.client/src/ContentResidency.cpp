#include <algorithm>
#include <client/ContentResidency.hpp>

namespace client {

	void ContentResidency::Mark(
		std::span<const engine::core::Name> names, bool Entry::*reason, double nowSeconds
	) {
		for (auto &[id, entry] : Held)
			entry.*reason = false;
		for (const engine::core::Name name : names) {
			if (!name.IsValid()) continue;
			Entry &entry = Held[name.Id()];
			entry.Name = name;
			entry.*reason = true;
		}
		Idle = 0;
		for (auto &[id, entry] : Held) {
			if (entry.Named || entry.Leased)
				entry.Since = -1.0;
			else {
				if (entry.Since < 0.0) entry.Since = nowSeconds;
				Idle++;
			}
		}
	}

	void ContentResidency::Want(std::span<const engine::core::Name> names, double nowSeconds) {
		Mark(names, &Entry::Named, nowSeconds);
	}

	void ContentResidency::Lease(std::span<const engine::core::Name> names, double nowSeconds) {
		Mark(names, &Entry::Leased, nowSeconds);
	}

	void
	ContentResidency::Release(double nowSeconds, double graceSeconds, std::vector<engine::core::Name> &out) {
		out.clear();
		if (Idle == 0) return;
		for (const auto &[id, entry] : Held)
			if (!entry.Named && !entry.Leased && nowSeconds - entry.Since >= graceSeconds)
				out.push_back(entry.Name);
		std::sort(out.begin(), out.end(), [](engine::core::Name left, engine::core::Name right) {
			return left.Text() < right.Text();
		});
		for (const engine::core::Name name : out)
			Held.erase(name.Id());
		Idle -= out.size();
	}
}
