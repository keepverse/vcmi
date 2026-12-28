/*
 * StoryTellerWorldSnapshot.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: read-only world snapshot projection for the VCMI World Runtime API.
 */
#pragma once

#include "../lib/json/JsonNode.h"

#include <string>

class CVCMIServer;
class StoryTellerWorldContentRegistry;

struct StoryTellerWorldSnapshotContext
{
	int protocolVersion = 1;
	std::string manifestDigest;
	int64_t revision = 0;
	int64_t lastEventSeq = 0;
};

JsonNode buildStoryTellerWorldSnapshot(
	CVCMIServer & server,
	const StoryTellerWorldContentRegistry & content,
	const StoryTellerWorldSnapshotContext & context,
	const std::string & view,
	int playerNumber);
