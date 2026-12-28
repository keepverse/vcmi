/*
 * StoryTellerGateway.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: client transport to the Story Teller bridge Engine Gateway.
 * Used for automatic managed-mode handshake and synchronous interaction resolutions.
 */
#pragma once

#include <string>
#include <vector>

struct StoryTellerGatewayOption
{
	std::string id;
	std::string label;
	std::string engine;
	std::string action;
	std::string paramsJson = "{}";
};

struct StoryTellerGatewayResolution
{
	bool ok = false;
	bool fallback = false;
	std::string requestId;
	std::string engine;
	std::string action;
	std::string optionId;
	std::string paramsJson = "{}";
	std::string reason;
	std::vector<StoryTellerGatewayOption> options;
};

struct StoryTellerGatewayHandshake
{
	bool ok = false;
	bool managed = false;
	bool rpgMode = false;
	bool contentMismatch = false;
	int protocolVersion = 0;
	std::string manifestDigest;
	std::string sessionId;
	std::string reason;
};

class StoryTellerGateway
{
public:
	static StoryTellerGateway & get();

	bool available() const;
	const std::string & sessionId() const;

	/// POST /rpg/handshake. A successful gateway response automatically enables managed mode.
	StoryTellerGatewayHandshake handshake(int timeoutMs = 1500);
	/// POST /rpg/interaction with an InteractionRequest JSON object; never throws.
	StoryTellerGatewayResolution resolve(const std::string & requestJson, int timeoutMs = 5000);

private:
	StoryTellerGateway();
	~StoryTellerGateway();
	StoryTellerGateway(const StoryTellerGateway &) = delete;
	StoryTellerGateway & operator=(const StoryTellerGateway &) = delete;

	struct Impl;
	std::unique_ptr<Impl> impl;
};
