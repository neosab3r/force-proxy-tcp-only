#include "stdafx.h"

std::atomic<bool> g_ProxyEnabled{ true };
bool g_ProxyLogEnabled = true;

static std::mutex g_LogMutex;
static char g_LogPath[MAX_PATH] = {};
static ULONGLONG g_LastEnabledRefreshMs = 0;
static bool g_HaveLastEnabled = false;
static bool g_LastLoggedEnabled = true;

static void GetExeDir(char* out, size_t outLen)
{
	char path[MAX_PATH] = {};
	GetModuleFileNameA(nullptr, path, MAX_PATH);
	char* slash = strrchr(path, '\\');
	if (slash) {
		*(slash + 1) = '\0';
	}
	strncpy_s(out, outLen, path, _TRUNCATE);
}

static void GetExeName(char* out, size_t outLen)
{
	char path[MAX_PATH] = {};
	GetModuleFileNameA(nullptr, path, MAX_PATH);
	const char* name = strrchr(path, '\\');
	name = name ? name + 1 : path;
	strncpy_s(out, outLen, name, _TRUNCATE);
}

static bool ParseBoolFlag(const char* value, bool defaultValue)
{
	if (!value || !*value) {
		return defaultValue;
	}
	if (!_stricmp(value, "0") || !_stricmp(value, "false") ||
		!_stricmp(value, "off") || !_stricmp(value, "no")) {
		return false;
	}
	return true;
}

static void ApplyEnabledValue(const char* value)
{
	if (!value || !*value) {
		return;
	}
	g_ProxyEnabled.store(ParseBoolFlag(value, true), std::memory_order_relaxed);
}

static void LogEnabledIfChanged(bool fromFile)
{
	const bool enabled = g_ProxyEnabled.load(std::memory_order_relaxed);
	if (g_HaveLastEnabled && enabled == g_LastLoggedEnabled) {
		return;
	}
	g_HaveLastEnabled = true;
	g_LastLoggedEnabled = enabled;
	ProxyLog("[mode] proxy %s%s",
		enabled ? "ON" : "OFF",
		fromFile ? " (proxy.txt)" : "");
}

static void RefreshFromProxyTxt()
{
	char dir[MAX_PATH] = {};
	GetExeDir(dir, sizeof(dir));
	char path[MAX_PATH] = {};
	_snprintf_s(path, _TRUNCATE, "%sproxy.txt", dir);

	std::ifstream file(path);
	if (!file.is_open()) {
		return;
	}

	std::string line;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == '#' || line[0] == ';') {
			continue;
		}
		const auto eq = line.find('=');
		if (eq == std::string::npos) {
			continue;
		}
		std::string key = line.substr(0, eq);
		std::string value = line.substr(eq + 1);
		while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) {
			key.pop_back();
		}
		while (!value.empty() && (value.back() == '\r' || value.back() == ' ' || value.back() == '\t')) {
			value.pop_back();
		}
		if (!_stricmp(key.c_str(), "PROXY_ENABLED")) {
			ApplyEnabledValue(value.c_str());
		} else if (!_stricmp(key.c_str(), "PROXY_LOG")) {
			g_ProxyLogEnabled = ParseBoolFlag(value.c_str(), true);
		}
	}
}

void InitProxyRuntime()
{
	char enabledBuff[32] = {};
	if (GetEnvironmentVariableA("PROXY_ENABLED", enabledBuff, sizeof(enabledBuff)) > 0) {
		ApplyEnabledValue(enabledBuff);
	}

	char logBuff[32] = {};
	DWORD logLen = GetEnvironmentVariableA("PROXY_LOG", logBuff, sizeof(logBuff));
	if (logLen > 0) {
		g_ProxyLogEnabled = ParseBoolFlag(logBuff, true);
	} else {
		g_ProxyLogEnabled = true;
	}

	char customLog[MAX_PATH] = {};
	if (GetEnvironmentVariableA("PROXY_LOG_PATH", customLog, sizeof(customLog)) > 0) {
		strncpy_s(g_LogPath, customLog, _TRUNCATE);
	} else {
		char dir[MAX_PATH] = {};
		GetExeDir(dir, sizeof(dir));
		_snprintf_s(g_LogPath, _TRUNCATE, "%sforce-proxy.log", dir);
	}

	RefreshFromProxyTxt();

	char exeName[MAX_PATH] = {};
	GetExeName(exeName, sizeof(exeName));
	char socksIp[INET_ADDRSTRLEN] = {};
	inet_ntop(AF_INET, &g_ProxyAddress, socksIp, sizeof(socksIp));
#ifdef FORCE_PROXY_FULL
	const char* variant = "tcp+udp";
#else
	const char* variant = "tcp-only";
#endif
	ProxyLog("[boot] pid=%lu exe=%s socks=%s:%u log=%d variant=%s",
		GetCurrentProcessId(),
		exeName,
		socksIp,
		ntohs(g_ProxyPort),
		g_ProxyLogEnabled ? 1 : 0,
		variant);
	LogEnabledIfChanged(false);
}

