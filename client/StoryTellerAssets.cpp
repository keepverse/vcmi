/*
 * StoryTellerAssets.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: loopback HTTP API that streams live VCMI assets and animations.
 */
#include "StdInc.h"
#include "StoryTellerAssets.h"

#include "StoryTellerAssetCatalog.h"
#include "StoryTellerAssetExport.h"
#include "GameEngine.h"

#include "../lib/json/JsonNode.h"
#include "../lib/logging/CLogger.h"
#include "../lib/network/NetworkHandler.h"
#include "../lib/network/NetworkInterface.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>
#include <vector>

namespace
{
	constexpr int DEFAULT_PORT = 8791;
	constexpr int DEFAULT_FRAME_MS = 100;

	std::string envString(const char * name)
	{
#ifdef _MSC_VER
		char * buffer = nullptr;
		size_t length = 0;
		if(_dupenv_s(&buffer, &length, name) == 0 && buffer)
		{
			std::string result(buffer);
			std::free(buffer);
			return result;
		}
		return {};
#else
		const char * value = std::getenv(name);
		return value ? std::string(value) : std::string();
#endif
	}

	int parsePort()
	{
		const std::string text = envString("STORY_TELLER_ASSET_PORT");
		if(text.empty())
			return DEFAULT_PORT;
		try
		{
			const int port = std::stoi(text);
			if(port <= 0 || port > 65535)
				return 0;
			return port;
		}
		catch(...)
		{
			return 0;
		}
	}

	std::string urlDecode(const std::string & input)
	{
		std::string out;
		out.reserve(input.size());
		for(size_t i = 0; i < input.size(); ++i)
		{
			if(input[i] == '%' && i + 2 < input.size() && std::isxdigit(static_cast<unsigned char>(input[i + 1])) && std::isxdigit(static_cast<unsigned char>(input[i + 2])))
			{
				const std::string hex = input.substr(i + 1, 2);
				out.push_back(static_cast<char>(std::strtol(hex.c_str(), nullptr, 16)));
				i += 2;
			}
			else if(input[i] == '+')
				out.push_back(' ');
			else
				out.push_back(input[i]);
		}
		return out;
	}

	std::vector<std::string> splitPath(const std::string & path)
	{
		std::vector<std::string> parts;
		std::string current;
		for(char c : path)
		{
			if(c == '/')
			{
				if(!current.empty())
				{
					parts.push_back(urlDecode(current));
					current.clear();
				}
			}
			else
				current.push_back(c);
		}
		if(!current.empty())
			parts.push_back(urlDecode(current));
		return parts;
	}

	std::string queryOr(const HttpRequest & request, const std::string & key, const std::string & fallback)
	{
		auto it = request.query.find(key);
		if(it == request.query.end() || it->second.empty())
			return fallback;
		return it->second;
	}

	int queryInt(const HttpRequest & request, const std::string & key, int fallback)
	{
		auto it = request.query.find(key);
		if(it == request.query.end() || it->second.empty())
			return fallback;
		try
		{
			return std::stoi(it->second);
		}
		catch(...)
		{
			return fallback;
		}
	}

	std::optional<int> queryPlayer(const HttpRequest & request)
	{
		auto it = request.query.find("player");
		if(it == request.query.end() || it->second.empty())
			return std::nullopt;
		try
		{
			return std::stoi(it->second);
		}
		catch(...)
		{
			return std::nullopt;
		}
	}

	HttpResponse jsonResponse(int status, const JsonNode & node)
	{
		HttpResponse response;
		response.status = status;
		response.contentType = "application/json";
		response.body = node.toCompactString();
		response.headers["Access-Control-Allow-Origin"] = "*";
		response.headers["Cache-Control"] = "no-cache";
		return response;
	}

	HttpResponse errorResponse(int status, const std::string & code)
	{
		JsonNode node;
		node.setType(JsonNode::JsonType::DATA_STRUCT);
		node["ok"] = JsonNode(false);
		node["error"] = JsonNode(code);
		return jsonResponse(status, node);
	}

	HttpResponse binaryResponse(const std::string & contentType, const std::vector<std::uint8_t> & bytes)
	{
		HttpResponse response;
		response.status = 200;
		response.contentType = contentType;
		response.body.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		response.headers["Access-Control-Allow-Origin"] = "*";
		response.headers["Cache-Control"] = "public, max-age=60";
		return response;
	}

	std::string stripSuffix(std::string value, const std::string & suffix)
	{
		if(value.size() >= suffix.size() && value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0)
			value.resize(value.size() - suffix.size());
		return value;
	}

