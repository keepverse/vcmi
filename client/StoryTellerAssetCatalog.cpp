/*
 * StoryTellerAssetCatalog.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: asset and animation index over the live VCMI filesystem.
 */
#include "StdInc.h"
#include "StoryTellerAssetCatalog.h"

#include "render/CDefFile.h"
#include "render/CAnimation.h"
#include "render/IImage.h"
#include "render/IRenderHandler.h"
#include "GameEngine.h"
#include "GameLibrary.h"

#include "../lib/CCreatureHandler.h"
#include "../lib/entities/hero/CHeroHandler.h"
#include "../lib/filesystem/Filesystem.h"
#include "../lib/filesystem/ResourcePath.h"

#include <algorithm>
#include <cctype>

namespace
{
	JsonNode makeObject()
	{
		JsonNode node;
		node.setType(JsonNode::JsonType::DATA_STRUCT);
		return node;
	}

	JsonNode makeArray()
	{
		JsonNode node;
		node.setType(JsonNode::JsonType::DATA_VECTOR);
		return node;
	}

	std::string lowerCopy(std::string value)
	{
		std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return value;
	}

	bool matchesQuery(const std::string & id, const std::string & query)
	{
		if(query.empty())
			return true;
		return lowerCopy(id).find(lowerCopy(query)) != std::string::npos;
	}

	const char * creatureGroupName(size_t group)
	{
		switch(group)
		{
		case 0: return "MOVING";
		case 1: return "MOUSEON";
		case 2: return "HOLDING";
		case 3: return "HITTED";
		case 4: return "DEFENCE";
		case 5: return "DEATH";
		case 6: return "DEATH_RANGED";
		case 7: return "TURN_L";
		case 8: return "TURN_R";
		case 11: return "ATTACK_UP";
		case 12: return "ATTACK_FRONT";
		case 13: return "ATTACK_DOWN";
		case 14: return "SHOOT_UP";
		case 15: return "SHOOT_FRONT";
		case 16: return "SHOOT_DOWN";
		case 17: return "SPECIAL_UP";
		case 18: return "SPECIAL_FRONT";
		case 19: return "SPECIAL_DOWN";
		case 20: return "MOVE_START";
		case 21: return "MOVE_END";
		case 22: return "DEAD";
		case 23: return "DEAD_RANGED";
		case 24: return "RESURRECTION";
		case 25: return "FROZEN";
		case 30: return "CAST_UP";
		case 31: return "CAST_FRONT";
		case 32: return "CAST_DOWN";
		default: return nullptr;
		}
	}

	AnimationPath resolveAnimationPath(const std::string & animationId)
	{
		AnimationPath direct = AnimationPath::builtin(animationId);
		if(CResourceHandler::get()->existsResource(direct))
			return direct;
		AnimationPath sprites = direct.addPrefix("SPRITES/");
		if(CResourceHandler::get()->existsResource(sprites))
			return sprites;
		return direct;
	}

	JsonNode groupNode(size_t group, size_t frames, int frameDurationMs, bool creature)
	{
		JsonNode node = makeObject();
		node["id"] = JsonNode(static_cast<int64_t>(group));
		node["frames"] = JsonNode(static_cast<int64_t>(frames));
		node["frameDurationMs"] = JsonNode(static_cast<int64_t>(frameDurationMs));
		node["durationMs"] = JsonNode(static_cast<int64_t>(frames * static_cast<size_t>(frameDurationMs)));
		if(creature)
		{
			if(const char * name = creatureGroupName(group))
				node["name"] = JsonNode(name);
		}
		return node;
	}

	bool looksLikeCreatureAnimation(const std::string & animationId)
	{
		if(!LIBRARY || !LIBRARY->creh.get())
			return false;
		const std::string want = lowerCopy(animationId);
		for(const CCreature * creature : LIBRARY->creh->getObjects())
		{
			if(!creature)
				continue;
			if(lowerCopy(creature->animDefName.getOriginalName()) == want || lowerCopy(creature->animDefName.getName()) == want)
				return true;
		}
		return false;
	}
}

JsonNode StoryTellerAssetCatalog::buildIndex(const std::string & kind, const std::string & query)
{
	JsonNode root = makeObject();
	JsonNode assets = makeArray();
	const bool wantAnimation = kind.empty() || kind == "all" || kind == "animation";
	const bool wantImage = kind.empty() || kind == "all" || kind == "image";

	auto files = CResourceHandler::get()->getFilteredFiles([&](const ResourcePath & ident)
	{
		if(wantAnimation && ident.getType() == EResType::ANIMATION)
			return matchesQuery(ident.getOriginalName(), query);
		if(wantImage && ident.getType() == EResType::IMAGE)
			return matchesQuery(ident.getOriginalName(), query);
		return false;
	});

	std::vector<ResourcePath> ordered(files.begin(), files.end());
	std::sort(ordered.begin(), ordered.end());
	for(const ResourcePath & ident : ordered)
	{
		JsonNode entry = makeObject();
		const bool animation = ident.getType() == EResType::ANIMATION;
		entry["id"] = JsonNode(ident.getOriginalName());
		entry["kind"] = JsonNode(animation ? "animation" : "image");
		entry["name"] = JsonNode(ident.getName());
		assets.Vector().push_back(entry);
	}

	root["ok"] = JsonNode(true);
	root["count"] = JsonNode(static_cast<int64_t>(assets.Vector().size()));
	root["assets"] = assets;
	return root;
}

