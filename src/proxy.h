#pragma once

extern IN_ADDR g_ProxyAddress;
extern uint16_t g_ProxyPort;
extern uint32_t g_ProxyTimeout;
extern char g_ProxyLogin[256];
extern char g_ProxyPassword[256];
extern std::atomic<bool> g_ProxyEnabled;
extern bool g_ProxyLogEnabled;

void InitProxyRuntime();
bool IsProxyEnabled();
void ProxyLog(const char* fmt, ...);

int ConnectThroughSocks5(SOCKET s, const struct sockaddr_in* targetAddr, bool nonBlocking);
