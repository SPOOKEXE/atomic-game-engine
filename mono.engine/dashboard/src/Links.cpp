#include <engine/dashboard/Dashboard.hpp>
#include <engine/net/ConnectionStats.hpp>

#include <utility>

namespace engine::dashboard {
	LinkRow ReadLink(std::string name, const net::ConnectionStats &link) {
		LinkRow row;
		row.Name = std::move(name);
		row.BytesSent = link.BytesSent;
		row.BytesReceived = link.BytesReceived;
		row.PacketsSent = link.PacketsSent;
		row.PacketsReceived = link.PacketsReceived;
		row.PacketsLost = link.PacketsLost;
		row.SendsLost = link.SendsLost;
		row.SendsRefused = link.SendsOverBudget + link.SendsOverAllowance;
		row.RoundTripMilliseconds = link.RoundTripMilliseconds;
		row.JitterMilliseconds = link.RoundTripVarianceMilliseconds;
		row.QueueMilliseconds = link.QueueMilliseconds;
		return row;
	}
}
