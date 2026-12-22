# L12. How a server process on another machine joins a driver: the sockets, the
# proof that both ends hold the host secret, and the first two messages.
#
# `server` tier, because only a process that holds authority admits or becomes
# a host. A client that linked this would be a client that can ask to run
# somebody's worlds.
#
# asio is VENDOR rather than VENDOR_PUBLIC, for the reason `net` gives: no
# public header names a socket, so nothing that links this sees one.
mono_add_library(orchestration
	TIER server
	DEPS
		Engine::core
		Engine::net
		Engine::parallel
	VENDOR
		Vendor::asio
)
