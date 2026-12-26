/*
 * StoryTellerGateway.cpp, part of VCMI engine
 *
 * Dynamic Story Studio fork: WinHTTP transport to the Story Teller bridge Engine Gateway.
 * All decisions remain server-authoritative; this only carries structured requests/replies.
 */
#include "StdInc.h"
#include "StoryTellerGateway.h"

#include "../lib/json/JsonNode.h"

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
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

struct HttpResult
{
	bool ok = false;
	std::string body;
};

#ifdef _WIN32
HttpResult postJson(const ParsedUrl & url, const std::wstring & path, const std::string & token, const std::string & body, int timeoutMs)
{
	HttpResult result;
	HINTERNET session = WinHttpOpen(L"StoryTellerGateway/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if(!session)
		return result;
	WinHttpSetTimeouts(session, std::min(timeoutMs, 1000), std::min(timeoutMs, 1500), timeoutMs, timeoutMs);

	std::wstring host(url.host.begin(), url.host.end());
	HINTERNET connect = WinHttpConnect(session, host.c_str(), url.port, 0);
	if(!connect)
	{
		WinHttpCloseHandle(session);
		return result;
	}
	HINTERNET request = WinHttpOpenRequest(connect, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
	if(!request)
	{
		WinHttpCloseHandle(connect);
		WinHttpCloseHandle(session);
		return result;
	}
	std::wstring headers = L"Content-Type: application/json\r\n";
	if(!token.empty())
		headers += L"X-Bridge-Token: " + std::wstring(token.begin(), token.end()) + L"\r\n";

	BOOL ok = WinHttpSendRequest(request, headers.c_str(), static_cast<DWORD>(-1L), const_cast<char *>(body.data()), static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
	if(ok)
		ok = WinHttpReceiveResponse(request, nullptr);
	if(ok)
	{
		DWORD status = 0;
		DWORD statusSize = sizeof(status);
		if(WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX))
			result.ok = status >= 200 && status < 300;
		DWORD available = 0;
		std::string responseBody;
		while(WinHttpQueryDataAvailable(request, &available) && available > 0)
		{
			std::vector<char> chunk(available);
			DWORD read = 0;
			if(!WinHttpReadData(request, chunk.data(), available, &read) || read == 0)
				break;
			responseBody.append(chunk.data(), read);
			if(responseBody.size() > 256 * 1024)
				break;
		}
		if(result.ok)
			result.body = std::move(responseBody);
	}
	else
	{
		result.ok = false;
	}
	WinHttpCloseHandle(request);
	WinHttpCloseHandle(connect);
	WinHttpCloseHandle(session);
	return result;
}
#else
HttpResult postJson(const ParsedUrl &, const std::wstring &, const std::string &, const std::string &, int)
{
	return {};
}
#endif

bool parseJsonObject(const std::string & body, JsonNode & out)
{
	try
	{
		JsonNode parsed(body.data(), body.size(), "storyteller-gateway");
		if(!parsed.isStruct())
			return false;
		out = parsed;
		return true;
	}
	catch(...)
	{
		return false;
	}
}

std::string jsonFieldString(const JsonNode & node, const std::string & key, const std::string & fallback = "")
{
	if(!node.isStruct())
		return fallback;
	const JsonNode & value = node[key];
	if(value.isString())
		return value.String();
	return fallback;
}

bool jsonFieldBool(const JsonNode & node, const std::string & key, bool fallback = false)
{
	if(!node.isStruct())
		return fallback;
	const JsonNode & value = node[key];
	if(value.isBool())
		return value.Bool();
	return fallback;
}
}

struct StoryTellerGateway::Impl
{
	bool enabled = false;
	std::string sessionId;
	std::string token;
	ParsedUrl url;
};

StoryTellerGateway & StoryTellerGateway::get()
{
	static StoryTellerGateway instance;
	return instance;
}

StoryTellerGateway::StoryTellerGateway() : impl(std::make_unique<Impl>())
{
	impl->sessionId = envString("STORY_TELLER_SESSION_ID");
	if(impl->sessionId.empty())
		return;
	impl->token = envString("STORY_TELLER_BRIDGE_TOKEN");
	std::string bridgeUrl = envString("STORY_TELLER_BRIDGE_URL");
	if(bridgeUrl.empty())
		bridgeUrl = "http://127.0.0.1:8790";
	impl->url = parseBridgeUrl(bridgeUrl);
	impl->enabled = impl->url.valid;
}

StoryTellerGateway::~StoryTellerGateway() = default;

bool StoryTellerGateway::available() const
{
	return impl && impl->enabled;
}

const std::string & StoryTellerGateway::sessionId() const
{
	static const std::string empty;
	return impl ? impl->sessionId : empty;
}

StoryTellerGatewayHandshake StoryTellerGateway::handshake(int timeoutMs)
{
	StoryTellerGatewayHandshake result;
	result.sessionId = sessionId();
	if(!available())
	{
		result.reason = "gateway-unavailable";
		return result;
	}
	const std::string body = "{\"sessionId\":\"" + jsonEscape(impl->sessionId) + "\",\"client\":\"vcmi\"}";
#ifdef _WIN32
	HttpResult http = postJson(impl->url, L"/rpg/handshake", impl->token, body, timeoutMs);
	if(!http.ok)
	{
		result.reason = "handshake-http-failed";
		return result;
	}
	JsonNode root;
	if(!parseJsonObject(http.body, root))
	{
		result.reason = "handshake-invalid-json";
		return result;
	}
	result.managed = jsonFieldBool(root, "managed", false);
	result.rpgMode = jsonFieldBool(root, "rpgMode", false);
	result.ok = jsonFieldBool(root, "ok", false) && result.managed;
	result.sessionId = jsonFieldString(root, "sessionId", result.sessionId);
	if(!result.ok)
		result.reason = jsonFieldString(root, "reason", "handshake-rejected");
#else
	result.reason = "unsupported-platform";
#endif
	return result;
}

StoryTellerGatewayResolution StoryTellerGateway::resolve(const std::string & requestJson, int timeoutMs)
{
	StoryTellerGatewayResolution result;
	if(!available())
	{
		result.reason = "gateway-unavailable";
		return result;
	}
#ifdef _WIN32
	HttpResult http = postJson(impl->url, L"/rpg/interaction", impl->token, requestJson, timeoutMs);
	if(!http.ok)
	{
		result.reason = "interaction-http-failed";
		return result;
	}
	JsonNode root;
	if(!parseJsonObject(http.body, root))
	{
		result.reason = "interaction-invalid-json";
		return result;
	}
	result.requestId = jsonFieldString(root, "requestId");
	result.engine = jsonFieldString(root, "engine");
	result.action = jsonFieldString(root, "action");
	result.optionId = jsonFieldString(root, "optionId");
	result.reason = jsonFieldString(root, "reason");
	result.fallback = jsonFieldBool(root, "fallback", false);
	if(root.isStruct() && root["params"].isStruct())
		result.paramsJson = root["params"].toCompactString();
	if(result.engine.empty() || result.action.empty())
	{
		result.reason = result.reason.empty() ? "interaction-invalid-resolution" : result.reason;
		return result;
	}
	if(root.isStruct() && root["options"].isVector())
	{
		for(const JsonNode & option : root["options"].Vector())
		{
			if(!option.isStruct())
				continue;
			StoryTellerGatewayOption parsed;
			parsed.id = jsonFieldString(option, "id");
			parsed.label = jsonFieldString(option, "label");
			parsed.engine = jsonFieldString(option, "engine", result.engine);
			parsed.action = jsonFieldString(option, "action");
			if(option["params"].isStruct())
				parsed.paramsJson = option["params"].toCompactString();
			if(parsed.id.empty() || parsed.label.empty() || parsed.action.empty())
				continue;
			result.options.push_back(std::move(parsed));
		}
	}
	result.ok = true;
#else
	result.reason = "unsupported-platform";
#endif
	return result;
}