	std::string joinParts(const std::vector<std::string> & parts, size_t begin, size_t end)
	{
		std::string out;
		for(size_t i = begin; i < end && i < parts.size(); ++i)
		{
			if(!out.empty())
				out += "/";
			out += parts[i];
		}
		return out;
	}

	JsonNode playDescriptor(const std::string & animationId, int group, int frameDurationMs)
	{
		JsonNode described = StoryTellerAssetCatalog::describeAnimation(animationId, frameDurationMs);
		JsonNode play;
		play.setType(JsonNode::JsonType::DATA_STRUCT);
		if(!described["ok"].Bool())
			return described;
		play["ok"] = JsonNode(true);
		play["id"] = JsonNode(animationId);
		play["group"] = JsonNode(group);
		play["frameDurationMs"] = JsonNode(frameDurationMs);
		play["loop"] = JsonNode(true);
		JsonNode frames;
		frames.setType(JsonNode::JsonType::DATA_VECTOR);
		int frameCount = 0;
		for(const JsonNode & entry : described["groups"].Vector())
		{
			if(entry["id"].Integer() == group)
				frameCount = static_cast<int>(entry["frames"].Integer());
		}
		for(int frame = 0; frame < frameCount; ++frame)
		{
			JsonNode item;
			item.setType(JsonNode::JsonType::DATA_STRUCT);
			item["index"] = JsonNode(frame);
			item["durationMs"] = JsonNode(frameDurationMs);
			item["href"] = JsonNode("/animations/" + animationId + "/groups/" + std::to_string(group) + "/frames/" + std::to_string(frame) + ".png");
			frames.Vector().push_back(item);
		}
		play["frames"] = frames;
		play["canvasWidth"] = described["canvasWidth"];
		play["canvasHeight"] = described["canvasHeight"];
		return play;
	}
}

struct StoryTellerAssets::Impl : IHttpRequestListener
{
	std::unique_ptr<INetworkHandler> network;
	std::unique_ptr<IHttpServer> httpServer;
	std::thread worker;
	std::mutex requestMutex;
	std::atomic<bool> running{false};
	std::atomic<bool> stopping{false};
	int listenPort = 0;

	HttpResponse onHttpRequest(const HttpRequest & request) override
	{
		if(stopping.load())
			return errorResponse(503, "stopping");
		std::lock_guard<std::mutex> requestLock(requestMutex);
		if(stopping.load())
			return errorResponse(503, "stopping");
		if(request.method != "GET" && request.method != "HEAD")
			return errorResponse(405, "method_not_allowed");

		try
		{
			if(!ENGINE)
				return errorResponse(503, "engine_unavailable");
			std::scoped_lock engineLock(ENGINE->interfaceMutex);
			return handleLocked(request);
		}
		catch(const std::exception & e)
		{
			logGlobal->error("Story Teller assets: %s", e.what());
			return errorResponse(500, "internal_error");
		}
	}

