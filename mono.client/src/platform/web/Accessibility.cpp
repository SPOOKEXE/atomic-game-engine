// The accessibility bridge of a page, which has none yet: the canvas is one picture to a
// screen reader. AccessKit has no adapter for a page, so this publishes nothing.

#include <engine/core/Log.hpp>

#include <client/Accessibility.hpp>

namespace client {
	void ReportAccessibilityRejection(const AccessibilityAction &, const char *reason) {
		ENGINE_WARN("accessibility action rejected: {}", reason);
	}

	struct AccessibilityAdapter::State {};

	AccessibilityAdapter::AccessibilityAdapter(SDL_Window *) {}
	AccessibilityAdapter::~AccessibilityAdapter() = default;

	void AccessibilityAdapter::Update(const engine::gui::SemanticSnapshot &, uint64_t) {}
	bool AccessibilityAdapter::Update(const engine::gui::SemanticSnapshot &, uint64_t, uint64_t, bool) {
		return true;
	}
	void AccessibilityAdapter::Retire() {}
	bool AccessibilityAdapter::HasLegacyTree(uint64_t) const {
		return false;
	}
	void AccessibilityAdapter::SetWindowFocused(bool) {}
	std::vector<AccessibilityAction> AccessibilityAdapter::Drain() {
		return {};
	}
}
