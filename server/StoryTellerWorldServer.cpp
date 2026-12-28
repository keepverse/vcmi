/*
 * StoryTellerWorldServer.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: server-side VCMI World Runtime API.
 */

#include "StdInc.h"
#include "StoryTellerWorldServer.h"

#include "CGameHandler.h"
#include "CVCMIServer.h"
#include "StoryTellerRpg.h"
#include "StoryTellerWorldOps.h"
#include "StoryTellerWorldSnapshot.h"
#include "activities/ActivityProcessor.h"

#include "../lib/CPlayerState.h"
#include "../lib/StartInfo.h"
#include "../lib/StoryTellerRpg.h"
#include "../lib/gameState/CGameState.h"
#include "../lib/json/JsonNode.h"
#include "../lib/logging/CLogger.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace
{
	std::string envString(const char * name)
	{
		const char * value = std::getenv(name);
		return value ? std::string(value) : std::string();
	}

	bool parseUnsignedInt(const std::string & text, int64_t & out)
	{
		if (text.empty())
			return false;
		for (char c : text)
			if (c < '0' || c > '9')
				return false;
		try
		{
			const long long value = std::stoll(text);
			if (value < 0)
				return false;
			out = value;
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	bool jsonInt(const JsonNode & node, int64_t & out)
	{
		if (!node.isNumber())
			return false;
		const double value = node.Float();
		if (value != static_cast<double>(static_cast<int64_t>(value)))
			return false;
		out = node.Integer();
		return true;
	}

	std::string lower(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}
}

StoryTellerWorldApi::StoryTellerWorldApi(CVCMIServer & server) : server(server)
{
}

StoryTellerWorldApi::~StoryTellerWorldApi()
{
	stop();
}

bool StoryTellerWorldApi::start(INetworkHandler & networkHandler)
{
	if (httpServer)
		return true;
	const std::string portText = envString("STORY_TELLER_WORLD_PORT");
	playerToken = envString("STORY_TELLER_WORLD_TOKEN");
	simToken = envString("STORY_TELLER_WORLD_SIM_TOKEN");
	int64_t parsedPort = 0;
	if (portText.empty() || !parseUnsignedInt(portText, parsedPort) || parsedPort <= 0 || parsedPort > 65535)
		return false;
	if (playerToken.empty())
	{
		logGlobal->warn("Story Teller World: STORY_TELLER_WORLD_PORT is set but STORY_TELLER_WORLD_TOKEN is missing; API disabled");
		return false;
	}
	content.loadFromEnvironment();
	manifestDigest = content.manifestDigest();
	if (manifestDigest.empty())
		manifestDigest = envString("STORY_TELLER_WORLD_MANIFEST_DIGEST");
	HttpServerOptions options;
	options.maxBodyBytes = StoryTellerWorld::MAX_BODY_BYTES;
	options.maxHeaderBytes = StoryTellerWorld::MAX_HEADER_BYTES;
	options.readTimeout = std::chrono::milliseconds(5000);
	options.writeTimeout = std::chrono::milliseconds(5000);
	try
	{
		auto created = networkHandler.createServerHTTP(*this);
		created->start(static_cast<uint16_t>(parsedPort), true, options);
		httpServer = std::move(created);
	}
	catch (const std::exception & e)
	{
		logGlobal->error("Story Teller World: failed to start API on port %s: %s", portText, e.what());
		httpServer.reset();
		return false;
	}
	logGlobal->info("Story Teller World: API listening on 127.0.0.1:%d", static_cast<int>(parsedPort));
	return true;
}

void StoryTellerWorldApi::stop()
{
	if (httpServer)
	{
		httpServer->stop();
		httpServer.reset();
	}
}

void StoryTellerWorldApi::resetForGame()
{
	revision = 0;
	nextSeq = 1;
	outbox.clear();
	outboxDegraded = false;
	pendingCaptures.clear();
	idempotency.clear();
	idempotencyOrder.clear();
}

void StoryTellerWorldApi::onGameStarted()
{
	resetForGame();
}

void StoryTellerWorldApi::onGameEnded()
{
	resetForGame();
}

std::string StoryTellerWorldApi::sessionState() const
{
	if (!server.gh || server.getState() != EServerState::GAMEPLAY)
		return "not_ready";
	const StartInfo * si = server.gh->gameState().getStartInfo();
	if (!si || !isRpgManaged(si))
		return "not_managed";
	return "ready";
}

bool StoryTellerWorldApi::gameReady() const
{
	return sessionState() == "ready";
}

bool StoryTellerWorldApi::gameManaged() const
{
	return sessionState() == "not_managed";
}

int StoryTellerWorldApi::tokenScope(const HttpRequest & request) const
{
	auto it = request.headers.find("authorization");
	if (it == request.headers.end())
		return 0;
	const std::string & header = it->second;
	const std::string prefix = "Bearer ";
	if (header.size() <= prefix.size() || header.compare(0, prefix.size(), prefix) != 0)
		return 0;
	const std::string token = header.substr(prefix.size());
	if (!playerToken.empty() && StoryTellerWorld::constantTimeEquals(token, playerToken))
		return 1;
	if (!simToken.empty() && StoryTellerWorld::constantTimeEquals(token, simToken))
		return 2;
	return 0;
}

HttpResponse StoryTellerWorldApi::jsonResponse(int status, const JsonNode & body) const
{
	HttpResponse response;
	response.status = status;
	response.contentType = "application/json";
	response.body = body.toCompactString();
	response.headers["cache-control"] = "no-store";
	return response;
}

HttpResponse StoryTellerWorldApi::errorResponse(int status, const std::string & code, const std::string & message, const JsonNode & details, bool resyncRequired) const
{
	return jsonResponse(status, StoryTellerWorld::makeErrorEnvelope(code, message, details, resyncRequired));
}

HttpResponse StoryTellerWorldApi::onHttpRequest(const HttpRequest & request)
{
	if (request.path == "/world/health")
	{
		if (request.method != "GET")
			return errorResponse(405, "method_not_allowed", "Only GET is allowed for /world/health");
		return handleHealth(request);
	}
	if (request.path == "/world/snapshot")
	{
		if (request.method != "GET")
			return errorResponse(405, "method_not_allowed", "Only GET is allowed for /world/snapshot");
		return handleSnapshot(request);
	}
	if (request.path == "/world/events")
	{
		if (request.method != "GET")
			return errorResponse(405, "method_not_allowed", "Only GET is allowed for /world/events");
		return handleEvents(request);
	}
	if (request.path == "/world/apply")
	{
		if (request.method != "POST")
			return errorResponse(405, "method_not_allowed", "Only POST is allowed for /world/apply");
		return handleApply(request);
	}
	return errorResponse(404, "not_found", "Unknown World API path");
}

HttpResponse StoryTellerWorldApi::handleHealth(const HttpRequest & request) const
{
	if (tokenScope(request) == 0)
		return errorResponse(401, "unauthorized", "Missing or invalid Bearer token");
	JsonNode body = StoryTellerWorld::makeObject();
	body["ok"] = JsonNode(true);
	body["protocolVersion"] = JsonNode(StoryTellerWorld::PROTOCOL_VERSION);
	body["manifestDigest"] = JsonNode(manifestDigest);
	body["state"] = JsonNode(sessionState());
	body["revision"] = JsonNode(revision);
	body["lastEventSeq"] = JsonNode(nextSeq - 1);
	return jsonResponse(200, body);
}

bool StoryTellerWorldApi::validatePlayerNumber(int playerNumber) const
{
	if (playerNumber < 0 || !server.gh)
		return false;
	const PlayerColor color(playerNumber);
	if (!color.isValidPlayer())
		return false;
	return server.gh->gameState().players.find(color) != server.gh->gameState().players.end();
}

bool StoryTellerWorldApi::validateViewQuery(const HttpRequest & request, int scope, bool & simulationView, int & playerNumber, HttpResponse & error) const
{
	auto viewIt = request.query.find("view");
	std::string view = viewIt == request.query.end() ? "player" : viewIt->second;
	if (view != "player" && view != "simulation")
	{
		error = errorResponse(400, "invalid_request", "view must be \"player\" or \"simulation\"");
		return false;
	}
	simulationView = view == "simulation";
	if (simulationView)
	{
		if (scope != 2)
		{
			error = errorResponse(403, "forbidden_scope", "view=simulation requires the simulation token");
			return false;
		}
		playerNumber = -1;
		return true;
	}
	if (scope != 1 && scope != 2)
	{
		error = errorResponse(401, "unauthorized", "Missing or invalid Bearer token");
		return false;
	}
	auto playerIt = request.query.find("player");
	int64_t parsedPlayer = -1;
	if (playerIt == request.query.end() || !parseUnsignedInt(playerIt->second, parsedPlayer) || parsedPlayer > 32767)
	{
		error = errorResponse(400, "invalid_player", "player query parameter is required for view=player");
		return false;
	}
	playerNumber = static_cast<int>(parsedPlayer);
	if (!validatePlayerNumber(playerNumber))
	{
		error = errorResponse(400, "invalid_player", "player is not a valid player in this game");
		return false;
	}
	return true;
}

HttpResponse StoryTellerWorldApi::handleSnapshot(const HttpRequest & request)
{
	const int scope = tokenScope(request);
	if (scope == 0)
		return errorResponse(401, "unauthorized", "Missing or invalid Bearer token");
	const std::string state = sessionState();
	if (state != "ready")
		return errorResponse(409, state, state == "not_managed" ? "Session is not a managed RPG session" : "Game is not ready");
	bool simulationView = false;
	int playerNumber = -1;
	HttpResponse error;
	if (!validateViewQuery(request, scope, simulationView, playerNumber, error))
		return error;
	StoryTellerWorldSnapshotContext context;
	context.protocolVersion = StoryTellerWorld::PROTOCOL_VERSION;
	context.manifestDigest = manifestDigest;
	context.revision = revision;
	context.lastEventSeq = nextSeq - 1;
	JsonNode snapshot = buildStoryTellerWorldSnapshot(server, content, context, simulationView ? "simulation" : "player", playerNumber);
	outboxDegraded = false;
	return jsonResponse(200, snapshot);
}

JsonNode StoryTellerWorldApi::filteredEventJson(const OutboxEvent & event, bool simulationView, int playerNumber) const
{
	if (simulationView || event.allVisible)
		return event.event;
	if (std::find(event.visiblePlayers.begin(), event.visiblePlayers.end(), playerNumber) != event.visiblePlayers.end())
		return event.event;
	return JsonNode();
}

HttpResponse StoryTellerWorldApi::handleEvents(const HttpRequest & request) const
{
	const int scope = tokenScope(request);
	if (scope == 0)
		return errorResponse(401, "unauthorized", "Missing or invalid Bearer token");
	const std::string state = sessionState();
	if (state != "ready")
		return errorResponse(409, state, state == "not_managed" ? "Session is not a managed RPG session" : "Game is not ready");
	bool simulationView = false;
	int playerNumber = -1;
	HttpResponse error;
	if (!validateViewQuery(request, scope, simulationView, playerNumber, error))
		return error;
	int64_t after = 0;
	auto afterIt = request.query.find("after");
	if (afterIt != request.query.end() && !parseUnsignedInt(afterIt->second, after))
		return errorResponse(400, "invalid_request", "after must be a non-negative integer");
	if (outboxDegraded)
	{
		JsonNode details = StoryTellerWorld::makeObject();
		details["reason"] = JsonNode("outbox_degraded");
		details["lastEventSeq"] = JsonNode(nextSeq - 1);
		return errorResponse(409, "resync_required", "Event outbox requires a snapshot resync", details, true);
	}
	const int64_t latestSeq = nextSeq - 1;
	if (after > latestSeq)
	{
		JsonNode details = StoryTellerWorld::makeObject();
		details["lastEventSeq"] = JsonNode(latestSeq);
		return errorResponse(409, "resync_required", "Cursor is ahead of the current event stream", details, true);
	}
	const int64_t earliestAvailable = outbox.empty() ? latestSeq : outbox.front().seq;
	if (after < earliestAvailable - 1)
	{
		JsonNode details = StoryTellerWorld::makeObject();
		details["oldestEventSeq"] = JsonNode(earliestAvailable);
		details["lastEventSeq"] = JsonNode(latestSeq);
		return errorResponse(409, "resync_required", "Cursor is older than the retained event history", details, true);
	}
	JsonNode events = StoryTellerWorld::makeArray();
	for (const OutboxEvent & event : outbox)
	{
		if (event.seq <= after)
			continue;
		JsonNode node = filteredEventJson(event, simulationView, playerNumber);
		if (!node.isNull())
			events.Vector().push_back(node);
	}
	JsonNode body = StoryTellerWorld::makeObject();
	body["ok"] = JsonNode(true);
	body["events"] = events;
	body["lastEventSeq"] = JsonNode(latestSeq);
	return jsonResponse(200, body);
}

JsonNode StoryTellerWorldApi::parseJsonBody(const HttpRequest & request, bool & ok, HttpResponse & error) const
{
	ok = false;
	if (request.body.empty())
	{
		error = errorResponse(400, "invalid_json", "Request body must be a JSON object");
		return JsonNode();
	}
	try
	{
		if (!StoryTellerWorld::isValidJson(request.body))
		{
			error = errorResponse(400, "invalid_json", "Request body is not valid JSON");
			return JsonNode();
		}
		JsonNode node(request.body.data(), request.body.size(), "world-apply");
		if (!node.isStruct())
		{
			error = errorResponse(400, "invalid_json", "Request body must be a JSON object");
			return JsonNode();
		}
		ok = true;
		return node;
	}
	catch (const std::exception & e)
	{
		error = errorResponse(400, "invalid_json", std::string("Invalid JSON body: ") + e.what());
		return JsonNode();
	}
}

HttpResponse StoryTellerWorldApi::handleApply(const HttpRequest & request)
{
	const int scope = tokenScope(request);
	if (scope == 0)
		return errorResponse(401, "unauthorized", "Missing or invalid Bearer token");
	if (scope != 1)
		return errorResponse(403, "forbidden_scope", "The simulation token is read-only; /world/apply requires the player/bridge token");
	auto contentTypeIt = request.headers.find("content-type");
	const std::string contentType = contentTypeIt == request.headers.end() ? "" : lower(contentTypeIt->second);
	if (contentType.rfind("application/json", 0) != 0)
		return errorResponse(415, "unsupported_media_type", "Content-Type must be application/json");
	const std::string state = sessionState();
	if (state != "ready")
		return errorResponse(409, state, state == "not_managed" ? "Session is not a managed RPG session" : "Game is not ready");
	bool parsedOk = false;
	HttpResponse parseError;
	JsonNode raw = parseJsonBody(request, parsedOk, parseError);
	if (!parsedOk)
		return parseError;
	for (const auto & [key, value] : raw.Struct())
	{
		if (key != "requestId" && key != "protocolVersion" && key != "expectedRevision" && key != "ops")
			return jsonResponse(200, StoryTellerWorld::makeRefusalResult("invalid_field", "Unsupported field \"" + key + "\""));
	}
	if (!raw["requestId"].isString() || raw["requestId"].String().empty())
		return jsonResponse(200, StoryTellerWorld::makeRefusalResult("invalid_request", "requestId must be a non-empty string"));
	int64_t protocolVersion = 0;
	if (!jsonInt(raw["protocolVersion"], protocolVersion))
		return errorResponse(400, "invalid_request", "protocolVersion is required");
	if (protocolVersion != StoryTellerWorld::PROTOCOL_VERSION)
	{
		JsonNode details = StoryTellerWorld::makeObject();
		details["expected"] = JsonNode(StoryTellerWorld::PROTOCOL_VERSION);
		details["received"] = JsonNode(protocolVersion);
		return errorResponse(409, "protocol_mismatch", "Protocol version mismatch", details);
	}
	if (!raw["ops"].isVector() || raw["ops"].Vector().empty() || raw["ops"].Vector().size() > StoryTellerWorld::MAX_BATCH_OPS)
		return jsonResponse(200, StoryTellerWorld::makeRefusalResult("invalid_request", "ops must be a non-empty array within the batch limit"));
	const std::string requestId = raw["requestId"].String();
	JsonNode canon = StoryTellerWorld::makeObject();
	canon["protocolVersion"] = JsonNode(StoryTellerWorld::PROTOCOL_VERSION);
	canon["ops"] = raw["ops"];
	const std::string fingerprint = "fnv1a64:" + StoryTellerWorld::fnv1a64Hex(canon.toCompactString());
	auto idemIt = idempotency.find(requestId);
	if (idemIt != idempotency.end())
	{
		if (idemIt->second.fingerprint != fingerprint)
			return jsonResponse(200, StoryTellerWorld::makeRefusalResult("idempotency_conflict", "requestId was already used with a different operation batch"));
		JsonNode replay = idemIt->second.response;
		replay["status"] = JsonNode("replayed");
		return jsonResponse(200, replay);
	}
	if (raw.Struct().find("expectedRevision") != raw.Struct().end())
	{
		int64_t expectedRevision = 0;
		if (!jsonInt(raw["expectedRevision"], expectedRevision) || expectedRevision < 0)
			return jsonResponse(200, StoryTellerWorld::makeRefusalResult("invalid_field", "expectedRevision must be a non-negative integer"));
		if (expectedRevision != revision)
		{
			JsonNode details = StoryTellerWorld::makeObject();
			details["currentRevision"] = JsonNode(revision);
			details["expectedRevision"] = JsonNode(expectedRevision);
			return jsonResponse(200, StoryTellerWorld::makeRefusalResult("revision_conflict", "expectedRevision does not match the current world revision", details));
		}
	}
	auto gh = server.gh;
	if (!gh)
		return errorResponse(409, "not_ready", "Game is not ready");
	const CGameState & gs = gh->gameState();
	bool busy = !gs.currentBattles.empty();
	for (int i = 0; i < PlayerColor::PLAYER_LIMIT_I && !busy; ++i)
		if (gh->activities->topActivity(PlayerColor(i)))
			busy = true;
	if (busy)
		return jsonResponse(200, StoryTellerWorld::makeRefusalResult("world_busy", "World mutations are refused while a battle or blocking activity is active"));
	StoryTellerWorldOps ops(*this);
	JsonNode refusal;
	if (!ops.validateBatch(raw["ops"], refusal))
		return jsonResponse(200, refusal);
	const int64_t startSeq = nextSeq - 1;
	JsonNode results = StoryTellerWorld::makeArray();
	StoryTellerWorldOpError applyError;
	if (!ops.applyBatch(raw["ops"], results, applyError))
	{
		outboxDegraded = true;
		return errorResponse(500, "apply_failed", applyError.message.empty() ? "Failed to apply world patch" : applyError.message, applyError.details, true);
	}
	JsonNode response = StoryTellerWorld::makeObject();
	response["ok"] = JsonNode(true);
	response["status"] = JsonNode("committed");
	JsonNode receipt = StoryTellerWorld::makeObject();
	receipt["receiptId"] = JsonNode("world:" + requestId);
	receipt["requestId"] = JsonNode(requestId);
	receipt["fingerprint"] = JsonNode(fingerprint);
	receipt["revision"] = JsonNode(revision);
	response["receipt"] = receipt;
	response["revision"] = JsonNode(revision);
	response["results"] = results;
	JsonNode events = StoryTellerWorld::makeArray();
	for (const OutboxEvent & event : outbox)
		if (event.seq > startSeq)
			events.Vector().push_back(event.event);
	response["events"] = events;
	idempotency[requestId] = {fingerprint, response};
	idempotencyOrder.push_back(requestId);
	while (idempotencyOrder.size() > StoryTellerWorld::IDEMPOTENCY_CAPACITY)
	{
		const std::string old = idempotencyOrder.front();
		idempotencyOrder.pop_front();
		idempotency.erase(old);
	}
	return jsonResponse(200, response);
}
