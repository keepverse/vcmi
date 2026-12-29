/*
 * StoryTellerWorldContent.h, part of VCMI engine
 *
 * Dynamic Story Studio fork: static companion-mod manifest for the VCMI World Runtime API.
 */
#pragma once

#include <map>
#include <string>

struct WorldContentEntry
{
	std::string contentRef;
	std::string kind; // "monster" | "creature" | "object"
	int creatureId = -1;
	std::string creatureIdentifier; // mod-scoped VCMI creature id, e.g. dss-world:dssCritter
	int mapObjectId = -1;
	int subTypeId = 0;
	/// Story Teller (ADR-0046): artifact object marked to route its pickup into the RPG inventory.
	bool rpgItem = false;
};

class StoryTellerWorldContentRegistry
{
public:
	bool loadFromEnvironment();
	bool loadFromFile(const std::string & path);
	bool loaded() const { return manifestLoaded; }
	const std::string & manifestDigest() const { return digest; }
	bool resolve(const std::string & contentRef, WorldContentEntry & out) const;

private:
	std::map<std::string, WorldContentEntry> entries;
	std::string digest;
	bool manifestLoaded = false;
};
