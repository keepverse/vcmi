/*
 * StoryTellerWorldContract.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: shared constants/helpers for the VCMI World Runtime API.
 */

#include "StdInc.h"
#include "StoryTellerWorldContract.h"

#include <iomanip>
#include <sstream>

namespace StoryTellerWorld
{
	namespace
	{
		bool isAsciiLetter(char c)
		{
			return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
		}
		bool isAsciiDigit(char c)
		{
			return c >= '0' && c <= '9';
		}
		bool isStoryIdChar(char c)
		{
			return isAsciiLetter(c) || isAsciiDigit(c) || c == '-';
		}
		bool isDigits(const std::string & value)
		{
			if (value.empty())
				return false;
			for (char c : value)
				if (!isAsciiDigit(c))
					return false;
			return true;
		}
	}

	bool isValidStoryId(const std::string & value)
	{
		if (value.empty() || value.size() > 64)
			return false;
		for (char c : value)
			if (!isStoryIdChar(c))
				return false;
		return true;
	}

	std::string storyIdFromInstanceName(const std::string & instanceName)
	{
		if (instanceName.rfind("dss_", 0) != 0)
			return {};
		const size_t last = instanceName.find_last_of('_');
		if (last == std::string::npos || last <= 4)
			return {};
		const std::string storyId = instanceName.substr(4, last - 4);
		const std::string suffix = instanceName.substr(last + 1);
		if (!isValidStoryId(storyId) || !isDigits(suffix))
			return {};
		return storyId;
	}

	std::string objectKeyFromInstanceName(const std::string & instanceName)
	{
		const std::string storyId = storyIdFromInstanceName(instanceName);
		if (!storyId.empty())
			return storyId;
		return "vcmi:" + instanceName;
	}

	std::string instanceNameFromObjectKey(const std::string & objectKey)
	{
		if (objectKey.rfind("vcmi:", 0) == 0)
			return objectKey.substr(5);
		return {};
	}

	std::string makeStoryInstanceName(const std::string & storyId, const std::string & uidSuffix)
	{
		return "dss_" + storyId + "_" + uidSuffix;
	}

	std::string uidSuffixFromInstanceName(const std::string & instanceName)
	{
		const size_t last = instanceName.find_last_of('_');
		if (last == std::string::npos || last + 1 >= instanceName.size())
			return {};
		const std::string suffix = instanceName.substr(last + 1);
		return isDigits(suffix) ? suffix : std::string();
	}

	bool terrainIdFromName(const std::string & name, TerrainId & out)
	{
		if (name == "dirt") out = TerrainId(ETerrainId::DIRT);
		else if (name == "sand") out = TerrainId(ETerrainId::SAND);
		else if (name == "grass") out = TerrainId(ETerrainId::GRASS);
		else if (name == "snow") out = TerrainId(ETerrainId::SNOW);
		else if (name == "swamp") out = TerrainId(ETerrainId::SWAMP);
		else if (name == "rough") out = TerrainId(ETerrainId::ROUGH);
		else if (name == "subterranean") out = TerrainId(ETerrainId::SUBTERRANEAN);
		else if (name == "lava") out = TerrainId(ETerrainId::LAVA);
		else if (name == "water") out = TerrainId(ETerrainId::WATER);
		else if (name == "rock") out = TerrainId(ETerrainId::ROCK);
		else return false;
		return true;
	}

	const char * terrainName(TerrainId id)
	{
		switch (id.getNum())
		{
			case ETerrainId::DIRT: return "dirt";
			case ETerrainId::SAND: return "sand";
			case ETerrainId::GRASS: return "grass";
			case ETerrainId::SNOW: return "snow";
			case ETerrainId::SWAMP: return "swamp";
			case ETerrainId::ROUGH: return "rough";
			case ETerrainId::SUBTERRANEAN: return "subterranean";
			case ETerrainId::LAVA: return "lava";
			case ETerrainId::WATER: return "water";
			case ETerrainId::ROCK: return "rock";
			default: return "unknown";
		}
	}

	bool roadIdFromName(const std::string & name, RoadId & out)
	{
		if (name == "none") out = RoadId(Road::NO_ROAD);
		else if (name == "dirt") out = RoadId(Road::DIRT_ROAD);
		else if (name == "gravel") out = RoadId(Road::GRAVEL_ROAD);
		else if (name == "cobblestone") out = RoadId(Road::COBBLESTONE_ROAD);
		else return false;
		return true;
	}

	const char * roadName(RoadId id)
	{
		if (id == Road::NO_ROAD) return "none";
		if (id == Road::DIRT_ROAD) return "dirt";
		if (id == Road::GRAVEL_ROAD) return "gravel";
		if (id == Road::COBBLESTONE_ROAD) return "cobblestone";
		return "unknown";
	}

	bool riverIdFromName(const std::string & name, RiverId & out)
	{
		if (name == "none") out = RiverId(River::NO_RIVER);
		else if (name == "water") out = RiverId(River::WATER_RIVER);
		else if (name == "ice") out = RiverId(River::ICY_RIVER);
		else if (name == "mud") out = RiverId(River::MUD_RIVER);
		else if (name == "lava") out = RiverId(River::LAVA_RIVER);
		else return false;
		return true;
	}

	const char * riverName(RiverId id)
	{
		if (id == River::NO_RIVER) return "none";
		if (id == River::WATER_RIVER) return "water";
		if (id == River::ICY_RIVER) return "ice";
		if (id == River::MUD_RIVER) return "mud";
		if (id == River::LAVA_RIVER) return "lava";
		return "unknown";
	}