bool IsProxyEnabled()
{
	const ULONGLONG now = GetTickCount64();
	if (now - g_LastEnabledRefreshMs >= 500) {
		g_LastEnabledRefreshMs = now;
		RefreshFromProxyTxt();
		LogEnabledIfChanged(true);
	}
	return g_ProxyEnabled.load(std::memory_order_relaxed);
}

void ProxyLog(const char* fmt, ...)
{
	if (!g_ProxyLogEnabled || g_LogPath[0] == '\0') {
		return;
	}

	char message[1024];
	va_list args;
	va_start(args, fmt);
	_vsnprintf_s(message, _TRUNCATE, fmt, args);
	va_end(args);

	SYSTEMTIME st;
	GetLocalTime(&st);
	char line[1280];
	_snprintf_s(line, _TRUNCATE, "%04d-%02d-%02d %02d:%02d:%02d.%03d %s\r\n",
		st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
		message);

	std::lock_guard<std::mutex> lock(g_LogMutex);
	HANDLE h = CreateFileA(
		g_LogPath,
		FILE_APPEND_DATA,
		FILE_SHARE_READ | FILE_SHARE_WRITE,
		nullptr,
		OPEN_ALWAYS,
		FILE_ATTRIBUTE_NORMAL,
		nullptr);
	if (h == INVALID_HANDLE_VALUE) {
		return;
	}
	DWORD written = 0;
	WriteFile(h, line, static_cast<DWORD>(strlen(line)), &written, nullptr);
	CloseHandle(h);
}

bool WaitForWrite(SOCKET s, int timeoutSec)
{
	fd_set writeSet;
	FD_ZERO(&writeSet);
	FD_SET(s, &writeSet);

	timeval timeout = { timeoutSec, 0 };
	int result = select(0, NULL, &writeSet, NULL, &timeout);
	return result > 0 && FD_ISSET(s, &writeSet);
}

bool WaitForRead(SOCKET s, int timeoutSec)
{
	fd_set readSet;
	FD_ZERO(&readSet);
	FD_SET(s, &readSet);

	timeval timeout = { timeoutSec, 0 };
	int result = select(0, &readSet, NULL, NULL, &timeout);
	return result > 0 && FD_ISSET(s, &readSet);
}

int ConnectToProxy(SOCKET s, bool nonBlocking)
{
	SOCKADDR_IN proxyAddr;
	proxyAddr.sin_family = AF_INET;
	proxyAddr.sin_addr = g_ProxyAddress;
	proxyAddr.sin_port = g_ProxyPort;

	auto ret = Real_connect(s, (struct sockaddr*)&proxyAddr, sizeof(proxyAddr));
	if (ret == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK) {
		return ret;
	}

	if (nonBlocking) {
		WaitForWrite(s, g_ProxyTimeout);
	}

	return ERROR_SUCCESS;
}

int SendSocks5Handshake(SOCKET s, bool nonBlocking)
{
	uint8_t request[] = { 0x05, 0x02, 0x00, 0x02 };
	if (strlen(g_ProxyLogin) == 0 && strlen(g_ProxyPassword) == 0) {
		request[1] = 0x01;
		request[2] = 0x00;
	}

	if (nonBlocking) {
		WaitForWrite(s, g_ProxyTimeout);
	}
	int bytesToSend = (request[1] == 0x01) ? 3 : sizeof(request);
	if (send(s, (const char*)request, bytesToSend, 0) == SOCKET_ERROR) {
		return SOCKET_ERROR;
	}

	uint8_t response[2];
	if (nonBlocking) {
		WaitForRead(s, g_ProxyTimeout);
	}
	if (recv(s, (char*)response, sizeof(response), 0) <= 0) {
		return SOCKET_ERROR;
	}

	if (response[0] != 0x05) {
		return SOCKET_ERROR;
	}

	if (response[1] == 0x02) {
		if (strlen(g_ProxyLogin) == 0 && strlen(g_ProxyPassword) == 0) {
			return SOCKET_ERROR;
		}
		size_t loginLen = strlen(g_ProxyLogin);
		size_t passwordLen = strlen(g_ProxyPassword);
		if (loginLen > 255 || passwordLen > 255) {
			return SOCKET_ERROR;
		}

		size_t authLen = 0;
		uint8_t authRequest[1 + 1 + 255 + 1 + 255];
		authRequest[authLen++] = 0x01;
		authRequest[authLen++] = (uint8_t)loginLen;
		memcpy(&authRequest[authLen], g_ProxyLogin, loginLen);
		authLen += loginLen;
		authRequest[authLen++] = (uint8_t)passwordLen;
		memcpy(&authRequest[authLen], g_ProxyPassword, passwordLen);
		authLen += passwordLen;

		if (nonBlocking) {
			WaitForWrite(s, g_ProxyTimeout);
		}
		if (send(s, (const char*)authRequest, static_cast<int>(authLen), 0) == SOCKET_ERROR) {
			return SOCKET_ERROR;
		}

		uint8_t authResponse[2];
		if (nonBlocking) {
			WaitForRead(s, g_ProxyTimeout);
		}
		if (recv(s, (char*)authResponse, sizeof(authResponse), 0) <= 0) {
			return SOCKET_ERROR;
		}
		if (authResponse[0] != 0x01 || authResponse[1] != 0x00) {
			return SOCKET_ERROR;
		}
	} else if (response[1] == 0x00) {
	} else {
		return SOCKET_ERROR;
	}

	return ERROR_SUCCESS;
}

