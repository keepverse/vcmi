/*
 * HttpServer.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#include "HttpServer.h"

#include "../logging/CLogger.h"

#include <algorithm>
#include <cctype>
#include <limits>

namespace beast = boost::beast;
namespace http = beast::http;
using tcp = boost::asio::ip::tcp;

struct HttpServer::State
{
	IHttpRequestListener & listener;
	NetworkContext & context;
	HttpServerOptions options;
	bool stopped = false;
	std::unique_ptr<NetworkAcceptor> acceptor;

	State(IHttpRequestListener & listener, NetworkContext & context)
		: listener(listener), context(context)
	{
	}
};

namespace
{
std::string toLower(std::string value)
{
	std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return value;
}

std::string urlDecode(std::string_view value)
{
	std::string result;
	result.reserve(value.size());
	auto hex = [](char c) -> int
	{
		if (c >= '0' && c <= '9') return c - '0';
		if (c >= 'a' && c <= 'f') return c - 'a' + 10;
		if (c >= 'A' && c <= 'F') return c - 'A' + 10;
		return -1;
	};
	for (size_t i = 0; i < value.size(); ++i)
	{
		const char c = value[i];
		if (c == '+')
		{
			result.push_back(' ');
		}
		else if (c == '%' && i + 2 < value.size())
		{
			const int hi = hex(value[i + 1]);
			const int lo = hex(value[i + 2]);
			if (hi >= 0 && lo >= 0)
			{
				result.push_back(static_cast<char>((hi << 4) | lo));
				i += 2;
			}
			else
			{
				result.push_back(c);
			}
		}
		else
		{
			result.push_back(c);
		}
	}
	return result;
}

std::map<std::string, std::string> parseQuery(std::string_view query)
{
	std::map<std::string, std::string> result;
	std::vector<std::string_view> parts;
	while (!query.empty())
	{
		const size_t amp = query.find('&');
		const std::string_view part = query.substr(0, amp);
		query = amp == std::string_view::npos ? std::string_view() : query.substr(amp + 1);
		const size_t eq = part.find('=');
		const std::string key = urlDecode(eq == std::string_view::npos ? part : part.substr(0, eq));
		const std::string val = eq == std::string_view::npos ? std::string() : urlDecode(part.substr(eq + 1));
		if (!key.empty())
			result[key] = val;
	}
	return result;
}

void sendErrorResponse(
	const std::shared_ptr<HttpServer::State> & state,
	const std::shared_ptr<beast::tcp_stream> & stream,
	unsigned version,
	http::status status,
	const std::string & code,
	const std::string & message)
{
	auto res = std::make_shared<http::response<http::string_body>>(status, version);
	res->set(http::field::server, "VCMI");
	res->set(http::field::content_type, "application/json");
	res->keep_alive(false);
	res->body() = std::string(R"({"ok":false,"error":{"code":")") + code + R"(","message":")" + message + R"("}})";
	res->prepare_payload();
	stream->expires_after(state->options.writeTimeout);
	http::async_write(*stream, *res, [state, stream, res](beast::error_code, std::size_t)
	{
		beast::error_code callbacks;
		stream->socket().shutdown(tcp::socket::shutdown_send, callbacks);
	});
}
}

HttpServer::HttpServer(IHttpRequestListener & listener, NetworkContext & context)
	: state(std::make_shared<State>(listener, context))
{
}

HttpServer::~HttpServer()
{
	stop();
}

void HttpServer::start(uint16_t port, bool localhostOnly)
{
	HttpServerOptions options;
	start(port, localhostOnly, options);
}

void HttpServer::start(uint16_t port, bool localhostOnly, const HttpServerOptions & options)
{
	if (state->stopped || state->acceptor)
		return;
	state->options = options;
	tcp::endpoint ep = localhostOnly ? tcp::endpoint{boost::asio::ip::address_v4::loopback(), port} : tcp::endpoint{tcp::v6(), port};
	state->acceptor = std::make_unique<NetworkAcceptor>(state->context);
	state->acceptor->open(ep.protocol());
	state->acceptor->set_option(tcp::acceptor::reuse_address(true));
	if (!localhostOnly)
		state->acceptor->set_option(boost::asio::ip::v6_only(false));
	state->acceptor->bind(ep);
	state->acceptor->listen();
	acceptNext(state);
	logNetwork->info("HTTP server started on port %d", port);
}

void HttpServer::stop()
{
	if (!state || state->stopped)
		return;
	state->stopped = true;
	if (state->acceptor && state->acceptor->is_open())
	{
		boost::system::error_code ec;
		state->acceptor->close(ec);
	}
}

void HttpServer::acceptNext(const std::shared_ptr<State> & state)
{
	if (state->stopped || !state->acceptor)
		return;
	state->acceptor->async_accept([state](boost::system::error_code ec, tcp::socket socket)
	{
		if (!state->stopped && !ec)
		{
			auto stream = std::make_shared<beast::tcp_stream>(std::move(socket));
			auto buffer = std::make_shared<beast::flat_buffer>();
			auto parser = std::make_shared<http::request_parser<http::string_body>>();
			// Read a bounded oversize margin so a slightly-too-large body can be answered
			// with a clean 413 instead of resetting the client mid-upload. Anything above
			// the hard limit is rejected by Beast's body_limit error path.
			parser->body_limit(state->options.maxBodyBytes > (std::numeric_limits<size_t>::max() / 2)
				? state->options.maxBodyBytes
				: state->options.maxBodyBytes * 2);
			parser->header_limit(state->options.maxHeaderBytes);
			stream->expires_after(state->options.readTimeout);
			http::async_read(*stream, *buffer, *parser, [state, stream, buffer, parser](beast::error_code readEc, std::size_t)
			{
				if (state->stopped)
					return;
				if (readEc)
				{
					if (readEc == http::error::body_limit)
						sendErrorResponse(state, stream, 11, http::status::payload_too_large, "payload_too_large", "Request body is too large");
					else if (readEc == http::error::header_limit)
						sendErrorResponse(state, stream, 11, http::status::request_header_fields_too_large, "header_too_large", "Request headers are too large");
					else if (readEc == beast::error::timeout)
						sendErrorResponse(state, stream, 11, http::status::request_timeout, "request_timeout", "Request timed out");
					return;
				}
				Request req = parser->release();
				if (req.body().size() > state->options.maxBodyBytes)
				{
					sendErrorResponse(state, stream, req.version(), http::status::payload_too_large, "payload_too_large", "Request body is too large");
					return;
				}
				HttpRequest request;
				request.method = std::string(req.method_string());
				std::string_view target(req.target().data(), req.target().size());
				auto qpos = target.find('?');
				request.path = std::string(target.substr(0, qpos));
				if (qpos != std::string_view::npos)
					request.query = parseQuery(target.substr(qpos + 1));
				request.body = std::move(req.body());
				for (const auto & field : req)
					request.headers[toLower(std::string(field.name_string()))] = std::string(field.value());
				request.userAgent = std::string(req[http::field::user_agent]);
				if (request.userAgent.empty())
					request.userAgent = "unknown";
				boost::system::error_code endpointEc;
				auto endpoint = stream->socket().remote_endpoint(endpointEc);
				request.clientAddress = endpointEc ? "unknown" : endpoint.address().to_string();
				logNetwork->info("HTTP Request: %s %s from %s (User-Agent: %s)", request.method, request.path, request.clientAddress, request.userAgent);

				HttpResponse response;
				try
				{
					response = state->listener.onHttpRequest(request);
				}
				catch (const std::exception & e)
				{
					logNetwork->error("Error handling HTTP request: %s", e.what());
					response = {500, R"({"ok":false,"error":{"code":"internal_error","message":"Internal Server Error"}})"};
				}

				auto res = std::make_shared<Response>(static_cast<http::status>(response.status), req.version());
				res->set(http::field::server, "VCMI");
				res->set(http::field::content_type, response.contentType);
				for (const auto & [name, value] : response.headers)
					res->set(name, value);
				res->keep_alive(false);
				res->body() = std::move(response.body);
				res->prepare_payload();
				stream->expires_after(state->options.writeTimeout);
				http::async_write(*stream, *res, [state, stream, res](beast::error_code, std::size_t)
				{
					beast::error_code callbacks;
					stream->socket().shutdown(tcp::socket::shutdown_send, callbacks);
				});
			});
		}
		if (!state->stopped)
			acceptNext(state);
	});
}