	bool constantTimeEquals(const std::string & a, const std::string & b)
	{
		if (a.size() != b.size())
			return false;
		unsigned char diff = 0;
		for (size_t i = 0; i < a.size(); ++i)
			diff |= static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]);
		return diff == 0;
	}

	std::string fnv1a64Hex(const std::string & data)
	{
		uint64_t hash = 1469598103934665603ULL;
		for (unsigned char c : data)
		{
			hash ^= c;
			hash *= 1099511628211ULL;
		}
		std::ostringstream out;
		out << std::hex << std::setfill('0') << std::setw(16) << hash;
		return out.str();
	}

	JsonNode makeObject()
	{
		return JsonNode(JsonMap{});
	}

	JsonNode makeArray()
	{
		JsonNode node;
		node.Vector();
		return node;
	}

	JsonNode makeErrorEnvelope(const std::string & code, const std::string & message, const JsonNode & details, bool resyncRequired)
	{
		JsonNode root = makeObject();
		root["ok"] = JsonNode(false);
		JsonNode error = makeObject();
		error["code"] = JsonNode(code);
		error["message"] = JsonNode(message);
		if (!details.isNull())
			error["details"] = details;
		root["error"] = error;
		if (resyncRequired)
			root["resyncRequired"] = JsonNode(true);
		return root;
	}

	JsonNode makeRefusalResult(const std::string & code, const std::string & message, const JsonNode & details)
	{
		JsonNode root = makeObject();
		root["ok"] = JsonNode(false);
		root["status"] = JsonNode("refused");
		JsonNode refusal = makeObject();
		refusal["code"] = JsonNode(code);
		refusal["message"] = JsonNode(message);
		if (!details.isNull())
			refusal["details"] = details;
		root["refusal"] = refusal;
		return root;
	}

	std::string compactJson(const JsonNode & node)
	{
		return node.toCompactString();
	}

	namespace
	{
		struct JsonSyntaxParser
		{
			const std::string & text;
			size_t pos = 0;

			void skipWs()
			{
				while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n'))
					++pos;
			}

			bool parseString()
			{
				if (pos >= text.size() || text[pos] != '"')
					return false;
				++pos;
				while (pos < text.size())
				{
					const unsigned char c = static_cast<unsigned char>(text[pos++]);
					if (c == '"')
						return true;
					if (c < 0x20)
						return false;
					if (c == '\\')
					{
						if (pos >= text.size())
							return false;
						const char esc = text[pos++];
						if (esc == '"' || esc == '\\' || esc == '/' || esc == 'b' || esc == 'f' || esc == 'n' || esc == 'r' || esc == 't')
							continue;
						if (esc != 'u' || pos + 4 > text.size())
							return false;
						for (int i = 0; i < 4; ++i)
						{
							const char h = text[pos++];
							if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F')))
								return false;
						}
					}
				}
				return false;
			}

			bool parseNumber()
			{
				const size_t start = pos;
				if (pos < text.size() && text[pos] == '-')
					++pos;
				if (pos >= text.size() || text[pos] < '0' || text[pos] > '9')
					return false;
				if (text[pos] == '0')
					++pos;
				else
					while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9')
						++pos;
				if (pos < text.size() && text[pos] == '.')
				{
					++pos;
					if (pos >= text.size() || text[pos] < '0' || text[pos] > '9')
						return false;
					while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9')
						++pos;
				}
				if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E'))
				{
					++pos;
					if (pos < text.size() && (text[pos] == '+' || text[pos] == '-'))
						++pos;
					if (pos >= text.size() || text[pos] < '0' || text[pos] > '9')
						return false;
					while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9')
						++pos;
				}
				return pos > start;
			}

			bool parseValue(int depth)
			{
				if (depth > 64)
					return false;
				skipWs();
				if (pos >= text.size())
					return false;
				const char c = text[pos];
				if (c == '"')
					return parseString();
				if (c == '{')
				{
					++pos;
					skipWs();
					if (pos < text.size() && text[pos] == '}')
					{
						++pos;
						return true;
					}
					while (true)
					{
						skipWs();
						if (!parseString())
							return false;
						skipWs();
						if (pos >= text.size() || text[pos] != ':')
							return false;
						++pos;
						if (!parseValue(depth + 1))
							return false;
						skipWs();
						if (pos >= text.size())
							return false;
						if (text[pos] == ',')
						{
							++pos;
							continue;
						}
						if (text[pos] == '}')
						{
							++pos;
							return true;
						}
						return false;
					}
				}
				if (c == '[')
				{
					++pos;
					skipWs();
					if (pos < text.size() && text[pos] == ']')
					{
						++pos;
						return true;
					}
					while (true)
					{
						if (!parseValue(depth + 1))
							return false;
						skipWs();
						if (pos >= text.size())
							return false;
						if (text[pos] == ',')
						{
							++pos;
							continue;
						}
						if (text[pos] == ']')
						{
							++pos;
							return true;
						}
						return false;
					}
				}
				if (c == 't' && text.compare(pos, 4, "true") == 0) { pos += 4; return true; }
				if (c == 'f' && text.compare(pos, 5, "false") == 0) { pos += 5; return true; }
				if (c == 'n' && text.compare(pos, 4, "null") == 0) { pos += 4; return true; }
				return parseNumber();
			}
		};
	}

	bool isValidJson(const std::string & text)
	{
		JsonSyntaxParser parser{text};
		parser.skipWs();
		if (!parser.parseValue(0))
			return false;
		parser.skipWs();
		return parser.pos == text.size();
	}
}
