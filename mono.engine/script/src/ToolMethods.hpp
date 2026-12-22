#pragma once

// `Tool:Activate()` and `Tool:Deactivate()`, for both VMs.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// The rows this file contributes to `NeutralInstanceMethods`.
	std::span<const InstanceMethod> ToolInstanceMethods();
}
