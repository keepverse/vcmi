/*
 * StoryTellerWorldContent.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: static companion-mod manifest for the VCMI World Runtime API.
 */

#include "StdInc.h"
#include "StoryTellerWorldContent.h"

#include "../lib/StoryTellerWorldContract.h"

#include "../lib/logging/CLogger.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace
{
	std::string envString(const char * name)
	{
		const char * value = std::getenv(name);
		return value ? std::string(value) : std::string();
	}
}

bool StoryTellerWorldContentRegistry::loadFromEnvironment()
{
	entries.clear();
	manifestLoaded = false;
	digest.clear();

	const std::string manifestPath = envString("STORY_TELLER_WORLD_MANIFEST");
	const std::string explicitDigest = envString("STORY_TELLER_WORLD_MANIFEST_DIGEST");
	if (!manifestPath.empty())
	{
		if (!loadFromFile(manifestPath))
		{
			logGlobal->warn("Story Teller World: failed to load manifest %s", manifestPath);
			if (!explicitDigest.empty())
				digest = explicitDigest;
			return false;
		}
	}
	else if (!explicitDigest.empty())
	{
		digest = explicitDigest;
	}
	return manifestLoaded;
}

bool StoryTellerWorldContentRegistry::loadFromFile(const std::string & path)
{
	entries.clear();
	manifestLoaded = false;
	std::ifstream in(path, std::ios::binary);
	if (!in)
		return false;
	std::ostringstream buffer;
	buffer << in.rdbuf();
	const std::string text = buffer.str();
	try
	{
		JsonNode root(text.data(), text.size(), path);
		if (!root.isStruct() || !root["contentRefs"].isVector())
			return false;
		for (const JsonNode & entry : root["contentRefs"].Vector())
		{
			if (!entry.isStruct())
				continue;
			if (!entry["contentRef"].isString() || !entry["kind"].isString())
				continue;
			WorldContentEntry parsed;
			parsed.contentRef = entry["contentRef"].String();
			parsed.kind = entry["kind"].String();
			if (entry["creatureId"].isNumber())
				parsed.creatureId = static_cast<int>(entry["creatureId"].Integer());
			if (entry["creatureIdentifier"].isString())
				parsed.creatureIdentifier = entry["creatureIdentifier"].String();
			if (entry["mapObjectId"].isNumber())
				parsed.mapObjectId = static_cast<int>(entry["mapObjectId"].Integer());
			if (entry["subTypeId"].isNumber())
				parsed.subTypeId = static_cast<int>(entry["subTypeId"].Integer());
			if (entry["rpgItem"].isBool())
				parsed.rpgItem = entry["rpgItem"].Bool();
			if (!parsed.contentRef.empty())
				entries[parsed.contentRef] = parsed;
		}
		const std::string computedDigest = "fnv1a64:" + StoryTellerWorld::fnv1a64Hex(text);
		const std::string envDigest = envString("STORY_TELLER_WORLD_MANIFEST_DIGEST");
		if(!envDigest.empty() && envDigest != computedDigest)
			logGlobal->warn("Story Teller World: STORY_TELLER_WORLD_MANIFEST_DIGEST does not match manifest file; using computed digest");
		digest = computedDigest;
		manifestLoaded = true;
		return true;
	}
	catch (const std::exception & e)
	{
		logGlobal->warn("Story Teller World: manifest parse error: %s", e.what());
		return false;
	}
}

bool StoryTellerWorldContentRegistry::resolve(const std::string & contentRef, WorldContentEntry & out) const
{
	auto it = entries.find(contentRef);
	if (it == entries.end())
		return false;
	out = it->second;
	return true;
}
