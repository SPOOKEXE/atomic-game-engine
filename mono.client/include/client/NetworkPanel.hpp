#pragma once

// The network inspector, drawn the same by the client's F9 panel and by Studio.
//
// It shows one `replication::LinkHistory`: what the last second did, a minute of
// it as lines, the traffic by channel and by message kind, and the network that
// is being simulated, which can be changed here.

#include <engine/net/Conditions.hpp>
#include <engine/replication/LinkHistory.hpp>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace client {
	// What the inspector shows, copied out of a history so a paused panel holds
	// it.
	struct NetworkPanelSample {
		// Since the connection opened.
		engine::replication::LinkSample Total;
		// Over the last second.
		engine::replication::LinkSample Recent;

		// One value for each sample kept, oldest first. Bytes are a second's
		// worth, and losses and corrections are a count between two samples.
		//@{
		std::vector<float> Down;
		std::vector<float> Up;
		std::vector<float> RoundTrip;
		std::vector<float> Queue;
		std::vector<float> Lost;
		std::vector<float> Corrections;
		//@}

		// The network in force, and what else may be chosen from a file.
		engine::net::NetworkProfile Network;
		std::vector<std::string> Known;
		// Whether it may be changed. A shipping client's may not.
		bool Changeable = false;
	};

	// Reads a history. Everything but the network, which only a host knows.
	NetworkPanelSample NetworkPanelSampleOf(const engine::replication::LinkHistory &history);

	// Fills in the network half.
	void
	DescribeNetwork(NetworkPanelSample &sample, const engine::net::NetworkSetup &network, bool changeable);

	// What a person did in the panel.
	struct NetworkPanelChoice {
		std::optional<engine::net::NetworkProfile> Change;
		double InterruptSeconds = 0.0;
	};

	// Draws the simulated network and its controls. Studio shows this with no
	// client playing as well.
	//
	// @param id     Keeps two of them in one window apart.
	// @param extra  The profiles from a file.
	NetworkPanelChoice DrawNetworkConditions(
		const char *id, const NetworkPanelSample &sample, std::span<const engine::net::NetworkProfile> extra
	);

	// Draws the inspector. Call between an ImGui frame's `Begin` and `End`.
	//
	// @param id Keeps two of them in one window apart.
	void DrawNetworkInspector(const char *id, const NetworkPanelSample &sample);
}
