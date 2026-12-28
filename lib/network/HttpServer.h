/*
 * HttpServer.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#pragma once

#include "NetworkDefines.h"

#include <boost/beast.hpp>

#include <memory>

/// HTTP server built on Boost.Beast. Answers one request per connection.
/// Request headers/body are bounded by HttpServerOptions; stop() closes the acceptor
/// on the network thread and cancels further listener dispatch.
class HttpServer final : public IHttpServer
{
	using Request = boost::beast::http::request<boost::beast::http::string_body>;
	using Response = boost::beast::http::response<boost::beast::http::string_body>;

public:
	struct State;

private:
	std::shared_ptr<State> state;

	static void acceptNext(const std::shared_ptr<State> & state);

public:
	HttpServer(IHttpRequestListener & listener, NetworkContext & context);
	~HttpServer() override;

	void start(uint16_t port, bool localhostOnly) override;
	void start(uint16_t port, bool localhostOnly, const HttpServerOptions & options) override;
	void stop() override;
};
