/*
 * StoryTellerRpg.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: shared helpers for Story Teller RPG mode.
 */
#pragma once

#include <string>

struct StartInfo;

/// Structured resolution sent to VCMI by the universal Engine Gateway.
struct DLL_LINKAGE RpgResolution
{
	std::string requestId;
	std::string engine;
	std::string action;
	std::string optionId;
	std::string paramsJson = "{}";
	bool fallback = false;
	std::string reason;
};

/// True when the current game started in Story Teller RPG mode.
DLL_LINKAGE bool isRpgMode(const StartInfo * startInfo);

/// True when a live gateway handshake enabled managed mode for this game.
DLL_LINKAGE bool isRpgManaged(const StartInfo * startInfo);

/// Action allowlist shared with the bridge gateway contract.
DLL_LINKAGE bool isRpgActionAllowed(const std::string & kind, const std::string & action);