int ConnectThroughSocks5(SOCKET s, const struct sockaddr_in* targetAddr, bool nonBlocking)
{
	if (ConnectToProxy(s, nonBlocking) != ERROR_SUCCESS) {
		return SOCKET_ERROR;
	}

	if (SendSocks5Handshake(s, nonBlocking) != ERROR_SUCCESS) {
		return SOCKET_ERROR;
	}

	uint8_t connectRequest[10] = { 0x05, 0x01, 0x00, 0x01 };
	memcpy(connectRequest + 4, &targetAddr->sin_addr, 4);
	memcpy(connectRequest + 8, &targetAddr->sin_port, 2);

	if (nonBlocking) {
		WaitForWrite(s, g_ProxyTimeout);
	}
	send(s, (const char*)connectRequest, sizeof(connectRequest), 0);

	uint8_t connectResponse[10] = {};
	if (nonBlocking) {
		WaitForRead(s, g_ProxyTimeout);
	}
	recv(s, (char*)connectResponse, sizeof(connectResponse), 0);

	if (connectResponse[1] != 0x00) {
		return SOCKET_ERROR;
	}

	// Tunnel ready. Caller (Mine_connect) decides SUCCESS vs WSAEWOULDBLOCK for nonblock.
	WSASetLastError(0);
	return ERROR_SUCCESS;
}

#ifdef FORCE_PROXY_FULL

bool SetNonBlockingMode(SOCKET s, bool nonBlocked)
{
	u_long mode = nonBlocked ? 1 : 0;
	return Real_ioctlsocket(s, FIONBIO, &mode) == NO_ERROR;
}

bool InitializeSocks5UdpAssociation(udp_association_entry_t* entry)
{
	entry->proxySocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (entry->proxySocket == INVALID_SOCKET) {
		return false;
	}

	SetNonBlockingMode(entry->proxySocket, true);

	if (ConnectToProxy(entry->proxySocket, true) != ERROR_SUCCESS) {
		return false;
	}

	if (SendSocks5Handshake(entry->proxySocket, true) != ERROR_SUCCESS) {
		return false;
	}

	uint8_t udpAssociateRequest[10] = { 0x05, 0x03, 0x00, 0x01, 0, 0, 0, 0, 0, 0 };
	WaitForWrite(entry->proxySocket, g_ProxyTimeout);
	send(entry->proxySocket, (const char*)udpAssociateRequest, sizeof(udpAssociateRequest), 0);

	uint8_t udpAssociateResponse[10] = {};
	WaitForRead(entry->proxySocket, g_ProxyTimeout);
	recv(entry->proxySocket, (char*)udpAssociateResponse, sizeof(udpAssociateResponse), 0);

	if (udpAssociateResponse[1] != 0x00) {
		return false;
	}

	entry->udpProxyAddr.sin_family = AF_INET;
	memcpy(&entry->udpProxyAddr.sin_addr, udpAssociateResponse + 4, 4);
	memcpy(&entry->udpProxyAddr.sin_port, udpAssociateResponse + 8, 2);

	return true;
}

void EncapsulateUDPPacket(WSABUF* target, char* buf, int len, const sockaddr* lpTo)
{
	target->len = len + 10;
	target->buf = (char*)malloc(target->len);

	target->buf[0] = 0;
	target->buf[1] = 0;
	target->buf[2] = 0;
	target->buf[3] = 1;

	const struct sockaddr_in* addr = reinterpret_cast<const struct sockaddr_in*>(lpTo);
	memcpy(&target->buf[4], &addr->sin_addr.s_addr, sizeof(addr->sin_addr.s_addr));
	memcpy(&target->buf[8], &addr->sin_port, sizeof(addr->sin_port));
	memcpy(&target->buf[10], buf, len);
}

void ExtractSockAddr(char* buf, sockaddr* target)
{
	const struct sockaddr_in* addr = reinterpret_cast<const struct sockaddr_in*>(target);
	memcpy((void*)&addr->sin_addr.s_addr, &buf[4], sizeof(addr->sin_addr.s_addr));
	memcpy((void*)&addr->sin_port, &buf[8], sizeof(addr->sin_port));
}

#endif // FORCE_PROXY_FULL
