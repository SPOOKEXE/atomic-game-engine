#pragma once

// The server's `test.*` hooks, armed by the `--test-*` flags of a build that has
// them. `docs/hooks.toml` lists both, and `just hooks-check` holds it to this file.

#include <engine/core/TestHook.hpp>

namespace server::test_support {
	// Stops the portal image producer of the world whose `core::Name` id is `Value`
	// when it gets a portal lease request, so the supervisor has to restart it.
	ENGINE_TEST_HOOK(PortalProducerRestart, "test.portal-producer-restart");

	// Loses the next `LeaseAdopted` a source receives, so it has to ask again.
	ENGINE_TEST_HOOK(PortalAcknowledgementLoss, "test.portal-acknowledgement-loss");
}
