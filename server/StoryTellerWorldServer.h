/*
 * StoryTellerWorldServer.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: server-side VCMI World Runtime API.
 */
#pragma once

#include "StoryTellerWorldContent.h"
#include "../lib/StoryTellerWorldContract.h"
#include "../lib/json/JsonNode.h"
#include "../lib/network/NetworkInterface.h"

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

class CVCMIServer;
struct CPackForClient;

class StoryTellerWorldApi final : public IHttpRequestListener
{
public:
	explicit StoryTellerWorldApi(CVCMIServer & server);
	~StoryTellerWorldApi() override;

	bool start(INetworkHandler & networkHandler);
	void stop();
	bool isEnabled() const { return httpServer != nullptr; }

	HttpResponse onHttpRequest(const HttpRequest & request) override;

	void onGameStarted();
	void onGameEnded();

	void beforeApply(CPackForClient & pack);
	void afterApply(CPackForClient & pack);
	void afterApplyFailed(CPackForClient & pack);

	void noteInteractionOpened(int player, const std::string & kind);
	void noteInteractionAnswered(int player, const std::string & kind, const std::string & action);

	CVCMIServer & serverRef() { return server; }
	const CVCMIServer & serverRef() const { return server; }
	StoryTellerWorldContentRegistry & contentRegistry() { return content; }
	const StoryTellerWorldContentRegistry & contentRegistry() const { return content; }
	int64_t currentRevision() const { return revision; }
	int64_t lastEventSeq() const { return nextSeq - 1; }

	void publishEvent(const std::string & type, const JsonNode & payload, const std::vector<int> & visiblePlayers, bool allVisible);

	struct PendingCapture
	{
		bool hasEvent = false;
		std::string eventType;
		JsonNode payload;
		std::vector<int> visiblePlayers;
		bool allVisible = true;
		bool capturePreState = false;
		std::string preObjectKey;
		std::string preInstanceName;
		std::string preKind;
		std::string preTypeName;
		std::string preSubTypeName;
		int preTypeId = -1;
		int preSubTypeId = -1;
		int preOwner = -1;
		int preX = 0, preY = 0, preZ = 0;
		int preStack = 0;
	};

private:
	struct OutboxEvent
	{
		int64_t seq = 0;
		int64_t revision = 0;
		JsonNode event;
		std::vector<int> visiblePlayers;
		bool allVisible = true;
	};

	CVCMIServer & server;
	StoryTellerWorldContentRegistry content;
	std::unique_ptr<IHttpServer> httpServer;
	bool enabled = false;
	std::string playerToken;
	std::string simToken;
	std::string manifestDigest;
	int64_t revision = 0;
	int64_t nextSeq = 1;
	std::vector<OutboxEvent> outbox;
	bool outboxDegraded = false;
	std::vector<PendingCapture> pendingCaptures;
	struct IdempotencyEntry
	{
		std::string fingerprint;
		JsonNode response;
	};
	std::map<std::string, IdempotencyEntry> idempotency;
	std::deque<std::string> idempotencyOrder;

	std::string sessionState() const;
	bool gameReady() const;
	bool gameManaged() const;
	HttpResponse errorResponse(int status, const std::string & code, const std::string & message, const JsonNode & details = JsonNode(), bool resyncRequired = false) const;
	HttpResponse jsonResponse(int status, const JsonNode & body) const;
	int tokenScope(const HttpRequest & request) const; // 0 none, 1 player/bridge, 2 simulation (read-only)
	HttpResponse handleHealth(const HttpRequest & request) const;
	HttpResponse handleSnapshot(const HttpRequest & request);
	HttpResponse handleEvents(const HttpRequest & request) const;
	HttpResponse handleApply(const HttpRequest & request);

	bool validateViewQuery(const HttpRequest & request, int scope, bool & simulationView, int & playerNumber, HttpResponse & error) const;
	bool validatePlayerNumber(int playerNumber) const;
	void resetForGame();
	JsonNode filteredEventJson(const OutboxEvent & event, bool simulationView, int playerNumber) const;
	JsonNode parseJsonBody(const HttpRequest & request, bool & ok, HttpResponse & error) const;
	void captureBeforeApply(CPackForClient & pack, PendingCapture & capture);
	void buildAfterApplyEvent(CPackForClient & pack, PendingCapture & capture);
	void pushOutboxEvent(int64_t eventRevision, const std::string & type, const JsonNode & payload, const std::vector<int> & visiblePlayers, bool allVisible);
};
