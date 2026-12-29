/*
 * StoryTellerTap.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork (branch story-teller-direct-load):
 * broad async raw-event tap from the client to the local bridge Event Funnel.
 * Bounded in-process queue + background worker; never blocks the game thread.
 * See docs/adr/0008-event-funnel.md (P0) in srcs/story-teller/docs/.
 */
#include "StdInc.h"
#include "StoryTellerTap.h"

#include "../lib/networkPacks/PacksForClient.h"
#include "../lib/networkPacks/PacksForServer.h"
#include "../lib/networkPacks/PacksForClientBattle.h"
#include "CPlayerInterface.h"
#include "GameEngine.h"
#include "GameInstance.h"
#include "../lib/callback/CCallback.h"
#include "../lib/mapObjects/CGObjectInstance.h"
#include "../lib/mapObjects/MiscObjects.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#endif

namespace
{
constexpr size_t MAX_QUEUE_EVENTS = 4096;
constexpr size_t MAX_BATCH_EVENTS = 256;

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

std::string jsonEscape(const std::string & input)
{
	std::string out;
	out.reserve(input.size() + 8);
	for(unsigned char c : input)
	{
		switch(c)
		{
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if(c < 0x20)
			{
				char buf[8];
				std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
				out += buf;
			}
			else
			{
				out += static_cast<char>(c);
			}
		}
	}
	return out;
}

std::string num(long long value)
{
	return std::to_string(value);
}

std::string boolJson(bool value)
{
	return value ? "true" : "false";
}

std::string coordJson(const int3 & pos)
{
	return "{\"x\":" + num(pos.x) + ",\"y\":" + num(pos.y) + ",\"z\":" + num(pos.z) + "}";
}

std::string isoTimestamp()
{
	const auto now = std::chrono::system_clock::now();
	const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
	const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
	std::tm utc{};
#ifdef _MSC_VER
	gmtime_s(&utc, &seconds);
#else
	gmtime_r(&seconds, &utc);
#endif
	char base[32];
	std::strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &utc);
	char out[48];
	std::snprintf(out, sizeof(out), "%s.%03dZ", base, static_cast<int>(ms));
	return std::string(out);
}

template<typename T>
std::string packName(const T & pack)
{
	std::string name = typeid(pack).name();
	for(const char * prefix : {"struct ", "class ", "enum ", "union "})
	{
		const size_t length = std::strlen(prefix);
		if(name.compare(0, length, prefix) == 0)
		{
			name.erase(0, length);
			break;
		}
	}
	return name;
}

std::string buildingIdsJson(const std::set<BuildingID> & ids)
{
	std::string out = "[";
	bool first = true;
	for(const auto & id : ids)
	{
		if(!first)
			out += ",";
		first = false;
		out += num(id.getNum());
	}
	out += "]";
	return out;
}