JsonNode StoryTellerAssetCatalog::buildCatalog()
{
	JsonNode root = makeObject();
	JsonNode creatures = makeArray();
	JsonNode heroes = makeArray();

	if(LIBRARY && LIBRARY->creh.get())
	{
		for(const CCreature * creature : LIBRARY->creh->getObjects())
		{
			if(!creature)
				continue;
			JsonNode entry = makeObject();
			entry["id"] = JsonNode(creature->getJsonKey());
			entry["kind"] = JsonNode("creature");
			entry["animation"] = JsonNode(creature->animDefName.getOriginalName());
			entry["defaultGroup"] = JsonNode(2);
			entry["defaultGroupName"] = JsonNode("HOLDING");
			creatures.Vector().push_back(entry);
		}
	}

	if(LIBRARY && LIBRARY->heroh.get())
	{
		for(const CHero * hero : LIBRARY->heroh->getObjects())
		{
			if(!hero)
				continue;
			JsonNode entry = makeObject();
			entry["id"] = JsonNode(hero->getJsonKey());
			entry["kind"] = JsonNode("hero");
			entry["portraitLarge"] = JsonNode(hero->portraitLarge);
			entry["portraitSmall"] = JsonNode(hero->portraitSmall);
			entry["battleAnimation"] = JsonNode(hero->battleImage.getOriginalName());
			heroes.Vector().push_back(entry);
		}
	}

	root["ok"] = JsonNode(true);
	root["creatures"] = creatures;
	root["heroes"] = heroes;
	root["defaultFrameDurationMs"] = JsonNode(100);
	return root;
}

JsonNode StoryTellerAssetCatalog::describeAnimation(const std::string & animationId, int frameDurationMs)
{
	JsonNode root = makeObject();
	const AnimationPath path = resolveAnimationPath(animationId);
	if(!CResourceHandler::get()->existsResource(path) && !CResourceHandler::get()->existsResource(path.toType<EResType::JSON>()))
	{
		root["ok"] = JsonNode(false);
		root["error"] = JsonNode("animation_not_found");
		return root;
	}

	const bool creature = looksLikeCreatureAnimation(animationId) || looksLikeCreatureAnimation(path.getOriginalName());
	JsonNode groups = makeArray();
	int canvasWidth = 0;
	int canvasHeight = 0;

	try
	{
		CDefFile def(path);
		for(const auto & entry : def.getEntries())
		{
			groups.Vector().push_back(groupNode(entry.first, entry.second, frameDurationMs, creature));
			for(size_t frame = 0; frame < entry.second; ++frame)
			{
				const auto info = def.getFrameInfo(frame, entry.first);
				canvasWidth = std::max(canvasWidth, static_cast<int>(info.fullWidth));
				canvasHeight = std::max(canvasHeight, static_cast<int>(info.fullHeight));
			}
		}
	}
	catch(const std::exception &)
	{
		if(!ENGINE)
		{
			root["ok"] = JsonNode(false);
			root["error"] = JsonNode("engine_unavailable");
			return root;
		}
		auto animation = ENGINE->renderHandler().loadAnimation(path, EImageBlitMode::SIMPLE);
		for(size_t group = 0; group < 64; ++group)
		{
			const size_t frames = animation->size(group);
			if(frames == 0)
				continue;
			groups.Vector().push_back(groupNode(group, frames, frameDurationMs, creature));
			if(auto image = animation->getImage(0, group, false))
			{
				canvasWidth = std::max(canvasWidth, image->width());
				canvasHeight = std::max(canvasHeight, image->height());
			}
		}
	}

	root["ok"] = JsonNode(true);
	root["id"] = JsonNode(animationId);
	root["kind"] = JsonNode("animation");
	root["path"] = JsonNode(path.getOriginalName());
	root["creature"] = JsonNode(creature);
	root["frameDurationMs"] = JsonNode(static_cast<int64_t>(frameDurationMs));
	root["canvasWidth"] = JsonNode(canvasWidth);
	root["canvasHeight"] = JsonNode(canvasHeight);
	root["groups"] = groups;
	return root;
}

JsonNode StoryTellerAssetCatalog::describeImage(const std::string & imageId)
{
	JsonNode root = makeObject();
	ImagePath path = ImagePath::builtin(imageId);
	if(!CResourceHandler::get()->existsResource(path))
	{
		ImagePath data = path.addPrefix("DATA/");
		ImagePath sprites = path.addPrefix("SPRITES/");
		if(CResourceHandler::get()->existsResource(data))
			path = data;
		else if(CResourceHandler::get()->existsResource(sprites))
			path = sprites;
		else
		{
			root["ok"] = JsonNode(false);
			root["error"] = JsonNode("image_not_found");
			return root;
		}
	}
	root["ok"] = JsonNode(true);
	root["id"] = JsonNode(imageId);
	root["kind"] = JsonNode("image");
	root["path"] = JsonNode(path.getOriginalName());
	return root;
}
