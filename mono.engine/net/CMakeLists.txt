# L11. The wire between two machines, and who is authoritative across it.
#
# The layer plan splits this module four ways: `upstream/` is client to
# server and every field of it is hostile until validated, `downstream/` is
# server to clients and authoritative at its source, `predict/` is the client's
# run-ahead and its reconciliation, and `http/`/`websocket/` is userland
# networking plus the server's own asset serving.
#
# **This is the transport underneath all four.** Connection lifecycle, framing
# and channels - what v0.3's first roadmap item asks for. Nothing here knows
# what a component is, and it must not: replication is a *reader* of this, one
# layer up, and a transport that knows about entities cannot also carry a
# script's remote call or a group of content bytes.
#
# `shared` tier, because both halves run the same code. The server encodes and
# the client decodes and then they swap - single-player goes further still and
# rides a loopback with **real encoding**, so there is no configuration in which
# this path is skipped.
#
# asio is VENDOR rather than VENDOR_PUBLIC: no public header here names a
# socket, an io_context or an error_code. That is what keeps a transport
# swappable and what stops asio's headers reaching every module that links this.
#
# ngtcp2 is VENDOR for the same reason and it is the harder half to keep: a QUIC
# connection is ngtcp2 all the way through, so `quic/Connection.hpp` holds a
# pimpl and every `ngtcp2_` type stays inside one translation unit. The crypto
# and the TLS handshake beside it name none at all - they are ours, over
# Crypto++ - which is what lets the QUIC backend choice be revisited
# without the transport noticing.
#
# mbedTLS is VENDOR too, and only `src/tls` names it. It is the client for
# scripts' `https://` and `wss://`, not a second TLS for QUIC: that one pins a
# game server's key, and this one checks a public server's certificate.
mono_add_library(net
	TIER shared
	DEPS
		Engine::core
	VENDOR
		Vendor::asio
		Vendor::cryptopp
		Vendor::ngtcp2
		Vendor::mbedtls
	# No edge is wrong here. Only a program that lets its scripts reach other
	# machines needs these, and in a batch with the transport they would take
	# mbedTLS into the client and the CDN as well.
	NO_UNITY
		src/Dial.cpp
		src/Stream.cpp
		src/fetch/Answer.cpp
		src/fetch/Client.cpp
		src/tls/Library.cpp
		src/tls/Roots.cpp
		src/tls/Session.cpp
		src/tls/Trust.cpp
		src/websocket/Client.cpp
		src/websocket/Frame.cpp
		src/websocket/Handshake.cpp
		src/websocket/Hub.cpp
		src/websocket/Server.cpp
)

# The operating system's root certificates, in `src/tls/Roots.cpp`. Linux keeps
# them in files.
if(WIN32)
	# crypt32 for the root store, iphlpapi for `Endpoint::LocalAddresses`.
	target_link_libraries(engine_net PRIVATE crypt32 iphlpapi)
elseif(APPLE)
	target_link_libraries(engine_net PRIVATE "-framework Security" "-framework CoreFoundation")
endif()

# The WebSocket integration suite drives a real TCP peer through Asio. Keep
# this vendor edge on the test target; the public net target still hides Asio
# behind its value-only headers. The TLS suite is somebody's bad server and
# makes that server's certificates, so it uses mbedTLS as well.
if(TARGET test_net)
	target_link_libraries(test_net PRIVATE Vendor::asio Vendor::mbedtls)
endif()

if(TARGET bench_net)
	target_link_libraries(bench_net PRIVATE Vendor::asio)
endif()

option(MONO_FUZZ_PEERS "Build the WebSocket and HTTP answer readers with libFuzzer and sanitizers" OFF)
if(MONO_FUZZ_PEERS)
	mono_add_fuzzer(fuzz_net_peers
		SOURCES fuzz/Peers.cpp
		INSTRUMENT engine_net
		LINK Vendor::asio
	)
	target_include_directories(fuzz_net_peers PRIVATE src)
endif()
