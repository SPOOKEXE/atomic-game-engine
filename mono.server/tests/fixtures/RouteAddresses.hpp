#pragma once

#include <server/Server.hpp>
#include <string>
#include <utility>

namespace server {
	// Fills the two addresses a join gives a server, for a suite that has none.
	struct RouteAddresses {
		static void Set(Server &host, std::string publicAddress, std::string driverAddress) {
			host.PublicAddress = std::move(publicAddress);
			host.DriverAddress = std::move(driverAddress);
		}
	};
}
