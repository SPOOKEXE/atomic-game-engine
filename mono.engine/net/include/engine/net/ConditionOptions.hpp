#pragma once

// The command line of a simulated network, and putting one in front of a socket.
//
// The client, the server and the load test take the same three options, so a
// profile that describes a problem on one of them is pasted into the others.
//
// **A shipping build refuses them.** The options are still declared there, so
// what a player reads is that this build cannot do it and not that the option
// is misspelled. `core::TEST_HOOKS_COMPILED` is what tells the builds apart.
//
// @tier L11 · shared

#include <engine/core/Hooks.hpp>
#include <engine/net/Conditions.hpp>
#include <engine/net/LossyTransport.hpp>

#include <cstdint>
#include <memory>
#include <string>

namespace engine::core {
	class Arguments;
}

namespace engine::net {

	// Adds `--net-profile`, `--net-profiles` and `--net-seed`.
	void DeclareConditionOptions(core::Arguments &arguments);

	// Reads the three options.
	//
	// @param arguments A parsed command line that declared them.
	// @param into      Filled in. Untouched on failure.
	// @param error     What was wrong, ready to print.
	// @param allowed   Whether this program may have a simulated network. The
	//                  developer tools pass `true`.
	// @return `false` on a bad value, or on any of them where they are refused.
	bool ReadConditionOptions(
		const core::Arguments &arguments,
		NetworkSetup &into,
		std::string &error,
		bool allowed = core::TEST_HOOKS_COMPILED
	);

	// Puts a setup's profile in front of one end of a link.
	//
	// The wrapper is there even when the profile does nothing, so conditions can
	// be changed while the program runs. A build without test hooks gets
	// `beneath` back.
	//
	// @param beneath The real transport. A null one is returned as it is.
	// @param setup   The conditions.
	// @param end     Which end `beneath` is.
	// @param salt    Tells the sockets of one process apart, so the second one a
	//                client opens does not repeat the losses of the first.
	std::unique_ptr<Transport>
	Condition(std::unique_ptr<Transport> beneath, const NetworkSetup &setup, LinkEnd end, uint32_t salt = 0);

	// The conditions in front of a transport `Condition` answered, to change or
	// read them. Null for one that has none.
	LossyTransport *ConditionsOf(Transport *link);
}