	HttpResponse handleLocked(const HttpRequest & request)
	{
		const auto parts = splitPath(request.path);
		const int frameDurationMs = std::max(1, queryInt(request, "frameDurationMs", DEFAULT_FRAME_MS));
		const std::string blitMode = queryOr(request, "mode", "simple");
		const auto player = queryPlayer(request);

		if(parts.empty() || (parts.size() == 1 && parts[0] == "health"))
		{
			JsonNode node;
			node.setType(JsonNode::JsonType::DATA_STRUCT);
			node["ok"] = JsonNode(true);
			node["service"] = JsonNode("vcmi-assets");
			node["port"] = JsonNode(listenPort);
			return jsonResponse(200, node);
		}

		if(parts.size() == 1 && parts[0] == "index")
			return jsonResponse(200, StoryTellerAssetCatalog::buildIndex(queryOr(request, "kind", "all"), queryOr(request, "q", "")));

		if(parts.size() == 1 && parts[0] == "catalog")
			return jsonResponse(200, StoryTellerAssetCatalog::buildCatalog());

		if(parts.size() >= 2 && parts[0] == "images")
		{
			const std::string joined = joinParts(parts, 1, parts.size());
			const std::string imageId = stripSuffix(joined, ".png");
			if(joined.size() >= 4 && joined.substr(joined.size() - 4) == ".png")
			{
				auto png = StoryTellerAssetExport::exportImage(imageId, blitMode, player);
				if(!png)
					return errorResponse(404, "image_not_found");
				return binaryResponse("image/png", png->bytes);
			}
			JsonNode described = StoryTellerAssetCatalog::describeImage(imageId);
			return jsonResponse(described["ok"].Bool() ? 200 : 404, described);
		}

		if(parts.size() >= 2 && parts[0] == "animations")
		{
			size_t groupsAt = parts.size();
			for(size_t i = 1; i < parts.size(); ++i)
			{
				if(parts[i] == "groups")
				{
					groupsAt = i;
					break;
				}
			}
			const std::string animationId = joinParts(parts, 1, groupsAt);
			if(groupsAt == parts.size())
			{
				JsonNode described = StoryTellerAssetCatalog::describeAnimation(animationId, frameDurationMs);
				return jsonResponse(described["ok"].Bool() ? 200 : 404, described);
			}
			if(groupsAt + 1 >= parts.size())
				return errorResponse(404, "group_not_found");
			const int group = std::stoi(parts[groupsAt + 1]);
			if(groupsAt + 2 == parts.size())
			{
				JsonNode described = StoryTellerAssetCatalog::describeAnimation(animationId, frameDurationMs);
				if(!described["ok"].Bool())
					return jsonResponse(404, described);
				for(const JsonNode & entry : described["groups"].Vector())
				{
					if(entry["id"].Integer() == group)
						return jsonResponse(200, entry);
				}
				return errorResponse(404, "group_not_found");
			}
			if(groupsAt + 3 == parts.size() && parts[groupsAt + 2] == "play")
			{
				JsonNode play = playDescriptor(animationId, group, frameDurationMs);
				return jsonResponse(play["ok"].Bool() ? 200 : 404, play);
			}
			if(groupsAt + 4 == parts.size() && parts[groupsAt + 2] == "frames")
			{
				const int frame = std::stoi(stripSuffix(parts[groupsAt + 3], ".png"));
				auto png = StoryTellerAssetExport::exportAnimationFrame(animationId, group, frame, blitMode, player);
				if(!png)
					return errorResponse(404, "frame_not_found");
				return binaryResponse("image/png", png->bytes);
			}
		}

		if(parts.size() >= 2 && parts[0] == "raw")
		{
			std::string resource = parts[1];
			for(size_t i = 2; i < parts.size(); ++i)
				resource += "/" + parts[i];
			auto raw = StoryTellerAssetExport::exportRaw(resource);
			if(!raw)
				return errorResponse(404, "resource_not_found");
			return binaryResponse("application/octet-stream", *raw);
		}

		return errorResponse(404, "not_found");
	}
};

StoryTellerAssets & StoryTellerAssets::get()
{
	static StoryTellerAssets instance;
	return instance;
}

StoryTellerAssets::~StoryTellerAssets()
{
	stop();
}

bool StoryTellerAssets::isRunning() const
{
	return impl && impl->running.load();
}

int StoryTellerAssets::port() const
{
	return impl ? impl->listenPort : 0;
}

void StoryTellerAssets::start()
{
	if(impl && impl->running.load())
		return;
	const int chosenPort = parsePort();
	if(chosenPort == 0)
	{
		logGlobal->info("Story Teller assets: disabled");
		return;
	}

	impl = new Impl();
	impl->listenPort = chosenPort;
	impl->stopping = false;
	try
	{
		impl->network = INetworkHandler::createHandler();
		impl->httpServer = impl->network->createServerHTTP(*impl);
		HttpServerOptions options;
		options.readTimeout = std::chrono::milliseconds(5000);
		options.writeTimeout = std::chrono::milliseconds(30000);
		impl->httpServer->start(static_cast<uint16_t>(chosenPort), true, options);
		impl->running = true;
		impl->worker = std::thread([this]() { impl->network->run(); });
		logGlobal->info("Story Teller assets: listening on 127.0.0.1:%d", chosenPort);
	}
	catch(const std::exception & e)
	{
		logGlobal->error("Story Teller assets: failed to start on port %d: %s", chosenPort, e.what());
		stop();
	}
}

void StoryTellerAssets::stop()
{
	if(!impl)
		return;
	impl->stopping = true;
	impl->running = false;
	if(impl->httpServer)
		impl->httpServer->stop();
	if(impl->network)
		impl->network->stop();
	if(impl->worker.joinable())
		impl->worker.join();
	{
		std::lock_guard<std::mutex> requestLock(impl->requestMutex);
	}
	impl->httpServer.reset();
	impl->network.reset();
	delete impl;
	impl = nullptr;
}
