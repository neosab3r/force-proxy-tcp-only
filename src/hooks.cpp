#include "stdafx.h"

#pragma region Detours definations

extern "C" {
	int (WINAPI* Real_connect)(SOCKET s, const sockaddr* name, int namelen) = connect;

	int (WINAPI* Real_closesocket)(SOCKET s) = closesocket;

	int (WSAAPI* Real_WSAEventSelect)(SOCKET s, WSAEVENT hEventObject, long lNetworkEvents) = WSAEventSelect;
	int (WSAAPI* Real_ioctlsocket)(SOCKET s, long cmd, u_long* argp) = ioctlsocket;
}

#pragma endregion

struct NonBlockState {
	WSAEVENT event = nullptr;
	long networkEvents = 0;
	bool fionbio = false;
};

std::shared_mutex g_SocketsMapsMutex;
std::map<SOCKET, NonBlockState> g_NonBlockingSockets;

bool IsUDPSocket(SOCKET s)
{
	int32_t sockOptVal;
	int32_t sockOptLen = sizeof(sockOptVal);

	if (getsockopt(s, SOL_SOCKET, SO_TYPE, (char*)&sockOptVal, &sockOptLen) != 0)
		return false;

	return sockOptVal == SOCK_DGRAM;
}

bool SocketExistsInNonBlockingMap(SOCKET s)
{
	g_SocketsMapsMutex.lock_shared();
	bool exists = g_NonBlockingSockets.count(s) != 0;
	g_SocketsMapsMutex.unlock_shared();
	return exists;
}

static void SignalNonBlockConnectDone(SOCKET s)
{
	WSAEVENT event = nullptr;
	{
		g_SocketsMapsMutex.lock_shared();
		auto it = g_NonBlockingSockets.find(s);
		if (it != g_NonBlockingSockets.end()) {
			event = it->second.event;
		}
		g_SocketsMapsMutex.unlock_shared();
	}

	// Clear any pending SO_ERROR from Real_connect(proxy)
	int soError = 0;
	int soLen = sizeof(soError);
	getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &soLen);

	if (event != nullptr) {
		SetEvent(event);
	}
}

int WSAAPI Mine_WSAEventSelect(SOCKET s, WSAEVENT hEventObject, long lNetworkEvents)
{
	g_SocketsMapsMutex.lock();
	if (hEventObject != NULL && lNetworkEvents != 0) {
		NonBlockState st = g_NonBlockingSockets[s];
		st.event = hEventObject;
		st.networkEvents = lNetworkEvents;
		g_NonBlockingSockets[s] = st;
	} else {
		auto it = g_NonBlockingSockets.find(s);
		if (it != g_NonBlockingSockets.end()) {
			it->second.event = nullptr;
			it->second.networkEvents = 0;
			if (!it->second.fionbio) {
				g_NonBlockingSockets.erase(it);
			}
		}
	}
	g_SocketsMapsMutex.unlock();

	return Real_WSAEventSelect(s, hEventObject, lNetworkEvents);
}

int WSAAPI Mine_ioctlsocket(SOCKET s, long cmd, u_long* argp)
{
	if (cmd == FIONBIO && argp != nullptr) {
		g_SocketsMapsMutex.lock();
		if (*argp) {
			NonBlockState st = g_NonBlockingSockets[s];
			st.fionbio = true;
			g_NonBlockingSockets[s] = st;
		} else {
			auto it = g_NonBlockingSockets.find(s);
			if (it != g_NonBlockingSockets.end()) {
				it->second.fionbio = false;
				if (it->second.event == nullptr) {
					g_NonBlockingSockets.erase(it);
				}
			}
		}
		g_SocketsMapsMutex.unlock();
	}

	return Real_ioctlsocket(s, cmd, argp);
}

int WINAPI Mine_connect(SOCKET s, const sockaddr* name, int namelen)
{
	const struct sockaddr_in* addr_in = reinterpret_cast<const struct sockaddr_in*>(name);

	char taget[INET_ADDRSTRLEN];
	inet_ntop(AF_INET, &(addr_in->sin_addr), taget, INET_ADDRSTRLEN);
	const uint16_t port = ntohs(addr_in->sin_port);

	if (IsUDPSocket(s) || addr_in->sin_addr.s_addr == g_ProxyAddress.s_addr ||
		!strcmp(taget, "0.0.0.0") || !strcmp(taget, "127.0.0.1")) {
		return Real_connect(s, name, namelen);
	}

	if (addr_in->sin_family != AF_INET) {
		return Real_connect(s, name, namelen);
	}

	if (!IsProxyEnabled()) {
		ProxyLog("[direct] %s:%u (proxy OFF)", taget, port);
		return Real_connect(s, name, namelen);
	}

	const bool nonBlocking = SocketExistsInNonBlockingMap(s);
	ProxyLog("[tcp] %s:%u via socks%s", taget, port, nonBlocking ? " (nonblock)" : "");
	const int tunnel = ConnectThroughSocks5(s, addr_in, nonBlocking);
	if (tunnel != ERROR_SUCCESS) {
		ProxyLog("[fail] %s:%u socks error wsa=%d", taget, port, WSAGetLastError());
		return SOCKET_ERROR;
	}

	if (!nonBlocking) {
		ProxyLog("[ok] %s:%u tunnel ready", taget, port);
		return ERROR_SUCCESS;
	}

	// Non-blocking: SOCKS tunnel is ready. Stock returns WSAEWOULDBLOCK; Discord
	// updater then spins ("Update Failed") unless we also wake WSAEventSelect waiters.
	// Returning SUCCESS fixes Update but hung main window on Starting — so keep
	// WOLDBLOCK + signal event (stock contract + make waiters proceed).
	SignalNonBlockConnectDone(s);
	ProxyLog("[ok] %s:%u tunnel ready + wake event", taget, port);
	WSASetLastError(WSAEWOULDBLOCK);
	return SOCKET_ERROR;
}

int WINAPI Mine_closesocket(SOCKET s)
{
	g_SocketsMapsMutex.lock();
	g_NonBlockingSockets.erase(s);
	g_SocketsMapsMutex.unlock();

	return Real_closesocket(s);
}

void InitHooks()
{
	DetourTransactionBegin();
	DetourUpdateThread(GetCurrentThread());
	DetourAttach((PVOID*)(&Real_WSAEventSelect), Mine_WSAEventSelect);
	DetourAttach((PVOID*)(&Real_ioctlsocket), Mine_ioctlsocket);
	DetourAttach((PVOID*)(&Real_connect), Mine_connect);
	DetourAttach((PVOID*)(&Real_closesocket), Mine_closesocket);
	const LONG err = DetourTransactionCommit();
	if (err == NO_ERROR) {
		ProxyLog("[hooks] ready (tcp-only, wolblock+event)");
	} else {
		ProxyLog("[hooks] FAILED commit=%ld", err);
	}
}

void DestroyHooks()
{
	DetourTransactionBegin();
	DetourUpdateThread(GetCurrentThread());
	DetourDetach((PVOID*)(&Real_WSAEventSelect), Mine_WSAEventSelect);
	DetourDetach((PVOID*)(&Real_ioctlsocket), Mine_ioctlsocket);
	DetourDetach((PVOID*)(&Real_connect), Mine_connect);
	DetourDetach((PVOID*)(&Real_closesocket), Mine_closesocket);
	DetourTransactionCommit();
}