std::string packPayloadJson(const CPackForClient & pack)
{
	if(auto * p = dynamic_cast<const PlayerStartsTurn *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + "}";
	if(auto * p = dynamic_cast<const PlayerEndsTurn *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + "}";
	if(auto * p = dynamic_cast<const PlayerBlocked *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + ",\"reason\":" + num(static_cast<int>(p->reason)) + ",\"start\":" + boolJson(p->startOrEnd == PlayerBlocked::BLOCKADE_STARTED) + "}";
	if(auto * p = dynamic_cast<const PlayerEndsGame *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + "}";
	if(auto * p = dynamic_cast<const NewTurn *>(&pack))
		return "{\"day\":" + num(p->day) + "}";
	if(auto * p = dynamic_cast<const HeroVisit *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + ",\"heroId\":" + num(p->heroId.getNum()) + ",\"objId\":" + num(p->objId.getNum()) + ",\"starting\":" + boolJson(p->starting) + "}";
	if(auto * p = dynamic_cast<const TryMoveHero *>(&pack))
		return "{\"heroId\":" + num(p->id.getNum()) + ",\"result\":" + num(static_cast<int>(p->result)) + ",\"movePoints\":" + num(p->movePoints) + ",\"start\":" + coordJson(p->start) + ",\"end\":" + coordJson(p->end) + "}";
	if(auto * p = dynamic_cast<const InfoWindow *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + ",\"windowType\":" + num(static_cast<int>(p->type)) + ",\"components\":" + num(static_cast<long long>(p->components.size())) + "}";
	if(auto * p = dynamic_cast<const BlockingDialog *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + ",\"questionID\":" + num(p->questionID.getNum()) + ",\"selection\":" + boolJson(p->selection()) + ",\"cancel\":" + boolJson(p->cancel()) + ",\"components\":" + num(static_cast<long long>(p->components.size())) + ",\"options\":" + num(static_cast<long long>(p->options.size())) + "}";
	// Artifact gains observed in the tap stream. Only RPG-marked pickups
	// convert (StoryTellerRpgArtifactPickup below, ADR-0046); hero-artifact
	// gains stay in VCMI. Map pickups arrive as PutArtifact only, so resolve
	// the artifact type from the owning map object while the client state has it.
	if(auto * p = dynamic_cast<const PutArtifact *>(&pack))
	{
		int artId = -1;
		if(GAME && GAME->interface() && GAME->interface()->cb)
		{
			for(const CGObjectInstance * obj : GAME->interface()->cb->getAllVisitableObjs())
			{
				auto * artifactObj = dynamic_cast<const CGArtifact *>(obj);
				if(artifactObj && artifactObj->getStoredArtifactID() == p->id)
				{
					artId = artifactObj->getArtifactType().getNum();
					break;
				}
			}
		}
		return "{\"instanceId\":" + num(p->id.getNum()) + ",\"artId\":" + num(artId) + ",\"heroId\":" + num(p->al.artHolder.getNum()) + ",\"slot\":" + num(p->al.slot.getNum()) + "}";
	}
	if(auto * p = dynamic_cast<const StoryTellerRpgArtifactPickup *>(&pack))
		return "{\"objectId\":" + num(p->objectId.getNum()) + ",\"heroId\":" + num(p->heroId.getNum()) + ",\"artId\":" + num(p->artId.getNum()) + ",\"instanceId\":" + num(p->instanceId.getNum()) + ",\"rpgItem\":true}";
	if(auto * p = dynamic_cast<const NewArtifact *>(&pack))
		return "{\"artHolder\":" + num(p->artHolder.getNum()) + ",\"artId\":" + num(p->artId.getNum()) + ",\"pos\":" + num(p->pos.getNum()) + "}";
	// Object / hero interaction
	if(auto * p = dynamic_cast<const HeroVisitCastle *>(&pack))
		return "{\"townId\":" + num(p->tid.getNum()) + ",\"heroId\":" + num(p->hid.getNum()) + ",\"starting\":" + boolJson(p->startVisit) + "}";
	if(auto * p = dynamic_cast<const RemoveObject *>(&pack))
		return "{\"objectID\":" + num(p->objectID.getNum()) + ",\"initiator\":" + num(p->initiator.getNum()) + "}";
	if(auto * p = dynamic_cast<const SetObjectProperty *>(&pack))
		return "{\"objectID\":" + num(p->id.getNum()) + ",\"property\":" + num(static_cast<int>(p->what)) + "}";
	if(auto * p = dynamic_cast<const HeroRecruited *>(&pack))
		return "{\"heroType\":" + num(p->hid.getNum()) + ",\"townId\":" + num(p->tid.getNum()) + ",\"player\":" + num(p->player.getNum()) + ",\"tile\":" + coordJson(p->tile) + "}";
	if(auto * p = dynamic_cast<const GiveHero *>(&pack))
		return "{\"heroId\":" + num(p->id.getNum()) + ",\"player\":" + num(p->player.getNum()) + "}";
	if(auto * p = dynamic_cast<const HeroLevelUp *>(&pack))
		return "{\"player\":" + num(p->player.getNum()) + ",\"heroId\":" + num(p->heroId.getNum()) + ",\"primarySkill\":" + num(static_cast<int>(p->primskill)) + ",\"moreLevelsFollow\":" + boolJson(p->moreLevelsFollow) + "}";
	if(auto * p = dynamic_cast<const TeleportDialog *>(&pack))
		return "{\"questionID\":" + num(p->questionID.getNum()) + ",\"hero\":" + num(p->hero.getNum()) + ",\"exits\":" + num(static_cast<long long>(p->exits.size())) + ",\"impassable\":" + boolJson(p->impassable) + "}";
	// Building
	if(auto * p = dynamic_cast<const NewStructures *>(&pack))
		return "{\"townId\":" + num(p->tid.getNum()) + ",\"built\":" + num(p->built) + ",\"buildings\":" + buildingIdsJson(p->bid) + "}";
	if(auto * p = dynamic_cast<const RazeStructures *>(&pack))
		return "{\"townId\":" + num(p->tid.getNum()) + ",\"destroyed\":" + num(p->destroyed) + ",\"buildings\":" + buildingIdsJson(p->bid) + "}";
	// Combat
	if(auto * p = dynamic_cast<const BattleStart *>(&pack))
		return "{\"battleID\":" + num(p->battleID.getNum()) + "}";
	if(auto * p = dynamic_cast<const BattleEnded *>(&pack))
		return "{\"battleID\":" + num(p->battleID.getNum()) + ",\"victor\":" + num(p->victor.getNum()) + ",\"loser\":" + num(p->loser.getNum()) + "}";
	if(auto * p = dynamic_cast<const BattleResult *>(&pack))
	{
		const char * resultName = p->result == EBattleResult::ESCAPE ? "ESCAPE" :
			p->result == EBattleResult::SURRENDER ? "SURRENDER" : "NORMAL";
		return "{\"battleID\":" + num(p->battleID.getNum()) + ",\"questionID\":" + num(p->questionID.getNum()) + ",\"result\":" + num(static_cast<int>(p->result)) + ",\"resultName\":\"" + resultName + "\",\"winner\":" + num(static_cast<int>(p->winner)) + ",\"attacker\":" + num(p->attacker.getNum()) + "}";
	}
	if(auto * p = dynamic_cast<const BattleResultAccepted *>(&pack))
		return "{\"battleID\":" + num(p->battleID.getNum()) + ",\"winnerSide\":" + num(static_cast<int>(p->winnerSide)) + "}";
	if(auto * p = dynamic_cast<const BattleResultsApplied *>(&pack))
		return "{\"battleID\":" + num(p->battleID.getNum()) + ",\"victor\":" + num(p->victor.getNum()) + ",\"loser\":" + num(p->loser.getNum()) + "}";
	return "{}";
}

std::string packPayloadJson(const CPackForServer & pack)
{
	std::string base = "{\"player\":" + num(pack.player.getNum()) + ",\"requestId\":" + num(pack.requestID);
	if(auto * p = dynamic_cast<const MoveHero *>(&pack))
	{
		const std::string to = p->path.empty() ? "null" : coordJson(p->path.back());
		return base + ",\"heroId\":" + num(p->hid.getNum()) + ",\"pathLength\":" + num(static_cast<long long>(p->path.size())) + ",\"to\":" + to + "}";
	}
	if(auto * p = dynamic_cast<const BuildStructure *>(&pack))
		return base + ",\"townId\":" + num(p->tid.getNum()) + ",\"buildingId\":" + num(p->bid.getNum()) + "}";
	if(auto * p = dynamic_cast<const RecruitCreatures *>(&pack))
		return base + ",\"townId\":" + num(p->tid.getNum()) + ",\"dst\":" + num(p->dst.getNum()) + ",\"creature\":" + num(p->crid.getNum()) + ",\"amount\":" + num(p->amount) + ",\"level\":" + num(p->level) + "}";
	if(auto * p = dynamic_cast<const DismissHero *>(&pack))
		return base + ",\"heroId\":" + num(p->hid.getNum()) + "}";
	if(auto * p = dynamic_cast<const QuestionAnswer *>(&pack))
		return base + ",\"questionID\":" + num(p->questionID.getNum()) + ",\"reply\":" + (p->reply.has_value() ? num(*p->reply) : "null") + "}";
	if(auto * p = dynamic_cast<const RpgInteractionAnswer *>(&pack))
		return base + ",\"questionID\":" + num(p->questionID.getNum()) +
			",\"rpgRequestId\":\"" + jsonEscape(p->requestId) +
			"\",\"engine\":\"" + jsonEscape(p->engine) +
			"\",\"action\":\"" + jsonEscape(p->action) +
			"\",\"optionId\":\"" + jsonEscape(p->optionId) +
			"\",\"fallback\":" + boolJson(p->fallback) + "}";
	return base + "}";
}

struct ParsedUrl
{
	std::string host;
	unsigned short port = 80;
	bool valid = false;
};

ParsedUrl parseBridgeUrl(const std::string & url)
{
	ParsedUrl parsed;
	std::string rest = url;
	const std::string scheme = "http://";
	if(rest.compare(0, scheme.size(), scheme) != 0)
		return parsed;
	rest.erase(0, scheme.size());
	const size_t slash = rest.find('/');
	if(slash != std::string::npos)
		rest.erase(slash);
	if(rest.empty())
		return parsed;
	const size_t colon = rest.rfind(':');
	if(colon != std::string::npos)
	{
		parsed.host = rest.substr(0, colon);
		const int portValue = std::atoi(rest.substr(colon + 1).c_str());
		if(portValue <= 0 || portValue > 65535)
			return parsed;
		parsed.port = static_cast<unsigned short>(portValue);
	}
	else
	{
		parsed.host = rest;
		parsed.port = 80;
	}
	parsed.valid = !parsed.host.empty();
	return parsed;
}

#ifdef _WIN32
bool postJsonWinHttp(const ParsedUrl & url, const std::string & token, const std::string & body)
{
	HINTERNET session = WinHttpOpen(L"StoryTellerTap/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if(!session)
		return false;
	WinHttpSetTimeouts(session, 200, 200, 300, 400);

	std::wstring host(url.host.begin(), url.host.end());
	HINTERNET connect = WinHttpConnect(session, host.c_str(), url.port, 0);
	if(!connect)
	{
		WinHttpCloseHandle(session);
		return false;
	}
	HINTERNET request = WinHttpOpenRequest(connect, L"POST", L"/events/vcmi/raw", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
	if(!request)
	{
		WinHttpCloseHandle(connect);
		WinHttpCloseHandle(session);
		return false;
	}
	std::wstring headers = L"Content-Type: application/json\r\n";
	if(!token.empty())
		headers += L"X-Bridge-Token: " + std::wstring(token.begin(), token.end()) + L"\r\n";

	BOOL ok = WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(-1L), const_cast<char *>(body.data()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
	if(ok)
		ok = WinHttpReceiveResponse(request, nullptr);
	if(ok)
	{
		DWORD available = 0;
		while(WinHttpQueryDataAvailable(request, &available) && available > 0)
		{
			std::vector<char> sink(available);
			DWORD read = 0;
			if(!WinHttpReadData(request, sink.data(), available, &read) || read == 0)
				break;
		}
	}
	WinHttpCloseHandle(request);
	WinHttpCloseHandle(connect);
	WinHttpCloseHandle(session);
	return ok != FALSE;
}
#else
bool postJsonWinHttp(const ParsedUrl &, const std::string &, const std::string &)
{
	return false;
}
#endif
}

struct StoryTellerTap::Impl
{
	bool enabled = false;
	std::string sessionId;
	std::string token;
	ParsedUrl url;

	std::mutex mutex;
	std::condition_variable condition;
	std::deque<std::string> queue;
	std::thread worker;
	std::atomic<bool> stopping{false};
	std::atomic<uint64_t> nextSeq{1};
	std::atomic<uint64_t> dropped{0};

	Impl()
	{
		sessionId = envString("STORY_TELLER_SESSION_ID");
		if(sessionId.empty())
			return;
		token = envString("STORY_TELLER_BRIDGE_TOKEN");
		std::string bridgeUrl = envString("STORY_TELLER_BRIDGE_URL");
		if(bridgeUrl.empty())
			bridgeUrl = "http://127.0.0.1:8790";
		url = parseBridgeUrl(bridgeUrl);
		if(!url.valid)
			return;
		enabled = true;
		worker = std::thread([this]() { run(); });
	}

	~Impl()
	{
		shutdown();
	}

	void enqueue(const std::string & name, const std::string & payloadJson)
	{
		if(!enabled)
			return;
		const uint64_t seq = nextSeq.fetch_add(1, std::memory_order_relaxed);
		std::string event =
			"{\"schemaVersion\":1,\"source\":\"vcmi\",\"sessionId\":\"" + jsonEscape(sessionId) +
			"\",\"seq\":" + std::to_string(seq) + ",\"ts\":\"" + isoTimestamp() +
			"\",\"name\":\"" + jsonEscape(name) + "\",\"payload\":" + (payloadJson.empty() ? "{}" : payloadJson) + "}";
		{
			std::lock_guard<std::mutex> lock(mutex);
			if(stopping.load())
				return;
			if(queue.size() >= MAX_QUEUE_EVENTS)
			{
				queue.pop_front();
				dropped.fetch_add(1, std::memory_order_relaxed);
			}
			queue.push_back(std::move(event));
		}
		condition.notify_one();
	}

	void run()
	{
		while(true)
		{
			std::vector<std::string> batch;
			{
				std::unique_lock<std::mutex> lock(mutex);
				condition.wait_for(lock, std::chrono::milliseconds(150), [this]() { return stopping.load() || !queue.empty(); });
				if(queue.empty())
				{
					if(stopping.load())
						break;
					continue;
				}
			}
			if(!stopping.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(80));
			{
				std::lock_guard<std::mutex> lock(mutex);
				batch.reserve(MAX_BATCH_EVENTS);
				while(!queue.empty() && batch.size() < MAX_BATCH_EVENTS)
				{
					batch.push_back(std::move(queue.front()));
					queue.pop_front();
				}
			}
			if(!batch.empty())
				sendBatch(batch);
		}
	}

	void sendBatch(const std::vector<std::string> & batch)
	{
		std::string body = "{\"events\":[";
		for(size_t i = 0; i < batch.size(); ++i)
		{
			if(i)
				body += ",";
			body += batch[i];
		}
		body += "]}";
		postJsonWinHttp(url, token, body);
	}

	void shutdown()
	{
		if(!enabled)
			return;
		{
			std::lock_guard<std::mutex> lock(mutex);
			if(stopping.load())
				return;
			stopping.store(true);
		}
		condition.notify_all();
		if(worker.joinable())
			worker.join();
		enabled = false;
	}
};

StoryTellerTap & StoryTellerTap::get()
{
	static StoryTellerTap instance;
	return instance;
}

StoryTellerTap::StoryTellerTap() : impl(std::make_unique<Impl>()) {}

StoryTellerTap::~StoryTellerTap() = default;

void StoryTellerTap::tapPack(const CPackForClient & pack)
{
	if(!impl || !impl->enabled)
		return;
	impl->enqueue(packName(pack), packPayloadJson(pack));
}

void StoryTellerTap::tapPack(const CPackForServer & pack)
{
	if(!impl || !impl->enabled)
		return;
	impl->enqueue(packName(pack), packPayloadJson(pack));
}

void StoryTellerTap::lifecycle(const std::string & name)
{
	if(!impl)
		return;
	impl->enqueue(name, "{}");
}

void StoryTellerTap::event(const std::string & name, const std::string & payloadJson)
{
	if(!impl)
		return;
	impl->enqueue(name, payloadJson);
}

void StoryTellerTap::shutdown()
{
	if(impl)
		impl->shutdown();
}
